// The same measurements on the phone's own screen: touches written into the touchscreen's
// event node, so that they take the path a finger takes through idroid-display, and frames'
// times on the glass from SurfaceFlinger's statistics of iOS's layers.
//
//	idroid-bench gtap X Y                 tap; first frame on the glass and settled, ms
//	idroid-bench gwake                    wake and unlock iOS, to the Home Screen
//	idroid-bench gswipe X1 Y1 X2 Y2       one swipe (go home, unlock); nothing measured
//	idroid-bench gscroll X1 Y1 X2 Y2 N    N swipes there and back; frames on the glass
package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"syscall"
	"time"
	"unsafe"
)

const (
	evSyn, evKey, evAbs      = 0, 1, 3
	btnTouch                 = 0x14a
	keyPower                 = 116
	absSlot, absX, absY, tid = 0x2f, 0x35, 0x36, 0x39
	propDirect               = 1
)

type screen struct {
	f          *os.File
	maxX, maxY int32
	id         int32
}

func ioctl(fd uintptr, nr, size int, p unsafe.Pointer) bool {
	req := uintptr(2<<30 | size<<16 | 'E'<<8 | nr) // _IOC_READ
	_, _, e := syscall.Syscall(syscall.SYS_IOCTL, fd, req, uintptr(p))
	return e == 0
}

func openScreen() *screen {
	nodes, _ := filepath.Glob("/dev/input/event*")
	for _, n := range nodes {
		f, err := os.OpenFile(n, os.O_RDWR, 0)
		if err != nil {
			continue
		}
		var props [8]byte
		var x, y [6]int32 // input_absinfo
		if ioctl(f.Fd(), 0x09, len(props), unsafe.Pointer(&props)) && props[0]&(1<<propDirect) != 0 &&
			ioctl(f.Fd(), 0x40+absX, 24, unsafe.Pointer(&x)) && ioctl(f.Fd(), 0x40+absY, 24, unsafe.Pointer(&y)) && x[2] > 0 {
			return &screen{f: f, maxX: x[2], maxY: y[2], id: int32(time.Now().Unix() & 0x7fff)}
		}
		f.Close()
	}
	panic("no touchscreen")
}

func (s *screen) write(events ...[3]int) {
	var b bytes.Buffer
	for _, e := range append(events, [3]int{evSyn, 0, 0}) {
		binary.Write(&b, binary.LittleEndian, struct {
			Sec, Usec  int64
			Type, Code uint16
			Value      int32
		}{Type: uint16(e[0]), Code: uint16(e[1]), Value: int32(e[2])})
	}
	s.f.Write(b.Bytes())
}

func (s *screen) at(x, y float64) [][3]int {
	return [][3]int{{evAbs, absX, int(x * float64(s.maxX))}, {evAbs, absY, int(y * float64(s.maxY))}}
}

func (s *screen) down(x, y float64) {
	s.id++
	s.write(append([][3]int{{evAbs, absSlot, 0}, {evAbs, tid, int(s.id)}, {evKey, btnTouch, 1}}, s.at(x, y)...)...)
}

func (s *screen) up() { s.write([3]int{evAbs, tid, -1}, [3]int{evKey, btnTouch, 0}) }

// A finger's reports come at the panel's rate; 120 a second here.
func (s *screen) swipe(x1, y1, x2, y2 float64, d time.Duration) {
	const step = time.Second / 120
	steps := int(d / step)
	s.down(x1, y1)
	start := time.Now()
	for k := 1; k <= steps; k++ {
		time.Sleep(time.Until(start.Add(time.Duration(k) * step)))
		f := float64(k) / float64(steps)
		s.write(s.at(x1+(x2-x1)*f, y1+(y2-y1)*f)...)
	}
	s.up()
}

func monotonic() int64 {
	var t syscall.Timespec
	syscall.Syscall(syscall.SYS_CLOCK_GETTIME, 1, uintptr(unsafe.Pointer(&t)), 0)
	return t.Nano()
}

var layerName = regexp.MustCompile(`RequestedLayerState\{(.*?)(?: parentId=| z=)`)

// The layers iOS's frames are on: the GPU's (the display link) and the panel link's copies.
// Only one of the two gets buffers, so both are read.
func layers() (names []string) {
	out, _ := exec.Command("dumpsys", "SurfaceFlinger", "--list").Output()
	for _, m := range layerName.FindAllStringSubmatch(string(out), -1) {
		if strings.Contains(m[1], "iDroid GPU#") || strings.Contains(m[1], "iDroid panel link#") {
			names = append(names, m[1])
		}
	}
	if len(names) == 0 {
		panic("no iOS layer: is iOS on the screen?")
	}
	return
}

// presents collects, until the returned function is called, when frames reached the glass.
func presents(names []string) func() []int64 {
	seen := map[int64]bool{}
	stop, done := make(chan bool), make(chan bool)
	collect := func() {
		var out []byte
		for _, layer := range names {
			o, _ := exec.Command("dumpsys", "SurfaceFlinger", "--latency", layer).Output()
			out = append(out, o...)
		}
		for _, line := range strings.Split(string(out), "\n") {
			f := strings.Fields(line)
			if len(f) == 3 {
				if t, _ := strconv.ParseInt(f[1], 10, 64); t > 0 && t < 1<<62 {
					seen[t] = true
				}
			}
		}
	}
	go func() {
		for {
			select {
			case <-stop:
				collect()
				done <- true
				return
			case <-time.After(300 * time.Millisecond):
				collect()
			}
		}
	}()
	return func() []int64 {
		stop <- true
		<-done
		var all []int64
		for t := range seen {
			all = append(all, t)
		}
		slices.Sort(all)
		return all
	}
}

func after(all []int64, t int64) []int64 {
	i, _ := slices.BinarySearch(all, t)
	return all[i:]
}

func glass(a []string) {
	s := openScreen()
	switch a[0] {
	case "gwake":
		// Unlocks iOS, which locks itself when idle: the power key if the panel is off, then
		// up from the bottom edge, twice to end on the Home Screen.
		if out, _ := exec.Command("dumpsys", "SurfaceFlinger").Output(); !bytes.Contains(out, []byte("powerMode=On")) {
			s.write([3]int{evKey, keyPower, 1})
			time.Sleep(100 * time.Millisecond)
			s.write([3]int{evKey, keyPower, 0})
			time.Sleep(2 * time.Second)
		}
		for range 2 {
			s.swipe(0.5, 0.997, 0.5, 0.35, 250*time.Millisecond)
			time.Sleep(1500 * time.Millisecond)
		}
		return
	case "gswipe":
		s.swipe(num(a[1]), num(a[2]), num(a[3]), num(a[4]), 250*time.Millisecond)
		time.Sleep(1500 * time.Millisecond)
		return
	case "gtap":
		end := presents(layers())
		start := monotonic()
		s.down(num(a[1]), num(a[2]))
		time.Sleep(60 * time.Millisecond)
		s.up()
		time.Sleep(3500 * time.Millisecond)
		got := after(end(), start)
		if len(got) == 0 {
			fmt.Println("gtap nothing changed")
			return
		}
		fmt.Printf("gtap first_ms=%.0f settled_ms=%.0f frames=%d\n", float64(got[0]-start)/1e6,
			float64(got[len(got)-1]-start)/1e6, len(got))
	case "gscroll":
		x1, y1, x2, y2 := num(a[1]), num(a[2]), num(a[3]), num(a[4])
		end := presents(layers())
		var starts []int64
		for i := range int(num(a[5])) {
			t := time.Now()
			starts = append(starts, monotonic())
			if i%2 == 0 {
				s.swipe(x1, y1, x2, y2, 300*time.Millisecond)
			} else {
				s.swipe(x2, y2, x1, y1, 300*time.Millisecond)
			}
			time.Sleep(time.Until(t.Add(1300 * time.Millisecond)))
		}
		all := end()
		var gaps, first []float64
		var frames int
		var span int64
		for _, st := range starts {
			got := after(all, st)
			n, _ := slices.BinarySearch(got, st+1300e6)
			got = got[:n]
			frames += len(got)
			if len(got) < 2 {
				continue
			}
			first = append(first, float64(got[0]-st)/1e6)
			// The finger's own 300 ms and the fling's start: where smoothness is felt.
			m, _ := slices.BinarySearch(got, st+800e6)
			if m < 2 {
				continue
			}
			span += got[m-1] - got[0]
			for k := 1; k < m; k++ {
				gaps = append(gaps, float64(got[k]-got[k-1])/1e6)
			}
		}
		if len(gaps) == 0 {
			fmt.Println("gscroll nothing changed")
			return
		}
		slices.Sort(gaps)
		slices.Sort(first)
		over := func(ms float64) (n int) {
			for _, g := range gaps {
				if g > ms {
					n++
				}
			}
			return
		}
		fmt.Printf("gscroll frames=%d fps=%.1f gap_p50=%.1f p95=%.1f over12ms=%d over20ms=%d of=%d touch_to_glass_p50=%.0f\n",
			frames, float64(len(gaps))/(float64(span)/1e9), gaps[len(gaps)/2], gaps[len(gaps)*95/100],
			over(12), over(20), len(gaps), first[len(first)/2])
	}
}
