// SPDX-License-Identifier: GPL-3.0-or-later
// touchbench drives iOS through the phone's real touchscreen device and records what reached
// the screen: the present times SurfaceFlinger keeps of the layer gpuhost's frames go to, and
// the GPU's and CPUs' clocks beside them. Real input events, unlike the panel link's, are seen by
// igsi-power as a finger is.
//
//	CGO_ENABLED=0 GOOS=linux GOARCH=arm64 go build -o igsi-touchbench .
//	igsi-touchbench [-dev /dev/input/eventN] [-layer NAME] STEP...
//	  tap:X,Y             coordinates are 0..1 across the panel
//	  swipe:X1,Y1,X2,Y2,MS
//	  sleep:MS
//	  mark:NAME           the gestures from here on are reported under NAME
//
// It prints lines: "mark NAME t", "touch t ms" (finger down and how long), "frame ready present"
// (ns, CLOCK_MONOTONIC) and "clk t gpu_khz gpu_busy cpu0 cpu4 cpu7". perf/touchbench/report.py
// sums them up. Hold /data/local/tmp/screen.lock while it runs.
package main

import (
	"bufio"
	"encoding/binary"
	"flag"
	"fmt"
	"os"
	"os/exec"
	"sort"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"
	"unsafe"
)

func now() int64 {
	var ts syscall.Timespec
	syscall.Syscall(syscall.SYS_CLOCK_GETTIME, 1, uintptr(unsafe.Pointer(&ts)), 0)
	return ts.Nano()
}

var (
	dev   = flag.String("dev", "/dev/input/event5", "touchscreen")
	layer = flag.String("layer", "iDroid GPU#", "prefix of the frames' layer")
	maxX  = flag.Int("maxx", 1220, "ABS_MT_POSITION_X maximum")
	maxY  = flag.Int("maxy", 2712, "ABS_MT_POSITION_Y maximum")

	input  *os.File
	mu     sync.Mutex
	frames = map[int64]int64{} // present -> ready
	clocks []string
	track  int32 = 100
)

func emit(typ, code uint16, value int32) {
	var b [24]byte
	binary.LittleEndian.PutUint16(b[16:], typ)
	binary.LittleEndian.PutUint16(b[18:], code)
	binary.LittleEndian.PutUint32(b[20:], uint32(value))
	if _, err := input.Write(b[:]); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func position(x, y float64) {
	emit(3, 0x35, int32(x*float64(*maxX)))
	emit(3, 0x36, int32(y*float64(*maxY)))
}

// gesture holds a finger for ms, moving from (x1,y1) to (x2,y2) at 120 reports a second.
func gesture(x1, y1, x2, y2 float64, ms int) {
	track++
	start := now()
	emit(3, 0x2f, 0) // ABS_MT_SLOT
	emit(3, 0x39, track)
	position(x1, y1)
	emit(3, 0x30, 8) // TOUCH_MAJOR
	emit(1, 0x14a, 1)
	emit(0, 0, 0)
	steps := max(1, ms*120/1000)
	for i := 1; i <= steps; i++ {
		at := start + int64(ms)*1000000*int64(i)/int64(steps)
		time.Sleep(time.Duration(at - now()))
		f := float64(i) / float64(steps)
		position(x1+(x2-x1)*f, y1+(y2-y1)*f)
		emit(0, 0, 0)
	}
	emit(3, 0x39, -1)
	emit(1, 0x14a, 0)
	emit(0, 0, 0)
	fmt.Printf("touch %d %d\n", start, ms)
}

func layerName() string {
	out, _ := exec.Command("dumpsys", "SurfaceFlinger", "--list").Output()
	for _, l := range strings.Split(string(out), "\n") {
		l = strings.TrimSuffix(strings.TrimPrefix(strings.TrimSpace(l), "RequestedLayerState{"), "}")
		if i := strings.Index(l, " parentId="); i >= 0 {
			l = l[:i]
		}
		if strings.HasPrefix(l, *layer) {
			return l
		}
	}
	return ""
}

func latency(name string) {
	out, _ := exec.Command("dumpsys", "SurfaceFlinger", "--latency", name).Output()
	mu.Lock()
	defer mu.Unlock()
	for _, l := range strings.Split(string(out), "\n") {
		f := strings.Fields(l)
		if len(f) != 3 {
			continue
		}
		present, _ := strconv.ParseInt(f[1], 10, 64)
		ready, _ := strconv.ParseInt(f[2], 10, 64)
		if present > 0 && present < 1<<62 {
			frames[present] = ready
		}
	}
}

func read(path string) string {
	b, _ := os.ReadFile(path)
	return strings.TrimSpace(string(b))
}

func sample() {
	gpu := read("/sys/kernel/ged/hal/current_freqency") // MediaTek's; empty elsewhere
	busy := read("/sys/kernel/ged/hal/gpu_utilization")
	g, u := "0", "0"
	if f := strings.Fields(gpu); len(f) == 2 {
		g = f[1]
	}
	if f := strings.Fields(busy); len(f) > 0 {
		u = f[0]
	}
	cpu := func(n int) string {
		return read(fmt.Sprintf("/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", n))
	}
	mu.Lock()
	clocks = append(clocks, fmt.Sprintf("clk %d %s %s %s %s %s", now(), g, u, cpu(0), cpu(4), cpu(7)))
	mu.Unlock()
}

func nums(s string) []float64 {
	var v []float64
	for _, p := range strings.Split(s, ",") {
		f, err := strconv.ParseFloat(p, 64)
		if err != nil {
			panic(err)
		}
		v = append(v, f)
	}
	return v
}

func main() {
	flag.Parse()
	var err error
	if input, err = os.OpenFile(*dev, os.O_WRONLY, 0); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	out := bufio.NewWriter(os.Stdout)
	defer out.Flush()
	name := layerName()
	if name == "" {
		fmt.Fprintln(os.Stderr, "no layer", *layer)
		os.Exit(1)
	}
	stop, done := make(chan bool), make(chan bool)
	go func() { // SurfaceFlinger keeps 128 frames: a second of them at 120 Hz.
		for {
			latency(name)
			select {
			case <-stop:
				latency(name)
				done <- true
				return
			case <-time.After(400 * time.Millisecond):
			}
		}
	}()
	go func() {
		for {
			sample()
			time.Sleep(200 * time.Millisecond)
		}
	}()
	begin := now()
	for _, step := range flag.Args() {
		kind, arg, _ := strings.Cut(step, ":")
		switch kind {
		case "tap":
			v := nums(arg)
			gesture(v[0], v[1], v[0], v[1], 60)
		case "swipe":
			v := nums(arg)
			gesture(v[0], v[1], v[2], v[3], int(v[4]))
		case "sleep":
			time.Sleep(time.Duration(nums(arg)[0]) * time.Millisecond)
		case "mark":
			fmt.Printf("mark %s %d\n", arg, now())
		default:
			fmt.Fprintln(os.Stderr, "unknown step", step)
			os.Exit(2)
		}
	}
	stop <- true
	<-done
	mu.Lock()
	defer mu.Unlock()
	var at []int64
	for p := range frames {
		if p >= begin {
			at = append(at, p)
		}
	}
	sort.Slice(at, func(i, j int) bool { return at[i] < at[j] })
	for _, p := range at {
		fmt.Printf("frame %d %d\n", frames[p], p)
	}
	for _, c := range clocks {
		fmt.Println(c)
	}
}
