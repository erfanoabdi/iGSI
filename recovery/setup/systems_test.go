// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"archive/zip"
	"bytes"
	"context"
	"fmt"
	"math/rand"
	"net/http"
	"net/http/httptest"
	"os"
	"path"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"testing"
)

// recovery/ui/systems.h lists the same systems, with what each downloads and needs.
func TestSystemsHeader(t *testing.T) {
	header, err := os.ReadFile("../ui/systems.h")
	if err != nil {
		t.Skip(err) // the test binary run away from the source
	}
	// {"key", "name", "device", "version", "build", "support", "note"..., download, needed,
	rows := regexp.MustCompile(`(?s)\{"(\w*)", "[^"]+", "[^"]+",\s*"[\d.]+", "(\w+)".*?(\d{8,}), (\d{8,}),`).
		FindAllStringSubmatch(string(header), -1)
	if len(rows) != len(targets) {
		t.Fatalf("%d systems in systems.h, %d here", len(rows), len(targets))
	}
	for _, row := range rows {
		key, build := row[1], row[2]
		s, known := targets[key]
		if !known {
			t.Errorf("%q: not known here", key)
			continue
		}
		var total uint64
		for _, m := range s.members {
			total += m.size
		}
		download, _ := strconv.ParseUint(row[3], 10, 64)
		needed, _ := strconv.ParseInt(row[4], 10, 64)
		if download != total || needed != s.needed {
			t.Errorf("%q: systems.h has %d and %d, here %d and %d", key, download, needed, total, s.needed)
		}
		// The TV's update is named by its content, not by its build.
		if !s.ota && !strings.Contains(s.url, "_"+build+"_") {
			t.Errorf("%q: build %s is not the one of %s", key, build, s.url)
		}
	}
}

// Each system through download and preparation, its members' names and order as pinned, its
// sizes made small.
func TestEverySystem(t *testing.T) {
	const record = `
[ "$1" = install ] || exit 2
echo "$@" >"$HOME/args"
while [ $# -gt 0 ]; do [ "$1" = -root ] && root=$2; [ "$1" = -firmware ] && fw=$2; shift; done
ls "$fw" >"$HOME/members"
mkdir -p "$root/sbin" && echo new >"$root/sbin/launchd"
echo step done
`
	for key, real := range targets {
		t.Run("system="+key, func(t *testing.T) {
			s := real
			s.needed = 1
			s.members = slices.Clone(real.members)
			random := rand.New(rand.NewSource(1))
			var archive []byte
			var names []string
			var b bytes.Buffer
			z := zip.NewWriter(&b)
			for i, m := range s.members {
				data := make([]byte, 1000+i)
				random.Read(data)
				s.members[i].size = uint64(len(data))
				names = append(names, path.Base(m.name))
				if s.ota {
					archive = data
					continue
				}
				w, err := z.CreateHeader(&zip.FileHeader{Name: m.name, Method: zip.Store})
				if err != nil {
					t.Fatal(err)
				}
				w.Write(data)
			}
			z.Close()
			if !s.ota {
				archive = b.Bytes()
			}
			s.size = int64(len(archive))
			chosen = s
			server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, q *http.Request) {
				var from, to int
				fmt.Sscanf(q.Header.Get("Range"), "bytes=%d-%d", &from, &to)
				w.Header().Set("Content-Range", fmt.Sprintf("bytes %d-%d/%d", from, to, len(archive)))
				w.WriteHeader(http.StatusPartialContent)
				w.Write(archive[from : to+1])
			}))
			defer server.Close()
			bin, dir := t.TempDir(), filepath.Join(t.TempDir(), key)
			if err := os.WriteFile(filepath.Join(bin, "fwprep"), []byte("#!/bin/sh\n"+record), 0o755); err != nil {
				t.Fatal(err)
			}
			if err := run(context.Background(), server.URL, dir, bin, false); err != nil {
				t.Fatal(err)
			}
			args, _ := os.ReadFile(filepath.Join(dir, "args"))
			want := fmt.Sprintf("install -keep -firmware %s -root %s -ikernel %s -device %s\n",
				filepath.Join(dir, "firmware"), filepath.Join(dir, "root.new"),
				filepath.Join(bin, "ikernel"), real.model)
			if string(args) != want {
				t.Errorf("fwprep %q, want %q", args, want)
			}
			got, _ := os.ReadFile(filepath.Join(dir, "members"))
			slices.Sort(names)
			have := strings.Fields(string(got))
			slices.Sort(have)
			if !slices.Equal(have, names) {
				t.Errorf("fwprep found %q, want %q", have, names)
			}
			if _, err := os.Stat(filepath.Join(dir, "root/sbin/launchd")); err != nil {
				t.Error(err)
			}
		})
	}
}
