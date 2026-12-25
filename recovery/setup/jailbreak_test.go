// SPDX-License-Identifier: GPL-3.0-or-later

package main

// The jailbreak's port, on a computer (Linux, on a filesystem with user xattrs: TMPDIR).

import (
	"archive/tar"
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"io"
	"os"
	"path/filepath"
	"strings"
	"syscall"
	"testing"
)

type entry_ struct {
	name, link, body string
	mode             int64
	kind             byte
}

func tarOf(t *testing.T, entries ...entry_) []byte {
	var b bytes.Buffer
	w := tar.NewWriter(&b)
	for _, e := range entries {
		if err := w.WriteHeader(&tar.Header{Name: e.name, Linkname: e.link, Mode: e.mode,
			Typeflag: e.kind, Size: int64(len(e.body))}); err != nil {
			t.Fatal(err)
		}
		io.WriteString(w, e.body)
	}
	w.Close()
	return b.Bytes()
}

func from(data []byte, fail error) archive {
	return func() (io.ReadCloser, error) { return closing{bytes.NewReader(data), fail}, nil }
}

type closing struct {
	io.Reader
	err error
}

func (c closing) Close() error { return c.err }

func read(t *testing.T, path string) string {
	raw, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	return string(raw)
}

func guestMode(path string) int {
	var v [2]byte
	if n, err := syscall.Getxattr(path, "user.idroid.mode", v[:]); err == nil && n == 2 {
		return int(v[0]) | int(v[1])<<8
	}
	st, _ := os.Lstat(path)
	return int(st.Mode().Perm())
}

var bootstrapTar = []entry_{
	{name: "usr/bin/su", body: "su", mode: 0o4755, kind: tar.TypeReg},
	{name: "bin/sh", body: "sh", mode: 0o755, kind: tar.TypeReg},
	{name: "Library/dpkg/status", mode: 0o644, kind: tar.TypeReg,
		body: "Package: launchctl\nStatus: install ok installed\nVersion: 1.0\n"},
	{name: "Library/LaunchDaemons/", mode: 0o755, kind: tar.TypeDir},
	{name: "Library/MobileSubstrate/DynamicLibraries/a.dylib", body: "a", mode: 0o644, kind: tar.TypeReg},
	{name: "Applications/Sileo.app/Sileo", body: "s", mode: 0o755, kind: tar.TypeReg},
	{name: "usr/bin/sh2", link: "bin/sh", mode: 0o755, kind: tar.TypeLink},
	{name: "usr/bin/dash", link: "../../bin/sh", mode: 0o777, kind: tar.TypeSymlink},
}

func phone(t *testing.T) (dir, jb string) {
	dir = t.TempDir()
	os.MkdirAll(filepath.Join(dir, "root/usr/libexec"), 0o755)
	os.MkdirAll(filepath.Join(dir, "root/sbin"), 0o755)
	os.WriteFile(filepath.Join(dir, "root/sbin/launchd"), []byte("l"), 0o755)
	os.WriteFile(filepath.Join(dir, "root/usr/libexec/idroid-pkgclient"), []byte("client"), 0o755)
	return dir, filepath.Join(dir, "root/private/var/jb")
}

func TestJailbreakInstallAndRefresh(t *testing.T) {
	dir, jb := phone(t)
	if err := installOrRefresh(from(tarOf(t, bootstrapTar...), nil), dir); err != nil {
		t.Fatal(err)
	}
	if !jailbreakInstalled(dir) || guestMode(filepath.Join(jb, "usr/bin/su")) != 0o4755 ||
		guestMode(filepath.Join(jb, "tmp")) != 0o777 {
		t.Fatal("not installed as it should be")
	}
	for _, f := range []string{"usr/bin/sbreload", "usr/bin/launchctl", "sbin/reboot", "Applications/Sileo.app/giveMeRoot"} {
		if read(t, filepath.Join(jb, f)) != "client" {
			t.Fatal(f)
		}
	}
	status := read(t, filepath.Join(jb, "Library/dpkg/status"))
	for _, s := range []string{"Status: hold ok installed\nVersion: 99:1.2.0-idroid\n", "Package: firmware\n"} {
		if !strings.Contains(status, s) {
			t.Fatal(status)
		}
	}
	if read(t, filepath.Join(jb, "usr/lib/TweakInject/a.dylib")) != "a" {
		t.Fatal("TweakInject")
	}
	if l, _ := os.Readlink(filepath.Join(jb, "Library/MobileSubstrate/DynamicLibraries")); l != "/var/jb/usr/lib/TweakInject" {
		t.Fatal(l)
	}
	if guestMode(filepath.Join(jb, "Library/dpkg/status")) != 0o644 {
		t.Fatal("status mode")
	}
	if l, _ := os.Readlink(filepath.Join(dir, "root/bin/sh")); l != "/var/jb/bin/sh" {
		t.Fatal(l)
	}
	// What the user removes is not restored, and a second refresh changes nothing.
	os.RemoveAll(filepath.Join(jb, "Applications/Sileo.app"))
	os.Remove(filepath.Join(jb, "usr/bin/dash"))
	if err := installOrRefresh(from(tarOf(t, bootstrapTar...), nil), dir); err != nil {
		t.Fatal(err)
	}
	if exists(filepath.Join(jb, "Applications/Sileo.app")) || isSymlink(filepath.Join(jb, "usr/bin/dash")) {
		t.Fatal("removed things are back")
	}
	if read(t, filepath.Join(jb, "Library/dpkg/status")) != status {
		t.Fatal("status changed")
	}
}

func TestJailbreakCutShort(t *testing.T) {
	dir, jb := phone(t)
	whole := tarOf(t, bootstrapTar...)
	// Cut inside an entry, and an archive whose writer failed after a clean end.
	for _, a := range []archive{from(whole[:3*512+1], nil), from(whole, io.ErrUnexpectedEOF)} {
		if err := installOrRefresh(a, dir); err == nil || jailbreakInstalled(dir) {
			t.Fatal("cut short, yet installed")
		}
		if !exists(filepath.Join(dir, pendingFile)) {
			t.Fatal("no marker")
		}
	}
	if err := installOrRefresh(nil, dir); err != nil || jailbreakInstalled(dir) {
		t.Fatal("with nothing downloaded")
	}
	if err := installOrRefresh(from(whole, nil), dir); err != nil || !jailbreakInstalled(dir) {
		t.Fatal("the next try: ", err)
	}
	if read(t, filepath.Join(jb, "usr/bin/sh2")) != "sh" {
		t.Fatal("hard link")
	}
}

func TestJailbreakArchiveStaysInside(t *testing.T) {
	dir, jb := phone(t)
	outside := t.TempDir()
	err := installOrRefresh(from(tarOf(t,
		entry_{name: "../escape", body: "x", mode: 0o644, kind: tar.TypeReg},
		entry_{name: "/./etc/abs", body: "x", mode: 0o644, kind: tar.TypeReg},
		entry_{name: "out", link: outside, kind: tar.TypeSymlink},
		entry_{name: "out/file", body: "x", mode: 0o644, kind: tar.TypeReg},
		entry_{name: "hard", link: "out/none", kind: tar.TypeLink},
		entry_{name: "Library/dpkg/status", body: "", mode: 0o644, kind: tar.TypeReg},
	), nil), dir)
	if err != nil {
		t.Fatal(err)
	}
	if exists(filepath.Join(jb, "../escape")) || exists(filepath.Join(outside, "file")) ||
		!exists(filepath.Join(jb, "etc/abs")) {
		t.Fatal("outside")
	}
}

func TestJailbreakDownloadAndSwitches(t *testing.T) {
	dir, _ := phone(t)
	body := "the file"
	sum := sha256.Sum256([]byte(body))
	line := "a.deb\t8\t" + hex.EncodeToString(sum[:]) + "\thttps://example.invalid/a\n"
	items, err := parseItems(line)
	if err != nil || len(items) != 1 {
		t.Fatal(err)
	}
	for _, bad := range []string{"", "../a\t8\t" + items[0].sha256 + "\thttps://x/a", strings.Replace(line, "https", "http", 1), line + line} {
		if _, err := parseItems(bad); err == nil {
			t.Fatalf("accepted %q", bad)
		}
	}
	downloads := filepath.Join(dir, downloadDir)
	served := func(text string) fetcher {
		return func(context.Context, string) (io.ReadCloser, error) {
			return io.NopCloser(strings.NewReader(text)), nil
		}
	}
	for _, wrong := range []string{"the fil", "the file!", "The file"} {
		if err := fetchItems(context.Background(), items, downloads, served(wrong)); err == nil {
			t.Fatal("accepted ", wrong)
		}
		if exists(filepath.Join(downloads, readyFile)) || exists(filepath.Join(downloads, "a.deb")) {
			t.Fatal("kept ", wrong)
		}
	}
	if err := fetchItems(context.Background(), items, downloads, served(body)); err != nil {
		t.Fatal(err)
	}
	// A right file is not fetched twice.
	if err := fetchItems(context.Background(), items, downloads, served("no")); err != nil {
		t.Fatal(err)
	}

	ctx := context.Background()
	if err := jailbreak(ctx, "tweaks", dir, "/nowhere"); err == nil {
		t.Fatal("tweaks with no jailbreak")
	}
	if err := installOrRefresh(from(tarOf(t, bootstrapTar...), nil), dir); err != nil {
		t.Fatal(err)
	}
	for _, step := range []struct {
		mode       string
		on, tweaks bool
	}{{"install", true, false}, {"tweaks", true, true}, {"install", true, true}, {"no-tweaks", true, false},
		{"tweaks", true, true}, {"off", false, false}, {"install", true, false}} {
		if err := jailbreak(ctx, step.mode, dir, "/nowhere"); err != nil {
			t.Fatal(step.mode, err)
		}
		if on, tweaks := readState(dir); on != step.on || tweaks != step.tweaks {
			t.Fatal(step.mode, on, tweaks)
		}
	}
}

// The whole of "install", with a stand-in for fwprep.
func TestJailbreakAfterReinstall(t *testing.T) {
	dir, jb := phone(t)
	bin := t.TempDir()
	archived := filepath.Join(bin, "jb.tar")
	os.WriteFile(archived, tarOf(t, bootstrapTar...), 0o644)
	body := "the file"
	sum := sha256.Sum256([]byte(body))
	stub := func(tarStatus string) {
		os.WriteFile(filepath.Join(bin, "fwprep"), []byte("#!/bin/sh\n"+
			"[ $2 = list ] && printf 'a\\t8\\t"+hex.EncodeToString(sum[:])+"\\thttps://x/a\\n' && exit\n"+
			"cat "+archived+"; exit "+tarStatus+"\n"), 0o755)
	}
	get := func(context.Context, string) (io.ReadCloser, error) {
		return io.NopCloser(strings.NewReader(body)), nil
	}
	ctx := context.Background()
	// Switches left from an iOS since erased.
	writeState(dir, true, true)
	stub("0")
	if err := jailbreakInstall(ctx, dir, bin, get); err != nil {
		t.Fatal(err)
	}
	if on, tweaks := readState(dir); !on || tweaks || !jailbreakInstalled(dir) || exists(filepath.Join(dir, downloadDir)) {
		t.Fatal("after a reinstall: ", on, tweaks)
	}
	// An install that does not finish: the next boot leaves it alone.
	os.RemoveAll(jb)
	stub("1")
	if err := jailbreakInstall(ctx, dir, bin, get); err == nil {
		t.Fatal("installed from a failed archive")
	}
	stub("0")
	if err := jailbreakRefresh(ctx, dir, bin); err != nil {
		t.Fatal(err)
	}
	if on, _ := readState(dir); on || jailbreakInstalled(dir) {
		t.Fatal("finished behind the user's back")
	}
}

// Upstream's Java against this port, on the same archive: IGSI_JB_TAR is "fwprep sileo tar" of
// the real downloads, IGSI_JB_OUT where to leave the root made of it, to be compared.
func TestJailbreakReal(t *testing.T) {
	path, dir := os.Getenv("IGSI_JB_TAR"), os.Getenv("IGSI_JB_OUT")
	if path == "" {
		t.Skip("IGSI_JB_TAR not set")
	}
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	client := filepath.Join(dir, "root/usr/libexec/idroid-pkgclient")
	os.MkdirAll(filepath.Dir(client), 0o755)
	os.WriteFile(client, []byte("client"), 0o755)
	if err := installOrRefresh(from(data, nil), dir); err != nil {
		t.Fatal(err)
	}
}
