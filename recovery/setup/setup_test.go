// SPDX-License-Identifier: GPL-3.0-or-later

package main

// go test . on Linux: igsi-setup against a server on this machine, with a shell script in
// fwprep's place.

import (
	"archive/zip"
	"bytes"
	"context"
	"errors"
	"fmt"
	"math/rand"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync/atomic"
	"syscall"
	"testing"
	"time"
)

const goodFwprep = `
[ "$1" = install ] || exit 2
while [ $# -gt 0 ]; do [ "$1" = -root ] && root=$2; [ "$1" = -firmware ] && fw=$2; shift; done
[ -f "$fw/big.aea" ] && [ -f "$fw/small.im4p" ] || { echo "error no firmware"; exit 1; }
echo step system; echo progress 1 1
mkdir -p "$root/sbin" && echo new >"$root/sbin/launchd"
echo step done
`

type fixture struct {
	dir, bin string
	archive  []byte
	big      []byte
	served   atomic.Int64
	damage   atomic.Bool  // turns a byte of what is served
	cut      atomic.Int64 // ends a response after so many bytes
	server   *httptest.Server
}

func newFixture(t *testing.T, fwprep string) *fixture {
	f := &fixture{dir: t.TempDir(), bin: t.TempDir()}
	f.big = make([]byte, chunk+3<<20)
	rand.New(rand.NewSource(1)).Read(f.big)
	var b bytes.Buffer
	z := zip.NewWriter(&b)
	w, _ := z.CreateHeader(&zip.FileHeader{Name: "Firmware/small.im4p", Method: zip.Deflate})
	w.Write(bytes.Repeat([]byte("tree"), 1000))
	w, _ = z.CreateHeader(&zip.FileHeader{Name: "big.aea", Method: zip.Store})
	w.Write(f.big)
	z.Close()
	f.archive = b.Bytes()
	r, err := zip.NewReader(bytes.NewReader(f.archive), int64(len(f.archive)))
	if err != nil {
		t.Fatal(err)
	}
	chosen = target{model: "Test1,1", size: int64(len(f.archive)), needed: 1}
	for _, m := range r.File {
		chosen.members = append(chosen.members, member{m.Name, m.CompressedSize64})
	}
	f.fwprep(t, fwprep)
	f.server = httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, q *http.Request) {
		var from, to int
		fmt.Sscanf(q.Header.Get("Range"), "bytes=%d-%d", &from, &to)
		part := bytes.Clone(f.archive[from : to+1])
		if f.damage.Load() && len(part) > 1<<20 {
			part[1000] ^= 1
		}
		w.Header().Set("Content-Range", fmt.Sprintf("bytes %d-%d/%d", from, to, len(f.archive)))
		w.Header().Set("Content-Length", fmt.Sprint(len(part)))
		w.WriteHeader(http.StatusPartialContent)
		if n := f.cut.Load(); n > 0 && int64(len(part)) > n {
			part = part[:n]
		}
		n, _ := w.Write(part)
		f.served.Add(int64(n))
	}))
	t.Cleanup(f.server.Close)
	return f
}

func (f *fixture) fwprep(t *testing.T, script string) {
	if err := os.WriteFile(filepath.Join(f.bin, "fwprep"), []byte("#!/bin/sh\n"+script), 0o755); err != nil {
		t.Fatal(err)
	}
}

func (f *fixture) run(ctx context.Context) error { return run(ctx, f.server.URL, f.dir, f.bin, false) }

func (f *fixture) put(t *testing.T, name, text string) {
	p := filepath.Join(f.dir, name)
	os.MkdirAll(filepath.Dir(p), 0o755)
	if err := os.WriteFile(p, []byte(text), 0o644); err != nil {
		t.Fatal(err)
	}
}

func (f *fixture) is(t *testing.T, name, want string) {
	t.Helper()
	got, err := os.ReadFile(filepath.Join(f.dir, name))
	if want == "" && errors.Is(err, os.ErrNotExist) {
		return
	}
	if err != nil || strings.TrimSpace(string(got)) != want {
		t.Errorf("%s: %q, %v; want %q", name, got, err, want)
	}
}

func TestInstall(t *testing.T) {
	f := newFixture(t, goodFwprep)
	os.Mkdir(filepath.Join(f.dir, "root"), 0o770) // init's, empty
	if err := f.run(context.Background()); err != nil {
		t.Fatal(err)
	}
	f.is(t, "root/sbin/launchd", "new")
	for _, gone := range []string{"firmware", "root.new", "root.old"} {
		if _, err := os.Stat(filepath.Join(f.dir, gone)); err == nil {
			t.Errorf("%s is left", gone)
		}
	}
}

// Only the root of the system chosen is replaced, even one with directories made read-only.
func TestReinstallLeavesTheRest(t *testing.T) {
	f := newFixture(t, goodFwprep)
	for _, name := range []string{"root/sbin/launchd", "root/locked/file", "root.old/locked/file",
		"disks/disk0s1", "aks.key", "pad/root/sbin/launchd", "pad/firmware/x.part"} {
		f.put(t, name, "old")
	}
	os.Chmod(filepath.Join(f.dir, "root/locked"), 0o555)
	os.Chmod(filepath.Join(f.dir, "root.old/locked"), 0o555)
	if err := f.run(context.Background()); err != nil {
		t.Fatal(err)
	}
	f.is(t, "root/sbin/launchd", "new")
	f.is(t, "root/locked/file", "")
	f.is(t, "root.old/locked/file", "")
	for _, name := range []string{"disks/disk0s1", "aks.key", "pad/root/sbin/launchd", "pad/firmware/x.part"} {
		f.is(t, name, "old")
	}
}

func TestResume(t *testing.T) {
	f := newFixture(t, goodFwprep)
	f.cut.Store(9 << 20)
	ctx, cancel := context.WithTimeout(context.Background(), time.Second)
	defer cancel()
	if err := f.run(ctx); err == nil {
		t.Fatal("done with half a download")
	}
	f.is(t, "root/sbin/launchd", "")
	f.cut.Store(0)
	f.served.Store(0)
	if err := f.run(context.Background()); err != nil {
		t.Fatal(err)
	}
	f.is(t, "root/sbin/launchd", "new")
	if n := f.served.Load(); n > int64(len(f.archive))-(8<<20) {
		t.Errorf("%d bytes were downloaded again", n)
	}
}

func TestChecksum(t *testing.T) {
	f := newFixture(t, goodFwprep)
	f.damage.Store(true)
	err := f.run(context.Background())
	if err == nil || !strings.Contains(err.Error(), "wrong checksum again") {
		t.Fatalf("got %v", err)
	}
	f.is(t, "root/sbin/launchd", "")
	f.damage.Store(false)
	if err := f.run(context.Background()); err != nil {
		t.Fatal(err)
	}
}

// A failed preparation leaves the old system and the download.
func TestPrepareFails(t *testing.T) {
	f := newFixture(t, "echo step system; echo 'error write x: no space left on device'; exit 1")
	f.put(t, "root/sbin/launchd", "old")
	err := f.run(context.Background())
	if err == nil || !strings.Contains(explain(err), "storage is full") {
		t.Fatalf("got %v", err)
	}
	f.is(t, "root/sbin/launchd", "old")
	f.served.Store(0)
	f.fwprep(t, goodFwprep)
	if err := f.run(context.Background()); err != nil {
		t.Fatal(err)
	}
	if n := f.served.Load(); n != 0 {
		t.Errorf("%d bytes were downloaded again", n)
	}
	f.is(t, "root/sbin/launchd", "new")
}

// What fwprep finds damaged is downloaded again at the next try, and only that.
func TestDamagedMember(t *testing.T) {
	f := newFixture(t, "")
	big := filepath.Join(f.dir, "firmware", "big.aea")
	f.fwprep(t, "echo 'error system volume: "+big+": invalid segment #3 HMAC: 00; expected 01'; exit 1")
	err := f.run(context.Background())
	if err == nil || !strings.Contains(err.Error(), "damaged") {
		t.Fatalf("got %v", err)
	}
	if _, err := os.Stat(big); err == nil {
		t.Error("the damaged file is left")
	}
	if _, err := os.Stat(filepath.Join(f.dir, "firmware", "small.im4p")); err != nil {
		t.Error("the sound one is gone")
	}
}

func TestTooLittleStorage(t *testing.T) {
	f := newFixture(t, goodFwprep)
	chosen.needed = 1 << 60
	err := f.run(context.Background())
	if err == nil || !strings.Contains(err.Error(), "not enough free storage") {
		t.Fatalf("got %v", err)
	}
	if f.served.Load() != 0 {
		t.Error("something was downloaded")
	}
}

func TestOneAtATime(t *testing.T) {
	f := newFixture(t, goodFwprep)
	lock, _ := os.Create(filepath.Join(f.dir, "setup.lock"))
	defer lock.Close()
	syscall.Flock(int(lock.Fd()), syscall.LOCK_EX)
	if err := f.run(context.Background()); err == nil || !strings.Contains(err.Error(), "another setup") {
		t.Fatalf("got %v", err)
	}
}
