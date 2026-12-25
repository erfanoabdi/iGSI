# iOS's passcode on the phone's gatekeeper and KeyMint

Off unless `persist.igsi.passcode=1`. Nothing here has run on a phone yet: a mistake can lock a
person out of their keychain, so try it on a separate iOS install first.

`igsi-keys` (root) holds the passcode's record and is the only one to talk to Android's
services. ikernel (patches/idroid/passcode.patch) plays iOS's AppleKeyStore and asks it over a
socket. iOS's own keypad, Settings and keybagd are unchanged.

## What it protects, and what it does not

- A guess costs a call to gatekeeper, whose secure hardware counts and delays them, across
  reboots too. The key's secret comes out of KeyMint only for gatekeeper's own token, made for
  that one operation. A copy of `/data` alone gives neither.
- What is locked is iOS's **keychain and the keys apps wrap with AppleKeyStore**. iDroid does not
  model per-file keys: the files of iOS (photos, messages) stay as readable to root as before.
- Items for "when unlocked" are refused while locked, but by rule: the key that opens them stays
  in ikernel's memory from the first unlock, as it also opens the old "after first unlock" ones.
- Guest processes share ikernel's user and address space, so a hostile guest program is not kept
  out, nor is root on an unlocked bootloader with permissive SELinux while the phone is on.
- Flash storage can keep the plain key's old blocks after a passcode is set. The key itself is
  not changed.

## Keys

    passcode --SHA-512 with the record's id--> gatekeeper --token for one operation--> KeyMint key
    KeyMint key (AES-GCM, bound to gatekeeper's secure user id) --opens--> S, 32 random bytes
    S --AES key wrap--> M, today's master key of aks.key, unchanged

    M          every item there is today; new "after first unlock" and "when unlocked" ones
    D = HMAC(M) new "always" items while a passcode is set. Stored in the clear: before the
               first unlock iOS's daemons need them

M is not replaced, so nothing in iOS's keychain is rewritten, and removing the passcode gives
back the same `aks.key`. "Always" items from before the passcode are under M: until the first
unlock they answer "locked", never "damaged", which iOS could take as leave to delete them.

- `aks.key` beside iOS's root: 32 bytes are M in the clear (no passcode). 160 bytes are the
  locked form: `IDAKSLK1`, record id 16, D 32, wrapped M 40, a check of M 32, SHA-256 of it all.
  An ikernel without the patch refuses that size and leaves the file alone.
- `/data/igsi/keys/ID` (root): gatekeeper's handle, its secure user id, S sealed by KeyMint.
- gatekeeper's user ids are 990000 to 990099. Android's own end at 21473, and gatekeeperd takes
  none from 1000000.

## Never losing the key

The form in use is replaced only by one that has been read back from the disk and opened.

- **Set**: igsi-keys enrols, seals S, writes the record, reads it back and opens it with the
  passcode. ikernel writes the locked form to `aks.key.new`, reads it back, has igsi-keys open the
  record once more and compares M. Only then one rename puts it over `aks.key`.
- **Change**: gatekeeper enrols the new passcode with the old one, which keeps the secure user
  id, so S and `aks.key` stay. The new handle replaces the old one after it has opened S.
- **Remove**: the passcode is checked, M is written in the clear by the same rename and read
  back, and only then the record goes.

A crash leaves the old or the new form, never neither; at worst a record nothing refers to.

After a passcode was ever set, do not go back to an ikernel without this patch, even with the
passcode removed: it cannot open the "always" items made meanwhile (they are under D).

What still loses it: wiping `/data/misc/keystore`, `/data/misc/gatekeeper` or `/data/igsi/keys`,
a secure OS reset, a relocked or differently verified boot, an older image whose security patch
level KeyMint refuses. **Remove the passcode before any of these.** Files survive, the keychain
does not (forgotten passcode: the same).

Where a passcode is set, igsi-boot starts igsi-keys whatever `persist.igsi.passcode` says: the
property only decides whether a phone without one can get one. An ikernel without the patch is
not started on a locked `aks.key`.

## Protocol

SOCK_SEQPACKET at `/dev/socket/igsi-keys`, made by init for user 2900 and checked again with
SO_PEERCRED. One request and one answer a connection (protocol.h): probe, enrol, change, verify,
forget. Changing and forgetting need the passcode. An answer is ok, wrong, wait (milliseconds),
no record, no hardware or failed; only "wrong" counts as an attempt. gatekeeperd says "wrong" for
a failing HAL as well, so iOS is never told of more than nine attempts: it cannot take a fault for
ten guesses and erase itself. Neither end logs a passcode, S or
M, and both wipe their buffers.

## HIDL and AIDL

The daemon only looks whether there is a gatekeeper HAL of either kind. Two of AOSP's services talk
to the HALs, and take both kinds:

| | through | HAL |
| --- | --- | --- |
| passcode | gatekeeperd | gatekeeper AIDL, HIDL 1.0 |
| secret | keystore2, `Domain::SELINUX`, key bound to password tokens | KeyMint AIDL; keymaster HIDL 3.0, 4.0, 4.1 by its km_compat |
| token | gatekeeperd gives it to keystore2 itself | |
| finger (design only) | the HAL: no service without system_server | fingerprint AIDL; HIDL 2.1 to 2.3 |

No gatekeeper, or a key that is only in software: the probe says so and iOS sees today's phone, with a
passcode refused. `Domain::BLOB` keys would not get tokens and `Domain::APP` keys need the user's
own key from system_server, hence SELINUX.

Tests: record_test.cpp and ikernel's passcodetest.cpp use a stand-in for the two services, so
they cover neither path. The test phone can cover AIDL only; HIDL needs another phone.

## Touch ID (not written)

- Fingers are enrolled with the HAL after a verified passcode (AIDL `ISession.enroll`, HIDL
  `enroll`, both with gatekeeper's token). A second KeyMint key, bound to the HAL's authenticator
  id and to fingerprint tokens, seals a copy of S; it is made while the passcode is known.
- To unlock: begin that key's operation, give its challenge to `authenticate`, hand the HAL's
  HardwareAuthToken to keystore2 (`addAuthToken`) and finish. Only S coming out is a match. The
  HAL's callback alone never is one.
- A HAL whose tokens KeyMint refuses gets no Touch ID. A new finger invalidates the key, and the
  passcode is needed again. So it is after a restart and after five misses.
- Open: what iOS's biometrickitd asks of its driver. None of that has been read.
