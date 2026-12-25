// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from iDroid (https://github.com/tiann/idroid); changed 2026-12.

// igsi-setup downloads one of Apple's systems from Apple's servers and prepares it, for igsi-recovery, which
// reads what it prints:
//
//	need BYTES            free storage the installation needs, then
//	download DONE TOTAL   bytes of the firmware that are here
//	retry SECONDS REASON  the network failed; trying again after that long
//	verify NAME
//	step NAME             fwprep's steps, its
//	progress N TOTAL      and "step finish", from which on it is not to be stopped
//	error MESSAGE         final
//	done                  the root is in place
//
// The download and its files are a port of iDroid's FirmwareDownload.java: of the IPSW (a
// zip archive) only the members iDroid uses, by byte ranges, in chunks of 32 MiB, going on
// from where an interrupted run stopped.
package main

import (
	"archive/zip"
	"bufio"
	"context"
	"errors"
	"flag"
	"fmt"
	"io"
	"io/fs"
	"net/http"
	"os"
	"os/exec"
	"os/signal"
	"path"
	"path/filepath"
	"runtime"
	"strings"
	"syscall"
	"time"
)

// The systems that can be installed, as iDroid's Device.java (at b0020f9, the commit of the
// prebuilt fwprep, which reads these) pins them. The keys are the app's directory names; the
// iPhone, which the app keeps at the top, is "". recovery/ui/systems.h lists the same.

type member struct {
	name string
	size uint64 // in the archive
}

type target struct {
	model  string // fwprep's -device
	url    string
	size   int64
	needed int64 // free storage for download and installation
	ota    bool  // not a zip: the whole file is the one member (the Apple TV's update)
	// The smallest first: what is wrong with the archive shows in seconds.
	members []member
}

const apple = "https://updates.cdn-apple.com/2026FallFCS/"

var targets = map[string]target{
	"": {"iPhone14,7", apple + "c88fcdd7-5c0b-4f57-81f3-42fc081327fc/iPhone14,7_27.2.1_24B156_Restore.ipsw",
		11435790353, 50_000_000_000, false, []member{
			{"Firmware/all_flash/DeviceTree.d27ap.im4p", 51588},
			{"141-08824-252.dmg", 8965061},
			{"141-09773-235.dmg.aea", 2415919104},
			{"141-10327-223.dmg.aea", 8388608000},
		}},
	"pad": {"iPad14,1", apple + "3817acb0-03ca-45b0-9e74-e37622c5d7a6/iPad_Fall_2021_27.2.1_24B156_Restore.ipsw",
		11076975641, 50_000_000_000, false, []member{
			{"Firmware/all_flash/DeviceTree.j310ap.im4p", 40094},
			{"141-08824-252.dmg", 8965061},
			{"141-09336-234.dmg.aea", 2415919104},
			{"141-10472-224.dmg.aea", 8053063680},
		}},
	"mac": {"MacBookAir10,1", apple + "c202a724-db7e-4d56-917b-110aa0226507/UniversalMac_27.2.1_26B131_Restore.ipsw",
		25595954706, 65_000_000_000, false, []member{
			{"Firmware/all_flash/DeviceTree.j313ap.im4p", 43125},
			{"141-12233-179.dmg", 32865328},
			{"141-12293-176.dmg.aea", 2415919104},
			{"141-12228-174.dmg.aea", 11274289152},
		}},
	"watch": {"Watch7,1", apple + "fullrestores/142-48899/8300757E-0764-4393-ACB8-F3B486BF7D19/Watch7,1_27.2_24S118_Restore.ipsw",
		5578255034, 24_000_000_000, false, []member{
			{"Firmware/all_flash/DeviceTree.n207sap.im4p", 39628},
			{"141-08453-168.dmg.aea", 5033164800},
		}},
	"tv": {"AppleTV14,1", apple + "a93d10cd-4d00-446a-9de2-b795e2d4c68e/com_apple_MobileAsset_SoftwareUpdate/" +
		"e5684ea174d0f327dbd3b8ecb297520eb0aa24f6d6d0a79facce1273800e80b3.aea",
		4966055936, 26_000_000_000, true, []member{
			{"e5684ea174d0f327dbd3b8ecb297520eb0aa24f6d6d0a79facce1273800e80b3.aea", 4966055936},
		}},
	"homeview": {"HomeAccessory17,1", apple + "3f1c29a3-3ef4-4b35-b4fd-c3db59a4fe11/HomeAccessory17,1,HomeAccessory17,2_27.3_24V669_Restore.ipsw",
		8534079936, 29_000_000_000, false, []member{
			{"Firmware/all_flash/DeviceTree.j490ap.im4p", 48783},
			{"141-74088-081.dmg.aea", 7449083904},
		}},
}

const connections = 4

// The one being installed.
var chosen target

var out = bufio.NewWriter(os.Stdout)

func say(format string, args ...any) {
	fmt.Fprintf(out, format+"\n", args...)
	out.Flush()
}

func main() {
	dir := flag.String("dir", "/data/igsi", "where the firmware and the root go")
	bin := flag.String("bin", "/system_ext/bin/igsi", "where fwprep and ikernel are")
	downloadOnly := flag.Bool("download-only", false, "do not install")
	name := flag.String("target", "", "the system: empty (iPhone), pad, mac, watch, tv or homeview")
	// For testing: another place to get the same archive from. Its size is checked, and each
	// member against the archive's own CRC, so the server is trusted: never set in a build.
	url := flag.String("url", "", "where the firmware archive is, instead of Apple's server")
	mode := flag.String("jailbreak", "", "install, refresh, off, tweaks or no-tweaks (jailbreak.go)")
	flag.Parse()
	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGTERM, syscall.SIGINT)
	defer stop()
	if *mode != "" {
		if err := jailbreak(ctx, *mode, *dir, *bin); err != nil {
			if ctx.Err() == nil {
				say("error %s", explain(err))
			}
			os.Exit(1)
		}
		say("done")
		return
	}
	t, known := targets[*name]
	if !known {
		say("error unknown system %q", *name)
		os.Exit(1)
	}
	chosen = t
	// Another system's test server is left set: not a reason to fail this one.
	if *url == "" || path.Base(*url) != path.Base(t.url) {
		*url = t.url
	}
	if err := run(ctx, *url, *dir, *bin, *downloadOnly); err != nil {
		if ctx.Err() == nil {
			say("error %s", explain(err))
		}
		os.Exit(1)
	}
}

// explain is what the user reads of an error.
func explain(err error) string {
	text := err.Error()
	// fwprep's errors are text alone.
	if errors.Is(err, syscall.ENOSPC) || strings.Contains(text, syscall.ENOSPC.Error()) {
		return "The storage is full. Free some space, then try again."
	}
	return text
}

func run(ctx context.Context, url, dir, bin string, downloadOnly bool) error {
	firmware := filepath.Join(dir, "firmware")
	if err := os.MkdirAll(firmware, 0o700); err != nil {
		return err
	}
	// One at a time: two would write the same files.
	lock, err := os.OpenFile(filepath.Join(dir, "setup.lock"), os.O_CREATE|os.O_RDWR, 0o600)
	if err != nil {
		return err
	}
	defer lock.Close()
	if err := syscall.Flock(int(lock.Fd()), syscall.LOCK_EX|syscall.LOCK_NB); err != nil {
		return fmt.Errorf("another setup is running")
	}

	// The root an earlier install replaced, if it was cut short before removing it.
	if err := removeTree(filepath.Join(dir, "root.old")); err != nil {
		return err
	}

	var total, have int64
	for _, m := range chosen.members {
		total += int64(m.size)
		have += present(firmware, m.name, int64(m.size))
	}
	free, err := freeSpace(dir)
	if err != nil {
		return err
	}
	// An interrupted install's files are removed before it starts over.
	if free+have < chosen.needed && !downloadOnly {
		removeTree(filepath.Join(dir, "root.new"))
		if free, err = freeSpace(dir); err != nil {
			return err
		}
		if free+have < chosen.needed {
			say("need %d", chosen.needed-have-free)
			return fmt.Errorf("not enough free storage: %.0f GB more are needed",
				float64(chosen.needed-have-free)/1e9)
		}
	}

	d := &downloader{url: url, size: chosen.size, total: total, client: &http.Client{
		Transport: &http.Transport{
			Proxy:                 http.ProxyFromEnvironment,
			DisableCompression:    true,
			ResponseHeaderTimeout: 30 * time.Second,
			TLSHandshakeTimeout:   20 * time.Second,
			MaxIdleConnsPerHost:   connections,
		},
	}}
	if err := d.download(ctx, firmware); err != nil {
		return err
	}
	if downloadOnly {
		say("done")
		return nil
	}
	return install(ctx, dir, bin, firmware)
}

func freeSpace(dir string) (int64, error) {
	var s syscall.Statfs_t
	if err := syscall.Statfs(dir, &s); err != nil {
		return 0, err
	}
	return int64(s.Bavail) * int64(s.Bsize), nil
}

// removeTree is os.RemoveAll, for a root too that has run: a directory iOS made read-only in it
// is ours all the same (FirmwareInstall.java, deleteTree).
func removeTree(tree string) error {
	if err := os.RemoveAll(tree); !errors.Is(err, fs.ErrPermission) {
		return err
	}
	filepath.WalkDir(tree, func(name string, d fs.DirEntry, _ error) error {
		if d != nil && d.IsDir() {
			os.Chmod(name, 0o700)
		}
		return nil
	})
	return os.RemoveAll(tree)
}

// damaged is the member that fwprep's error says is not as Apple made it, "" if none: the
// error has the file's path and then what is wrong (FirmwareInstall.java, integrityError).
func damaged(failure, firmware string) string {
	causes := strings.Split(failure, ": ")
	for i, cause := range causes[1:] {
		if !(strings.HasPrefix(cause, "invalid ") &&
			(strings.HasSuffix(cause, " HMAC") || strings.Contains(cause, " checksum"))) &&
			!strings.HasPrefix(cause, "integrity check failed") {
			continue
		}
		for _, m := range chosen.members {
			if causes[i] == local(firmware, m.name) {
				return m.name
			}
		}
	}
	return ""
}

// install runs fwprep into root.new, which becomes root once it is all there.
func install(ctx context.Context, dir, bin, firmware string) error {
	staging, root := filepath.Join(dir, "root.new"), filepath.Join(dir, "root")
	tmp := filepath.Join(dir, "tmp")
	// What a killed run left: fwprep is to start from nothing.
	if err := removeTree(staging); err != nil {
		return err
	}
	if err := os.MkdirAll(tmp, 0o770); err != nil {
		return err
	}
	// -keep: the download stays until the root is in its place, or a power cut in between
	// would cost all of it.
	cmd := exec.CommandContext(ctx, filepath.Join(bin, "fwprep"), "install", "-keep", "-firmware", firmware,
		"-root", staging, "-ikernel", filepath.Join(bin, "ikernel"), "-device", chosen.model)
	cmd.Dir = dir
	// Not to go on writing with the lock released, should this process be killed. The signal
	// follows the thread that started it, which is therefore kept.
	runtime.LockOSThread()
	cmd.SysProcAttr = &syscall.SysProcAttr{Pdeathsig: syscall.SIGKILL}
	cmd.Env = append(os.Environ(), "HOME="+dir, "TMPDIR="+tmp)
	log, err := os.Create(filepath.Join(tmp, "fwprep.log"))
	if err != nil {
		return err
	}
	defer log.Close()
	cmd.Stderr = log
	pipe, err := cmd.StdoutPipe()
	if err != nil {
		return err
	}
	if err := cmd.Start(); err != nil {
		return err
	}
	var failure string
	finished := false
	lines := bufio.NewScanner(pipe)
	for lines.Scan() {
		line := lines.Text()
		switch {
		case line == "step done":
			finished = true
		case len(line) > 6 && line[:6] == "error ":
			failure = line[6:]
		default:
			say("%s", line)
		}
	}
	if err := cmd.Wait(); err != nil || !finished {
		removeTree(staging)
		if m := damaged(failure, firmware); m != "" {
			// It would fail the same way each time.
			os.Remove(local(firmware, m))
			return fmt.Errorf("The download is damaged. Try again to download that part anew.")
		}
		if failure != "" {
			return fmt.Errorf("%s", failure)
		}
		return fmt.Errorf("fwprep failed: %v", err)
	}
	say("step finish")
	// Renames, not a removal first: a removal cut short would leave half an iOS, which looks
	// installed. The new root is on the storage before it takes the old one's place.
	syscall.Sync()
	old := filepath.Join(dir, "root.old")
	if err := os.Rename(root, old); err != nil && !os.IsNotExist(err) {
		return err
	}
	if err := os.Rename(staging, root); err != nil {
		return err
	}
	syscall.Sync()
	removeTree(old)
	os.RemoveAll(firmware)
	syscall.Sync()
	say("done")
	return nil
}

func local(dir, member string) string { return filepath.Join(dir, path.Base(member)) }

// present is how many bytes of a member are on the storage.
func present(dir, member string, size int64) int64 {
	if _, err := os.Stat(local(dir, member)); err == nil {
		return size
	}
	var n int64
	for _, got := range readChunks(local(dir, member), size) {
		n += got
	}
	return n
}

// entry is where a member lies in the archive.
type entry struct {
	name     string
	offset   int64
	size     int64 // in the archive
	unpacked uint64
	deflated bool
	crc      uint32
	checked  bool // the archive gives its CRC
}

// plan finds the members in the archive by its central directory. An OTA update is not one:
// fwprep checks it, block by block, as it reads it.
func (d *downloader) plan(ctx context.Context) (map[string]entry, error) {
	if chosen.ota {
		m := chosen.members[0]
		return map[string]entry{m.name: {name: m.name, size: int64(m.size), unpacked: m.size}}, nil
	}
	z, err := zip.NewReader(&rangeReader{ctx: ctx, d: d, cache: map[int64][]byte{}}, d.size)
	if err != nil {
		return nil, fmt.Errorf("reading the archive: %w", err)
	}
	byName := map[string]*zip.File{}
	for _, f := range z.File {
		byName[f.Name] = f
	}
	found := map[string]entry{}
	for _, m := range chosen.members {
		f := byName[m.name]
		if f == nil || f.CompressedSize64 != m.size || (f.Method != zip.Store && f.Method != zip.Deflate) {
			return nil, permanent("the archive on Apple's server is not the expected one (%s)", m.name)
		}
		offset, err := f.DataOffset()
		if err != nil {
			return nil, err
		}
		found[m.name] = entry{m.name, offset, int64(m.size), f.UncompressedSize64,
			f.Method == zip.Deflate, f.CRC32, true}
	}
	return found, nil
}

// rangeReader reads the archive for archive/zip, in cached blocks: it asks for little at a
// time.
type rangeReader struct {
	ctx   context.Context
	d     *downloader
	cache map[int64][]byte
}

const block = 256 << 10

func (r *rangeReader) ReadAt(p []byte, off int64) (int, error) {
	n := 0
	for n < len(p) && off < r.d.size {
		at := off / block * block
		b := r.cache[at]
		if b == nil {
			end := min(at+block, r.d.size)
			body, err := r.d.open(r.ctx, at, end)
			if err != nil {
				return n, err
			}
			b = make([]byte, end-at)
			_, err = io.ReadFull(body, b)
			body.Close()
			if err != nil {
				return n, err
			}
			r.cache[at] = b
		}
		c := copy(p[n:], b[off-at:])
		n, off = n+c, off+int64(c)
	}
	if n < len(p) {
		return n, io.EOF
	}
	return n, nil
}
