// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from iDroid (https://github.com/tiann/idroid); changed 2026-12.

package main

import (
	"archive/zip"
	"compress/flate"
	"context"
	"errors"
	"fmt"
	"hash/crc32"
	"io"
	"net/http"
	"os"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
	"time"
)

const (
	chunk = 32 << 20
	// How often a chunk's progress is put on record: what a killed run can lose of it.
	record = 4 << 20
)

type downloader struct {
	url    string
	size   int64
	total  int64
	done   atomic.Int64
	client *http.Client

	etagLock sync.Mutex
	etag     string

	mismatches int // members whose checksum came out wrong, this run
}

// An error that trying again would not mend.
type fatal struct{ error }

func permanent(format string, args ...any) error { return fatal{fmt.Errorf(format, args...)} }

// open is the archive's bytes [from, to).
func (d *downloader) open(ctx context.Context, from, to int64) (io.ReadCloser, error) {
	ctx, cancel := context.WithCancel(ctx)
	req, err := http.NewRequestWithContext(ctx, "GET", d.url, nil)
	if err != nil {
		cancel()
		return nil, err
	}
	req.Header.Set("Range", fmt.Sprintf("bytes=%d-%d", from, to-1))
	d.etagLock.Lock()
	etag := d.etag
	d.etagLock.Unlock()
	if etag != "" {
		req.Header.Set("If-Range", etag)
	}
	res, err := d.client.Do(req)
	if err != nil {
		cancel()
		return nil, err
	}
	fail := func(err error) (io.ReadCloser, error) {
		res.Body.Close()
		cancel()
		return nil, err
	}
	switch res.StatusCode {
	case http.StatusPartialContent:
	case http.StatusOK:
		return fail(permanent("the firmware on Apple's server has changed"))
	case http.StatusNotFound, http.StatusGone:
		return fail(permanent("the firmware is no longer on Apple's server (%d)", res.StatusCode))
	default:
		return fail(fmt.Errorf("HTTP %d", res.StatusCode))
	}
	if want := fmt.Sprintf("bytes %d-%d/%d", from, to-1, d.size); res.Header.Get("Content-Range") != want {
		return fail(permanent("the firmware on Apple's server is not the expected one"))
	}
	if tag := res.Header.Get("ETag"); tag != "" && !strings.HasPrefix(tag, "W/") {
		d.etagLock.Lock()
		if d.etag == "" {
			d.etag = tag
		}
		d.etagLock.Unlock()
	}
	// A connection that stops giving is given up, not waited for.
	timer := time.AfterFunc(30*time.Second, cancel)
	return &body{res.Body, timer, cancel}, nil
}

type body struct {
	io.ReadCloser
	timer  *time.Timer
	cancel context.CancelFunc
}

func (b *body) Read(p []byte) (int, error) {
	b.timer.Reset(30 * time.Second)
	return b.ReadCloser.Read(p)
}

func (b *body) Close() error {
	b.timer.Stop()
	err := b.ReadCloser.Close()
	b.cancel()
	return err
}

// download brings every member that is not here yet, again after a wait when the network
// fails, until it is all here, ctx ends, or something a retry would not mend.
func (d *downloader) download(ctx context.Context, dir string) error {
	wait := 2
	for {
		err := d.try(ctx, dir, func() { wait = 2 })
		var f fatal
		switch {
		case err == nil:
			return nil
		case ctx.Err() != nil:
			return ctx.Err()
		case errors.As(err, &f), errors.Is(err, syscall.ENOSPC):
			return err
		}
		say("retry %d %v", wait, err)
		select {
		case <-ctx.Done():
			return ctx.Err()
		case <-time.After(time.Duration(wait) * time.Second):
		}
		wait = min(wait*2, 30)
	}
}

func (d *downloader) recount(dir string) {
	var have int64
	for _, m := range members {
		have += present(dir, m.name, int64(m.size))
	}
	d.done.Store(have)
	say("download %d %d", have, d.total)
}

func (d *downloader) try(ctx context.Context, dir string, progressed func()) error {
	d.recount(dir)
	missing := false
	for _, m := range members {
		if _, err := os.Stat(local(dir, m.name)); err != nil {
			missing = true
		}
	}
	if !missing {
		return nil
	}
	files, err := d.plan(ctx)
	if err != nil {
		return err
	}
	for _, m := range members {
		if _, err := os.Stat(local(dir, m.name)); err == nil {
			continue
		}
		if err := d.fetch(ctx, dir, files[m.name]); err != nil {
			return err
		}
		progressed()
		d.recount(dir)
	}
	return nil
}

// The list beside a .part says how much of each chunk is on the storage: a line "I" for
// chunk I whole, "I+N" for its first N bytes.
func readChunks(file string, size int64) []int64 {
	got := make([]int64, (size+chunk-1)/chunk)
	info, err := os.Stat(file + ".part")
	if err != nil || info.Size() > size {
		return got
	}
	text, err := os.ReadFile(file + ".part.chunks")
	if err != nil {
		return got
	}
	// Only lines ended by a newline: one cut short says more than is there.
	lines := strings.Split(string(text), "\n")
	for _, line := range lines[:len(lines)-1] {
		index, count, partial := strings.Cut(line, "+")
		i, err := strconv.Atoi(index)
		if err != nil || i < 0 || i >= len(got) {
			continue
		}
		whole := min(size, int64(i+1)*chunk) - int64(i)*chunk
		n := whole
		if partial {
			if n, err = strconv.ParseInt(count, 10, 64); err != nil || n < 0 || n > whole {
				continue
			}
		}
		got[i] = max(got[i], min(n, info.Size()-int64(i)*chunk))
	}
	return got
}

func (d *downloader) fetch(ctx context.Context, dir string, f *zip.File) error {
	offset, err := f.DataOffset()
	if err != nil {
		return err
	}
	size := int64(f.CompressedSize64)
	whole := local(dir, f.Name)
	part, list := whole+".part", whole+".part.chunks"
	got := readChunks(whole, size)
	file, err := os.OpenFile(part, os.O_CREATE|os.O_RDWR, 0o600)
	if err != nil {
		return err
	}
	defer file.Close()
	info, err := file.Stat()
	if err != nil {
		return err
	}
	if info.Size() != size {
		// What the list vouches for stays; what grows the file with zeros does not count.
		var b strings.Builder
		for i, n := range got {
			if n > 0 {
				fmt.Fprintf(&b, "%d+%d\n", i, n)
			}
		}
		if err := os.WriteFile(list, []byte(b.String()), 0o600); err != nil {
			return err
		}
		if err := file.Truncate(size); err != nil {
			return err
		}
	}
	log, err := os.OpenFile(list, os.O_CREATE|os.O_WRONLY|os.O_APPEND, 0o600)
	if err != nil {
		return err
	}
	defer log.Close()

	ctx, cancel := context.WithCancel(ctx)
	defer cancel()
	todo := make(chan int, len(got))
	for i, n := range got {
		if n < min(size, int64(i+1)*chunk)-int64(i)*chunk {
			todo <- i
		}
	}
	close(todo)
	var wg sync.WaitGroup
	var once sync.Once
	var failure error
	for range connections {
		wg.Add(1)
		go func() {
			defer wg.Done()
			buf := make([]byte, 256<<10)
			for i := range todo {
				from := int64(i) * chunk
				to := min(size, from+chunk)
				if err := d.fetchChunk(ctx, file, log, offset, i, from, from+got[i], to, buf); err != nil {
					once.Do(func() {
						failure = err
						cancel()
					})
					return
				}
			}
		}()
	}
	finished := make(chan struct{})
	go func() {
		wg.Wait()
		close(finished)
	}()
	for running := true; running; {
		select {
		case <-finished:
			running = false
		case <-time.After(500 * time.Millisecond):
		}
		say("download %d %d", d.done.Load(), d.total)
	}
	if failure != nil {
		return failure
	}
	if err := ctx.Err(); err != nil {
		return err
	}

	say("verify %s", f.Name)
	if _, err := file.Seek(0, io.SeekStart); err != nil {
		return err
	}
	var data io.Reader = file
	if f.Method == zip.Deflate {
		data = flate.NewReader(file)
	}
	crc := crc32.NewIEEE()
	dest := io.Writer(crc)
	var inflated *os.File
	if f.Method == zip.Deflate {
		if inflated, err = os.Create(part + ".inflated"); err != nil {
			return err
		}
		defer inflated.Close()
		dest = io.MultiWriter(crc, inflated)
	}
	n, err := io.CopyBuffer(dest, &stoppable{ctx, data}, make([]byte, 4<<20))
	if ctx.Err() != nil {
		return ctx.Err()
	}
	if errors.Is(err, syscall.ENOSPC) {
		return err
	}
	if err != nil || uint64(n) != f.UncompressedSize64 || crc.Sum32() != f.CRC32 {
		// The list says these bytes are there: without this they would be read again.
		os.Remove(part)
		os.Remove(list)
		os.Remove(part + ".inflated")
		// Not for ever: each time is gigabytes of somebody's connection.
		if d.mismatches++; d.mismatches > 2 {
			return permanent("%s: wrong checksum again, the server or the storage is at fault", f.Name)
		}
		return fmt.Errorf("%s: wrong checksum, downloading it again", f.Name)
	}
	if inflated != nil {
		// A file under its own name is never checked again: its bytes go first.
		if err := inflated.Sync(); err != nil {
			return err
		}
		if err := os.Rename(part+".inflated", whole); err != nil {
			return err
		}
		os.Remove(part)
	} else if err := os.Rename(part, whole); err != nil {
		return err
	}
	os.Remove(list)
	return nil
}

type stoppable struct {
	ctx context.Context
	r   io.Reader
}

func (s *stoppable) Read(p []byte) (int, error) {
	if err := s.ctx.Err(); err != nil {
		return 0, err
	}
	return s.r.Read(p)
}

// fetchChunk brings [at, to) of the member, which starts at `offset` of the archive.
func (d *downloader) fetchChunk(ctx context.Context, file, log *os.File, offset int64, i int,
	from, at, to int64, buf []byte) error {
	body, err := d.open(ctx, offset+at, offset+to)
	if err != nil {
		return err
	}
	defer body.Close()
	recorded := at
	// What got onto the storage goes on the list, data first.
	note := func() error {
		if at == recorded {
			return nil
		}
		if err := syscall.Fdatasync(int(file.Fd())); err != nil {
			return err
		}
		line := fmt.Sprintf("%d+%d\n", i, at-from)
		if at == to {
			line = fmt.Sprintf("%d\n", i)
		}
		if _, err := log.WriteString(line); err != nil {
			return err
		}
		recorded = at
		return nil
	}
	for at < to {
		n, err := body.Read(buf[:min(int64(len(buf)), to-at)])
		if n > 0 {
			if _, werr := file.WriteAt(buf[:n], at); werr != nil {
				return werr
			}
			at += int64(n)
			d.done.Add(int64(n))
		}
		if at-recorded >= record || at == to {
			if nerr := note(); nerr != nil {
				return nerr
			}
		}
		if err != nil && at < to {
			if nerr := note(); nerr != nil {
				return nerr
			}
			return fmt.Errorf("connection: %w", err)
		}
	}
	return nil
}
