// bench measures iDroid on the phone itself, over ikernel's panel link, so that USB bandwidth
// does not limit the frames: its Unix socket (run as root), else TCP 127.0.0.1:27042
// (setprop persist.idroid.panel_tcp 1, then restart iOS).
//
//	CGO_ENABLED=0 GOOS=linux GOARCH=arm64 go build -o idroid-bench bench.go glass.go
//	adb -s SERIAL push idroid-bench /data/local/tmp/
//	idroid-bench cpu                      single- and all-core integer work
//	idroid-bench launch X Y               tap at (X,Y); first changed frame and settled, ms
//	idroid-bench home                     press Home
//	idroid-bench scroll X1 Y1 X2 Y2 N     N swipes there and back; frames delivered and gaps
//	idroid-bench temp                     hottest CPU, AP and battery temperatures
//
// Coordinates are 0..1 across the panel. Hold /data/local/tmp/screen.lock while it runs.
package main

import (
	"encoding/binary"
	"fmt"
	"io"
	"math"
	"net"
	"os"
	"path/filepath"
	"runtime"
	"slices"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"
)

const (
	magicFrame = 0x42464449
	magicTouch = 0x43544449
	magicKey   = 0x594B4449
)

var (
	mu     sync.Mutex
	frames []time.Time // arrival of each frame's header: the link sends only changed pictures
	conn   net.Conn
)

func read() {
	var h [16]byte
	for {
		if _, err := io.ReadFull(conn, h[:]); err != nil {
			return
		}
		if binary.LittleEndian.Uint32(h[:]) != magicFrame {
			continue // power and peripheral messages are header only
		}
		at := time.Now()
		w := binary.LittleEndian.Uint32(h[4:])
		ht := binary.LittleEndian.Uint32(h[8:])
		if _, err := io.CopyN(io.Discard, conn, int64(w)*int64(ht)*4); err != nil {
			return
		}
		mu.Lock()
		frames = append(frames, at)
		mu.Unlock()
	}
}

// ikernel lets only its own user (2900) through its socket: this thread is that user for the
// connect, as in display/host.cpp.
func dialSocket() (net.Conn, error) {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	keep := ^uintptr(0)
	self := uintptr(os.Geteuid())
	if _, _, e := syscall.RawSyscall(syscall.SYS_SETRESUID, keep, 2900, keep); e != 0 {
		return nil, e
	}
	c, err := net.Dial("unix", "/data/idroid/tmp/panel.sock")
	if _, _, e := syscall.RawSyscall(syscall.SYS_SETRESUID, keep, self, keep); e != 0 {
		panic(e)
	}
	return c, err
}

func connect() {
	c, err := dialSocket()
	if err != nil {
		c, err = net.Dial("tcp", "127.0.0.1:27042")
	}
	if err != nil {
		panic(err)
	}
	conn = c
	go read()
	time.Sleep(700 * time.Millisecond) // the first frame, sent on connect
}

func send(words ...uint32) {
	b := make([]byte, 4*len(words))
	for i, w := range words {
		binary.LittleEndian.PutUint32(b[4*i:], w)
	}
	conn.Write(b)
}

func touch(phase int, x, y float64) {
	send(magicTouch, 0, uint32(phase), math.Float32bits(float32(x)), math.Float32bits(float32(y)))
}

func swipe(x1, y1, x2, y2 float64, d time.Duration) {
	steps := int(d / (16 * time.Millisecond))
	touch(0, x1, y1)
	for k := 1; k <= steps; k++ {
		time.Sleep(d / time.Duration(steps))
		f := float64(k) / float64(steps)
		touch(1, x1+(x2-x1)*f, y1+(y2-y1)*f)
	}
	touch(2, x2, y2)
}

func since(start time.Time) []time.Time {
	mu.Lock()
	defer mu.Unlock()
	i, _ := slices.BinarySearchFunc(frames, start, time.Time.Compare)
	return slices.Clone(frames[i:])
}

// settle waits until no frame has come for quiet, and returns those after start.
func settle(start time.Time, quiet, limit time.Duration) []time.Time {
	for {
		time.Sleep(20 * time.Millisecond)
		got := since(start)
		if time.Since(start) > limit || len(got) > 0 && time.Since(got[len(got)-1]) > quiet {
			return got
		}
	}
}

func ms(d time.Duration) float64 { return float64(d) / 1e6 }

func num(s string) float64 {
	v, err := strconv.ParseFloat(s, 64)
	if err != nil {
		panic(err)
	}
	return v
}

// Branchy integer work, nearer to what a launch does than a hashing instruction.
func spin(n int) uint64 {
	x := uint64(88172645463325252)
	var acc uint64
	for range n {
		x ^= x << 13
		x ^= x >> 7
		x ^= x << 17
		if x&1 == 0 {
			acc += x % 1000003
		} else {
			acc ^= x / 7
		}
	}
	return acc
}

var sink [64]uint64

func temps() string {
	m := map[string]int{}
	zones, _ := filepath.Glob("/sys/class/thermal/thermal_zone*")
	for _, z := range zones {
		t, _ := os.ReadFile(z + "/type")
		v, _ := os.ReadFile(z + "/temp")
		n, err := strconv.Atoi(strings.TrimSpace(string(v)))
		if err != nil || n < 0 {
			continue
		}
		// Zone names differ between devices: any that names these.
		for _, k := range []string{"cpu", "soc", "ap_ntc", "battery"} {
			if strings.HasPrefix(strings.TrimSpace(string(t)), k) && n > m[k] {
				m[k] = n
			}
		}
	}
	return fmt.Sprintf("cpu=%.1f ap=%.1f batt=%.1f", float64(max(m["cpu"], m["soc"]))/1000,
		float64(m["ap_ntc"])/1000, float64(m["battery"])/1000)
}

func main() {
	a := os.Args[1:]
	switch a[0] {
	case "cpu":
		t := time.Now()
		sink[0] = spin(150e6)
		one := time.Since(t)
		t = time.Now()
		var wg sync.WaitGroup
		for i := range runtime.NumCPU() {
			wg.Add(1)
			go func() { defer wg.Done(); sink[i] = spin(100e6) }()
		}
		wg.Wait()
		fmt.Printf("cpu single_ms=%.0f all_ms=%.0f\n", ms(one), ms(time.Since(t)))
	case "launch":
		connect()
		start := time.Now()
		touch(0, num(a[1]), num(a[2]))
		time.Sleep(60 * time.Millisecond)
		touch(2, num(a[1]), num(a[2]))
		got := settle(start, 1500*time.Millisecond, 20*time.Second)
		if len(got) == 0 {
			fmt.Println("launch nothing changed")
			return
		}
		worst := time.Duration(0)
		for i := 1; i < len(got); i++ {
			worst = max(worst, got[i].Sub(got[i-1]))
		}
		at := make([]string, len(got))
		for i, t := range got {
			at[i] = fmt.Sprintf("%.0f", ms(t.Sub(start)))
		}
		fmt.Printf("launch first_ms=%.0f settled_ms=%.0f frames=%d worst_gap_ms=%.0f at=%s\n",
			ms(got[0].Sub(start)), ms(got[len(got)-1].Sub(start)), len(got), ms(worst), strings.Join(at, ","))
	case "home":
		connect()
		send(magicKey, 0x0C, 0x40, 1, 0)
		time.Sleep(80 * time.Millisecond)
		send(magicKey, 0x0C, 0x40, 0, 0)
		time.Sleep(1500 * time.Millisecond)
	case "scroll":
		connect()
		x1, y1, x2, y2 := num(a[1]), num(a[2]), num(a[3]), num(a[4])
		var total, over int
		var span time.Duration
		var gaps []float64
		for i := range int(num(a[5])) {
			start := time.Now()
			if i%2 == 0 {
				swipe(x1, y1, x2, y2, 300*time.Millisecond)
			} else {
				swipe(x2, y2, x1, y1, 300*time.Millisecond)
			}
			// A fixed window, the gesture and the fling after it, so that runs compare.
			time.Sleep(time.Until(start.Add(1300 * time.Millisecond)))
			got := since(start)
			total += len(got)
			if len(got) > 1 {
				span += got[len(got)-1].Sub(got[0])
				for k := 1; k < len(got); k++ {
					gaps = append(gaps, ms(got[k].Sub(got[k-1])))
				}
			}
		}
		if len(gaps) == 0 {
			fmt.Println("scroll nothing changed")
			return
		}
		slices.Sort(gaps)
		for _, g := range gaps {
			if g > 25 {
				over++
			}
		}
		fmt.Printf("scroll frames=%d fps=%.1f gap_p50=%.1f p95=%.1f over25ms=%d\n", total,
			float64(len(gaps))/span.Seconds(), gaps[len(gaps)/2], gaps[len(gaps)*95/100], over)
	case "gtap", "gswipe", "gwake", "gscroll":
		glass(a)
		if a[0] == "gswipe" || a[0] == "gwake" {
			return
		}
	case "temp":
		fmt.Println(temps())
		return
	}
	fmt.Println("temp", temps())
}
