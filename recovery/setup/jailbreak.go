// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from iDroid (https://github.com/tiann/idroid); changed 2026-12.

// The jailbreak: iDroid's opt-in "Sileo and rootless bootstrap" setting, Procursus's rootless
// bootstrap and Sileo under /private/var/jb, with its separate "tweak injection" switch.
//
// A port of iDroid's SileoDownload.java, SileoBootstrap.java and GuestFiles.setGuestMode
// (app/src/dev/idroid/panel at 3b16fdf4). Which files are downloaded, with their sizes and
// SHA-256, and what goes under var/jb, are fwprep's to say ("sileo list", "sileo tar"). Neither
// Procursus nor Sileo is part of iGSI: they come from their projects when the user asks.
//
//	igsi-setup -jailbreak install   download what is missing, install, switch on
//	igsi-setup -jailbreak refresh   before every boot with it on (igsi-boot)
//	igsi-setup -jailbreak off | tweaks | no-tweaks
//
// -dir is the system's directory, which holds root/. The switches are the file "jailbreak"
// there: absent is off, "on" is on, with "tweaks" for tweak injection.
package main

import (
	"archive/tar"
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"io/fs"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"syscall"
	"time"
)

const (
	stateFile = "jailbreak"
	// Beside root, not in it (SileoBootstrap.pending, SileoDownload.dir).
	pendingFile = ".sileo-installing"
	downloadDir = "sileo-download"
	readyFile   = "ready"
)

func jailbreak(ctx context.Context, mode, dir, bin string) error {
	switch mode {
	case "install":
		return locked(dir, func() error { return jailbreakInstall(ctx, dir, bin, httpsGet) })
	case "refresh":
		return locked(dir, func() error { return jailbreakRefresh(ctx, dir, bin) })
	case "off":
		// As iDroid: the switches go off, packages and icons stay.
		return locked(dir, func() error { return writeState(dir, false, false) })
	case "tweaks", "no-tweaks":
		return locked(dir, func() error {
			if on, _ := readState(dir); !on || !jailbreakInstalled(dir) {
				return errors.New("The device is not jailbroken.")
			}
			return writeState(dir, true, mode == "tweaks")
		})
	}
	return fmt.Errorf("unknown -jailbreak %q", mode)
}

func locked(dir string, f func() error) error {
	lock, err := os.OpenFile(filepath.Join(dir, "setup.lock"), os.O_CREATE|os.O_RDWR|syscall.O_NOFOLLOW, 0o600)
	if err != nil {
		return err
	}
	defer lock.Close()
	if err := syscall.Flock(int(lock.Fd()), syscall.LOCK_EX|syscall.LOCK_NB); err != nil {
		return errors.New("another setup is running")
	}
	return f()
}

func readState(dir string) (on, tweaks bool) {
	raw, err := os.ReadFile(filepath.Join(dir, stateFile))
	if err != nil {
		return false, false
	}
	words := strings.Fields(string(raw))
	for _, w := range words {
		on = on || w == "on"
		tweaks = tweaks || w == "tweaks"
	}
	return on, on && tweaks
}

func writeState(dir string, on, tweaks bool) error {
	path := filepath.Join(dir, stateFile)
	if !on {
		if err := os.Remove(path); err != nil && !os.IsNotExist(err) {
			return err
		}
	} else {
		text := "on\n"
		if tweaks {
			text += "tweaks\n"
		}
		tmp := path + ".new"
		os.Remove(tmp)
		if err := os.WriteFile(tmp, []byte(text), 0o644); err != nil {
			return err
		}
		if err := os.Rename(tmp, path); err != nil {
			return err
		}
	}
	syscall.Sync()
	return nil
}

// jailbreakInstalled is SileoBootstrap.isInstalled.
func jailbreakInstalled(dir string) bool {
	if _, err := os.Lstat(filepath.Join(dir, pendingFile)); err == nil {
		return false
	}
	jb := filepath.Join(dir, "root/private/var/jb")
	return isFile(filepath.Join(jb, "Library/dpkg/status")) || isFile(filepath.Join(jb, ".installed_dopamine"))
}

// jailbreakInstall is what turning iDroid's setting on does, and then what its next boot does:
// an installed bootstrap is used as it is, with nothing downloaded.
func jailbreakInstall(ctx context.Context, dir, bin string, get fetcher) error {
	if _, err := os.Stat(filepath.Join(dir, "root/sbin/launchd")); err != nil {
		return errors.New("iOS is not installed.")
	}
	downloads := filepath.Join(dir, downloadDir)
	if !jailbreakInstalled(dir) {
		// The switches of an iOS since erased are not this one's: tweaks are to be opted into
		// again, and a cancelled install is not to be finished by the next boot.
		if err := writeState(dir, false, false); err != nil {
			return err
		}
		if !isFile(filepath.Join(downloads, readyFile)) {
			list, err := exec.CommandContext(ctx, filepath.Join(bin, "fwprep"), "sileo", "list").Output()
			if err != nil {
				return fmt.Errorf("fwprep sileo list failed: %v", err)
			}
			items, err := parseItems(string(list))
			if err != nil {
				return err
			}
			if err := fetchItems(ctx, items, downloads, get); err != nil {
				return err
			}
		}
		say("step jailbreak")
		if err := installOrRefresh(sileoArchive(ctx, bin, downloads), dir); err != nil {
			// Downloads that did not install are not to be trusted (SileoDownload.reject).
			if ctx.Err() == nil && !jailbreakInstalled(dir) {
				os.Remove(filepath.Join(downloads, readyFile))
			}
			return err
		}
		clearDownloads(downloads)
	}
	_, tweaks := readState(dir)
	return writeState(dir, true, tweaks)
}

// jailbreakRefresh is GuestFiles.install's part before each boot with the setting on.
func jailbreakRefresh(ctx context.Context, dir, bin string) error {
	if on, _ := readState(dir); !on {
		return nil
	}
	downloads := filepath.Join(dir, downloadDir)
	var from archive
	if isFile(filepath.Join(downloads, readyFile)) {
		from = sileoArchive(ctx, bin, downloads)
	}
	err := installOrRefresh(from, dir)
	if jailbreakInstalled(dir) {
		clearDownloads(downloads)
	} else if err != nil {
		os.Remove(filepath.Join(downloads, readyFile))
	}
	return err
}

func clearDownloads(downloads string) {
	entries, _ := os.ReadDir(downloads)
	for _, e := range entries {
		os.Remove(filepath.Join(downloads, e.Name()))
	}
	os.Remove(downloads)
}

// ---- SileoDownload.java ----

type item struct {
	name, sha256, url string
	size              int64
}

var shaHex = regexp.MustCompile(`^[0-9a-fA-F]{64}$`)

// parseItems reads what fwprep names: lines of name, size, SHA-256 and URL, tabs between.
func parseItems(listing string) ([]item, error) {
	var items []item
	seen := map[string]bool{}
	for _, line := range strings.Split(listing, "\n") {
		if line == "" {
			continue
		}
		f := strings.Split(line, "\t")
		bad := fmt.Errorf("unexpected line from fwprep: %s", line)
		if len(f) != 4 || f[0] == "" || strings.ContainsAny(f[0], "/\\\x00\r") || strings.HasPrefix(f[0], ".") ||
			seen[f[0]] || !shaHex.MatchString(f[2]) || !strings.HasPrefix(f[3], "https://") {
			return nil, bad
		}
		size, err := strconv.ParseInt(f[1], 10, 64)
		if err != nil || size < 0 || size > 1<<32 {
			return nil, bad
		}
		seen[f[0]] = true
		items = append(items, item{name: f[0], size: size, sha256: strings.ToLower(f[2]), url: f[3]})
	}
	if len(items) == 0 {
		return nil, errors.New("fwprep names no files")
	}
	return items, nil
}

// fetcher gives the body of the file at an https URL.
type fetcher func(ctx context.Context, url string) (io.ReadCloser, error)

func httpsGet(ctx context.Context, url string) (io.ReadCloser, error) {
	ctx, cancel := context.WithCancel(ctx)
	client := &http.Client{
		Transport: &http.Transport{Proxy: http.ProxyFromEnvironment, ResponseHeaderTimeout: 30 * time.Second,
			TLSHandshakeTimeout: 20 * time.Second},
		// As Java's: a redirect to http is not followed.
		CheckRedirect: func(r *http.Request, via []*http.Request) error {
			if r.URL.Scheme != "https" || len(via) > 10 {
				return errors.New("redirected off https")
			}
			return nil
		},
	}
	req, err := http.NewRequestWithContext(ctx, "GET", url, nil)
	if err != nil {
		cancel()
		return nil, err
	}
	req.Header.Set("User-Agent", "iGSI")
	res, err := client.Do(req)
	if err != nil {
		cancel()
		return nil, err
	}
	if res.StatusCode != http.StatusOK {
		res.Body.Close()
		cancel()
		return nil, fmt.Errorf("%s answered %d", req.URL.Host, res.StatusCode)
	}
	// A connection that stops giving is given up, not waited for.
	timer := time.AfterFunc(30*time.Second, cancel)
	return &body{res.Body, timer, cancel}, nil
}

// fetchItems downloads what is not yet in dir. A file is kept under its name only once its
// size and SHA-256 are the ones fwprep names; "ready" says all of them are.
func fetchItems(ctx context.Context, items []item, dir string, get fetcher) error {
	if err := os.MkdirAll(dir, 0o700); err != nil {
		return err
	}
	ready := filepath.Join(dir, readyFile)
	if err := os.Remove(ready); err != nil && !os.IsNotExist(err) {
		return err
	}
	var total, done int64
	for _, it := range items {
		total += it.size
	}
	say("download %d %d", done, total)
	for _, it := range items {
		file := filepath.Join(dir, it.name)
		if st, err := os.Lstat(file); err == nil && st.Mode().IsRegular() && st.Size() == it.size {
			if f, err := os.Open(file); err == nil {
				got, err := checksum(f, io.Discard, it.size, nil)
				f.Close()
				if err == nil && got == it.sha256 {
					done += it.size
					say("download %d %d", done, total)
					continue
				}
			}
		}
		if err := fetchItem(ctx, it, file, get, done, total); err != nil {
			return err
		}
		done += it.size
	}
	f, err := os.OpenFile(ready, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0o600)
	if err != nil {
		return err
	}
	return f.Close()
}

func fetchItem(ctx context.Context, it item, file string, get fetcher, done, total int64) error {
	part := file + ".part"
	if err := os.Remove(part); err != nil && !os.IsNotExist(err) {
		return err
	}
	in, err := get(ctx, it.url)
	if err != nil {
		return fmt.Errorf("downloading %s: %w", it.name, err)
	}
	defer in.Close()
	out, err := os.OpenFile(part, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0o600)
	if err != nil {
		return err
	}
	said := time.Now()
	got, err := checksum(in, out, it.size, func(n int64) {
		if time.Since(said) >= 200*time.Millisecond || n == it.size {
			said = time.Now()
			say("download %d %d", done+n, total)
		}
	})
	if closed := out.Close(); err == nil {
		err = closed
	}
	if err == nil && got != it.sha256 {
		err = errors.New("not the expected file (SHA-256 differs)")
	}
	if err != nil {
		os.Remove(part)
		return fmt.Errorf("downloading %s: %w", it.name, err)
	}
	return os.Rename(part, file)
}

// checksum copies exactly size bytes, to the end of the stream, and gives their SHA-256.
func checksum(in io.Reader, out io.Writer, size int64, progress func(int64)) (string, error) {
	digest := sha256.New()
	buf := make([]byte, 65536)
	var got int64
	for {
		n, err := in.Read(buf)
		if n > 0 {
			if got += int64(n); got > size {
				return "", errors.New("more data than expected")
			}
			digest.Write(buf[:n])
			if _, werr := out.Write(buf[:n]); werr != nil {
				return "", werr
			}
			if progress != nil {
				progress(got)
			}
		}
		if err == io.EOF {
			break
		}
		if err != nil {
			return "", err
		}
	}
	if got != size {
		return "", errors.New("less data than expected")
	}
	return hex.EncodeToString(digest.Sum(nil)), nil
}

// archive is the tar of what goes under var/jb. Its Close fails for one not written whole.
type archive func() (io.ReadCloser, error)

type command struct {
	io.ReadCloser
	cmd *exec.Cmd
}

func (c command) Close() error {
	// The end of the archive's padding, so that fwprep is not killed writing it.
	io.Copy(io.Discard, c.ReadCloser)
	if err := c.cmd.Wait(); err != nil {
		return fmt.Errorf("fwprep sileo tar failed (%v)", err)
	}
	return nil
}

func sileoArchive(ctx context.Context, bin, downloads string) archive {
	return func() (io.ReadCloser, error) {
		cmd := exec.CommandContext(ctx, filepath.Join(bin, "fwprep"), "sileo", "tar", downloads)
		log, err := os.Create(filepath.Join(downloads, "fwprep.log"))
		if err != nil {
			return nil, err
		}
		defer log.Close()
		cmd.Stderr = log
		out, err := cmd.StdoutPipe()
		if err != nil {
			return nil, err
		}
		if err := cmd.Start(); err != nil {
			return nil, err
		}
		return command{out, cmd}, nil
	}
}

// ---- SileoBootstrap.java ----

// installOrRefresh installs the rootless bootstrap on first opt-in (from, nil when nothing is
// downloaded), or refreshes only iDroid's managed runtime shims when var/jb is already set up,
// so that packages, repositories or Sileo itself removed by the user are never restored.
func installOrRefresh(from archive, dir string) error {
	root := filepath.Join(dir, "root")
	jb := filepath.Join(root, "private/var/jb")
	initialized := jailbreakInstalled(dir)
	pending := filepath.Join(dir, pendingFile)
	if !initialized {
		if from == nil {
			return nil
		}
		if err := os.MkdirAll(jb, 0o755); err != nil {
			return err
		}
		// An archive can contain dpkg/status long before the last entry.
		// Mark only first extraction. Never replay it on an existing install.
		f, err := os.OpenFile(pending, os.O_CREATE|os.O_WRONLY, 0o600)
		if err != nil {
			return err
		}
		f.Close()
		if err := setGuestMode(jb, 0o755, true); err != nil {
			return err
		}
		in, err := from()
		if err != nil {
			return err
		}
		err = extractTar(in, jb)
		if closed := in.Close(); err == nil {
			err = closed
		}
		if err != nil {
			return err
		}
	}
	if err := refreshManagedRuntime(root, jb); err != nil {
		return err
	}
	if !initialized {
		// What says it is all there goes to storage after what it speaks of.
		syscall.Sync()
		if err := os.Remove(pending); err != nil {
			return err
		}
		syscall.Sync()
	}
	return nil
}

func refreshManagedRuntime(root, jb string) error {
	if !isDir(jb) {
		return nil
	}
	ensureDir := func(mode int, names ...string) error {
		for _, rel := range names {
			d := filepath.Join(jb, rel)
			if !isDir(d) {
				os.MkdirAll(d, 0o755)
			}
			if isDir(d) {
				if err := setGuestMode(d, mode, true); err != nil {
					return err
				}
			}
		}
		return nil
	}
	if err := ensureDir(0o755, "var/lib/apt", "var/lib/apt/lists", "var/lib/apt/lists/partial",
		"var/cache/apt", "var/cache/apt/archives", "var/cache/apt/archives/partial", "var/log/apt",
		"Library/dpkg", "Library/dpkg/info", "Library/dpkg/updates", "Library/dpkg/triggers"); err != nil {
		return err
	}
	if err := ensureDir(0o777, "var/lib/apt/sileolists", "var/lib/apt/sileolists/partial", "tmp"); err != nil {
		return err
	}
	marker := filepath.Join(jb, ".installed_dopamine")
	if !exists(marker) {
		f, err := os.OpenFile(marker, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0o644)
		if err != nil {
			return err
		}
		f.Close()
		if err := setGuestMode(marker, 0o644, false); err != nil {
			return err
		}
	}
	if err := ensureVirtualPackages(filepath.Join(jb, "Library/dpkg/status")); err != nil {
		return err
	}
	if err := normalizeTweakInjectLayout(jb); err != nil {
		return err
	}

	uicache := []byte("#!/var/jb/bin/sh\n" +
		"if [ -p /private/var/mobile/Media/iDroidInbox/.wake ]; then\n" +
		"  printf '1' > /private/var/mobile/Media/iDroidInbox/.wake 2>/dev/null || true\n" +
		"fi\n" +
		"exit 0\n")
	usrBin, sbin := filepath.Join(jb, "usr/bin"), filepath.Join(jb, "sbin")
	if err := ensureDir(0o755, "usr/bin", "sbin"); err != nil {
		return err
	}
	if err := writeWrapper(filepath.Join(usrBin, "uicache"), uicache); err != nil {
		return err
	}

	// iDroid's own, out of guest.tar.
	if client := filepath.Join(root, "usr/libexec/idroid-pkgclient"); isFile(client) {
		bytes, err := os.ReadFile(client)
		if err != nil {
			return err
		}
		names := []string{filepath.Join(usrBin, "sbreload"), filepath.Join(usrBin, "ldrestart"),
			filepath.Join(sbin, "reboot"), filepath.Join(usrBin, "launchctl")}
		if sileo := filepath.Join(jb, "Applications/Sileo.app"); isDir(sileo) {
			names = append(names, filepath.Join(sileo, "giveMeRoot"))
		}
		for _, name := range names {
			if err := writeWrapper(name, bytes); err != nil {
				return err
			}
		}
	}

	if exists(filepath.Join(jb, "bin/sh")) {
		rootBin := filepath.Join(root, "bin")
		if !isDir(rootBin) {
			os.MkdirAll(rootBin, 0o755)
		}
		if isDir(rootBin) {
			if err := setGuestMode(rootBin, 0o755, true); err != nil {
				return err
			}
		}
		if sh := filepath.Join(rootBin, "sh"); !exists(sh) && !isSymlink(sh) {
			if err := os.Symlink("/var/jb/bin/sh", sh); err != nil {
				return err
			}
		}
	}
	return nil
}

// normalizeTweakInjectLayout makes usr/lib/TweakInject the real directory and
// Library/MobileSubstrate/DynamicLibraries a symlink to it. Safe to retry at any step.
func normalizeTweakInjectLayout(jb string) error {
	tweakInject := filepath.Join(jb, "usr/lib/TweakInject")
	dynLibs := filepath.Join(jb, "Library/MobileSubstrate/DynamicLibraries")
	if isSymlink(tweakInject) {
		target, err := os.Readlink(tweakInject)
		if err != nil {
			return err
		}
		if !strings.Contains(target, "DynamicLibraries") {
			return nil
		}
		if err := os.Remove(tweakInject); err != nil {
			return err
		}
	}
	st, err := os.Lstat(dynLibs)
	if err != nil || !st.IsDir() {
		return nil
	}
	if !isDir(tweakInject) {
		if err := os.MkdirAll(tweakInject, 0o755); err != nil {
			return fmt.Errorf("cannot create %s: %w", tweakInject, err)
		}
	}
	if err := setGuestMode(tweakInject, 0o755, true); err != nil {
		return err
	}
	children, err := os.ReadDir(dynLibs)
	if err != nil {
		return err
	}
	for _, child := range children {
		if err := os.Rename(filepath.Join(dynLibs, child.Name()), filepath.Join(tweakInject, child.Name())); err != nil {
			return err
		}
	}
	if err := os.Remove(dynLibs); err != nil {
		return err
	}
	return os.Symlink("/var/jb/usr/lib/TweakInject", dynLibs)
}

var virtualPackages = [][3]string{
	{"firmware", "27.2.1", "Virtual iOS firmware version package"},
	{"cy+os.ios", "27.2.1", "Virtual iOS operating system package"},
	{"cy+cpu.arm64", "0", "Virtual arm64 CPU architecture package"},
	{"org.swift.libswift", "5.0", "Virtual Swift runtime package"},
	{"libkrw0-plugin", "1.0", "Virtual libkrw plugin placeholder"},
}

func ensureVirtualPackages(status string) error {
	if !isFile(status) {
		return nil
	}
	raw, err := os.ReadFile(status)
	if err != nil {
		return err
	}
	var repaired []string
	for i, line := range strings.Split(string(raw), "\n") {
		if i > 0 && strings.HasPrefix(line, "Package: ") && repaired[len(repaired)-1] != "" {
			repaired = append(repaired, "")
		}
		repaired = append(repaired, line)
	}
	text := strings.Join(repaired, "\n")
	updated := holdLaunchctl(text)
	var add strings.Builder
	for _, p := range virtualPackages {
		header := "Package: " + p[0] + "\n"
		if !strings.HasPrefix(text, header) && !strings.Contains(text, "\n"+header) {
			add.WriteString("\nPackage: " + p[0] + "\nStatus: install ok installed\nPriority: required\n" +
				"Section: System\nMaintainer: iDroid\nArchitecture: iphoneos-arm64\nVersion: " + p[1] +
				"\nDescription: " + p[2] + "\n")
		}
	}
	if add.Len() > 0 {
		if updated != "" && !strings.HasSuffix(updated, "\n") {
			updated += "\n"
		}
		updated += add.String()
	}
	if updated == string(raw) {
		return nil
	}
	tmp, err := createNewTemp(status + ".new")
	if err != nil {
		return err
	}
	_, err = io.WriteString(tmp, updated)
	if closed := tmp.Close(); err == nil {
		err = closed
	}
	if err != nil {
		return err
	}
	// As dpkg leaves it, whatever the umask: Sileo reads it.
	if err := setGuestMode(status+".new", 0o644, false); err != nil {
		return err
	}
	return os.Rename(status+".new", status)
}

// holdLaunchctl keeps apt from putting the bootstrap's launchctl back over the command that
// works here (tools/fwprep/sileo.go).
func holdLaunchctl(status string) string {
	lines := strings.Split(status, "\n")
	in := false
	for i, line := range lines {
		switch {
		case strings.HasPrefix(line, "Package: "):
			in = line == "Package: launchctl"
		case in && line == "Status: install ok installed":
			lines[i] = "Status: hold ok installed"
		case in && strings.HasPrefix(line, "Version: "):
			lines[i] = "Version: 99:1.2.0-idroid"
		}
	}
	return strings.Join(lines, "\n")
}

func writeWrapper(file string, wrapper []byte) error {
	if !isDir(filepath.Dir(file)) {
		return nil
	}
	if !isSymlink(file) && isFile(file) {
		if old, err := os.ReadFile(file); err == nil && bytes.Equal(old, wrapper) {
			return setGuestMode(file, 0o755, false)
		}
	}
	tmp := file + ".new"
	out, err := createNewTemp(tmp)
	if err != nil {
		return err
	}
	_, err = out.Write(wrapper)
	if closed := out.Close(); err == nil {
		err = closed
	}
	if err != nil {
		return err
	}
	if err := setGuestMode(tmp, 0o755, false); err != nil {
		return err
	}
	return os.Rename(tmp, file)
}

// within says whether path is dir or in it, both canonical.
func within(path, dir string) bool {
	return path == dir || strings.HasPrefix(path, dir+"/")
}

// canonical is RealPath.canonical: links resolved, absent components appended.
func canonical(path string) (string, error) {
	var missing []string
	for {
		resolved, err := filepath.EvalSymlinks(path)
		if err == nil {
			return filepath.Join(append([]string{resolved}, missing...)...), nil
		}
		if !errors.Is(err, fs.ErrNotExist) || isSymlink(path) || filepath.Dir(path) == path {
			return "", err
		}
		missing = append([]string{filepath.Base(path)}, missing...)
		path = filepath.Dir(path)
	}
}

func parentInsideRoot(dst, destRoot, rootCanon string) bool {
	for cur := filepath.Dir(dst); ; cur = filepath.Dir(cur) {
		if _, err := os.Lstat(cur); err == nil {
			canon, err := canonical(cur)
			if err != nil || !within(canon, rootCanon) {
				return false
			}
		}
		if cur == destRoot {
			return true
		}
		if filepath.Dir(cur) == cur {
			return false
		}
	}
}

func mkdirs0755(dir, stopAt string) error {
	stopCanon, err := canonical(stopAt)
	if err != nil {
		return err
	}
	if !isDir(dir) {
		os.MkdirAll(dir, 0o755)
	}
	for d := dir; ; d = filepath.Dir(d) {
		if isDir(d) {
			canon, err := canonical(d)
			if err != nil {
				return err
			}
			if within(canon, stopCanon) {
				if err := setGuestMode(d, 0o755, true); err != nil {
					return err
				}
			}
		}
		if d == stopAt || filepath.Dir(d) == d {
			return nil
		}
	}
}

func hasParentTraversal(rel string) bool {
	for _, seg := range strings.Split(rel, "/") {
		if seg == ".." {
			return true
		}
	}
	return false
}

func relative(name string) string {
	for strings.HasPrefix(name, "./") || strings.HasPrefix(name, "/") {
		name = strings.TrimPrefix(strings.TrimPrefix(name, "./"), "/")
	}
	return name
}

func extractTar(in io.Reader, destRoot string) error {
	rootCanon, err := canonical(destRoot)
	if err != nil {
		return err
	}
	tr := tar.NewReader(in)
	for {
		h, err := tr.Next()
		if err == io.EOF {
			return nil
		}
		if err != nil {
			return err
		}
		name := relative(h.Name)
		if name == "" || name == "." {
			continue
		}
		dst := filepath.Join(destRoot, name)
		if strings.IndexByte(name, 0) >= 0 || hasParentTraversal(name) || dst == destRoot ||
			!parentInsideRoot(dst, destRoot, rootCanon) {
			continue
		}
		mode := int(h.Mode & 0o7777)
		switch h.Typeflag {
		case tar.TypeDir:
			if isSymlink(dst) {
				os.Remove(dst)
			}
			if err := mkdirs0755(dst, destRoot); err != nil {
				return err
			}
			if mode > 0 {
				if err := setGuestMode(dst, mode, true); err != nil {
					return err
				}
			}
		case tar.TypeSymlink:
			if err := mkdirs0755(filepath.Dir(dst), destRoot); err != nil {
				return err
			}
			if err := remove(dst); err != nil {
				return err
			}
			if err := os.Symlink(h.Linkname, dst); err != nil {
				return err
			}
		case tar.TypeLink:
			rel := relative(h.Linkname)
			if rel == "" || hasParentTraversal(rel) {
				continue
			}
			target := filepath.Join(destRoot, rel)
			// An unresolved source cannot be checked against the root: skip the entry.
			canon, err := filepath.EvalSymlinks(target)
			if err != nil || canon == rootCanon || !within(canon, rootCanon) {
				continue
			}
			// Never unlink dst where it and target are the same file.
			if a, err := os.Lstat(dst); err == nil && a.Mode()&fs.ModeSymlink == 0 {
				if b, err := os.Stat(target); err == nil {
					if a, err := os.Stat(dst); err == nil && os.SameFile(a, b) {
						continue
					}
				}
			}
			if err := mkdirs0755(filepath.Dir(dst), destRoot); err != nil {
				return err
			}
			if err := remove(dst); err != nil {
				return err
			}
			if err := os.Link(target, dst); err != nil && isFile(target) {
				src, err := os.Open(target)
				if err != nil {
					return err
				}
				if mode == 0 {
					mode = 0o755
				}
				err = writeFile(dst, src, mode)
				src.Close()
				if err != nil {
					return err
				}
			}
		case tar.TypeReg:
			if err := mkdirs0755(filepath.Dir(dst), destRoot); err != nil {
				return err
			}
			if err := remove(dst); err != nil {
				return err
			}
			if mode == 0 {
				mode = 0o644
			}
			if err := writeFile(dst, tr, mode); err != nil {
				return err
			}
		}
	}
}

func writeFile(dst string, from io.Reader, mode int) error {
	tmp := dst + ".new"
	out, err := createNewTemp(tmp)
	if err != nil {
		return err
	}
	_, err = io.Copy(out, from)
	if closed := out.Close(); err == nil {
		err = closed
	}
	if err != nil {
		return err
	}
	if err := setGuestMode(tmp, mode, false); err != nil {
		return err
	}
	return os.Rename(tmp, dst)
}

func createNewTemp(tmp string) (*os.File, error) {
	if st, err := os.Lstat(tmp); err == nil && st.IsDir() {
		return nil, fmt.Errorf("temporary path is a directory: %s", tmp)
	}
	if err := remove(tmp); err != nil {
		return nil, err
	}
	return os.OpenFile(tmp, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0o600)
}

// setGuestMode is GuestFiles.setGuestMode: the bits the guest sees that the host's file
// cannot have (set-uid, a file its owner cannot write) are in an xattr that ikernel reads.
func setGuestMode(path string, mode int, directory bool) error {
	guest := mode & 0o7777
	host := guest&0o777 | 0o600
	if directory {
		host |= 0o100
	}
	if err := os.Chmod(path, fs.FileMode(host)); err != nil {
		return err
	}
	const name = "user.idroid.mode"
	if guest != host {
		if err := syscall.Setxattr(path, name, []byte{byte(guest), byte(guest >> 8)}, 0); err != nil {
			return fmt.Errorf("setxattr %s %o %s: %w", name, guest, path, err)
		}
	} else {
		syscall.Removexattr(path, name)
	}
	return nil
}

// remove is Files.deleteIfExists.
func remove(path string) error {
	if err := os.Remove(path); err != nil && !os.IsNotExist(err) {
		return err
	}
	return nil
}

func exists(path string) bool { _, err := os.Stat(path); return err == nil }
func isDir(path string) bool  { st, err := os.Stat(path); return err == nil && st.IsDir() }
func isFile(path string) bool {
	st, err := os.Stat(path)
	return err == nil && st.Mode().IsRegular()
}
func isSymlink(path string) bool {
	st, err := os.Lstat(path)
	return err == nil && st.Mode()&fs.ModeSymlink != 0
}
