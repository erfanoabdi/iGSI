// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from iDroid (https://github.com/tiann/idroid); changed 2026-12.
// iDroid's display link server (kernel/display_link.h) for a native host: the app's
// app/jni/display.c (github.com/tiann/idroid) without Java, its view, the hardware cursor,
// frame pacing and ADPF. The release fences and the glass times are its code as it was.
// Added: a swap's planes as layers of their own (display_link.h's 'IDLY', which an ikernel and
// gpuhost with patches/idroid/display-layers.patch send).
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <android/data_space.h>
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/surface_control.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <pthread.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "idroid/kernel/display_link.h"
#include "link.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "igsi-display", __VA_ARGS__)

// kBuffers: no fewer than the host takes as kept (kKept, patches/idroid/display-cache.patch), and
// few: each stays mapped for the screen's SMMU, where some kernels have room for about 30
// full-screen ones before the boot splash's mapping, left behind, fails every commit.
enum { kBuffers = 16, kGuestUid = 2900 };
struct Buffer {
  uint64_t id;
  AHardwareBuffer* buffer;
  uint32_t width, height;
  uint64_t used;  // g_uses at its last frame
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
// Changing the connection takes g_lock and then g_client_lock. The per-buffer callback only
// takes g_client_lock, since the compositor can also call it during a transaction.
static pthread_mutex_t g_client_lock = PTHREAD_MUTEX_INITIALIZER;
// Guarded by g_lock.
static ASurfaceControl* g_layer;
static int g_screen_width, g_screen_height;
static int g_powered = 1;                     // the panel is on
static int g_on_screen;                       // a frame of this client's is the layer's buffer
static int g_hidden;                          // the host hid the layer until its next frame
static uint32_t g_frame_width, g_frame_height;  // of the frame on the screen
static int g_placed_width, g_placed_height, g_visible = -1;  // what the layer was last told
static struct Buffer g_buffers[kBuffers];
static uint64_t g_uses;
static int64_t g_period_ns;                   // the screen's refresh period
static void (*g_on_frame)(uint32_t width, uint32_t height);
static void (*g_on_activity)(void);
static int g_client = -1;                     // the host's connection
static uint32_t g_generation;                 // of g_client
// Layers, guarded by g_lock. g_layer is the bottom one; those above it lie over it, and black
// under them all. They are made when a host first sends a layer.
static ASurfaceControl* g_parent;
static ASurfaceControl* g_black;
static ASurfaceControl* g_above[kDisplayMaxLayers - 1];
static int g_layered;                  // layers are on the screen
static ASurfaceTransaction* g_batch;   // the swap's layers until its last one

static int64_t mono_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

// Returns an errno value on failure. Sending a fence must not block SurfaceFlinger's callback.
static int send_released(int fd, uint32_t seq, int fence) {
  struct DisplayPacket p = {kDisplayReleased, seq, fence >= 0 ? kDisplayReleaseFence : 0, 0, 0};
  struct iovec iov = {&p, sizeof p};
  struct msghdr msg = {.msg_iov = &iov, .msg_iovlen = 1};
  _Alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {0};
  if (fence >= 0) {
    msg.msg_control = control;
    msg.msg_controllen = sizeof control;
    struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(c), &fence, sizeof fence);
  }
  ssize_t sent;
  do sent = sendmsg(fd, &msg, MSG_NOSIGNAL | MSG_DONTWAIT);
  while (sent < 0 && errno == EINTR);
  if (sent < 0) return errno;
  return sent == (ssize_t)sizeof p ? 0 : EIO;
}

static void send_showing(void) {  // g_lock held
  if (g_client < 0) return;
  const uint32_t flags = (g_powered ? 0u : kDisplayShowingHidden) | kDisplayTellsGlassTimes |
                         kDisplayPacesFrames | kDisplayTakesLayers;
  struct DisplayPacket p = {kDisplayShowing, g_powered != 0, 1, kDisplayVersion, flags};
  ssize_t sent;
  do sent = send(g_client, &p, sizeof p, MSG_NOSIGNAL | MSG_DONTWAIT);
  while (sent < 0 && errno == EINTR);
  if (sent != (ssize_t)sizeof p) shutdown(g_client, SHUT_RDWR);
}

struct FrameRelease {
  uint32_t generation, seq;
  int forward_fence;
  int fence;
};

// The generation check also covers a worker completing after the socket has been replaced.
static int acknowledge(const struct FrameRelease* frame, int fence) {
  int error = 0;
  pthread_mutex_lock(&g_client_lock);
  if (frame->generation == g_generation && g_client >= 0) {
    error = send_released(g_client, frame->seq, fence);
    if (error && error != EAGAIN && !(fence >= 0 && error == ETOOMANYREFS))
      shutdown(g_client, SHUT_RDWR);
  }
  pthread_mutex_unlock(&g_client_lock);
  return error;
}

// A successful or terminal ACK has nothing left for a worker to do.
static int release_now(const struct FrameRelease* frame) {
  const int fence = frame->fence;
  if (fence >= 0 && !frame->forward_fence) return 0;
  const int error = acknowledge(frame, fence);
  return error != EAGAIN && !(fence >= 0 && error == ETOOMANYREFS);
}

// The host can only have the image reader's in-flight frames waiting for release.
// Callbacks enqueue without waiting for a fence. A single worker polls the whole
// set, so an earlier unsignalled fence cannot delay a later ready buffer.
enum { kDeferredReleases = 32 };
static struct {
  int used;
  struct FrameRelease frame;
} g_deferred[kDeferredReleases];  // guarded by g_client_lock
static int g_release_wake = -1;   // published when the worker starts; lives with the link

static void clear_deferred(int slot) {  // g_client_lock held
  if (g_deferred[slot].frame.fence >= 0) close(g_deferred[slot].frame.fence);
  g_deferred[slot].used = 0;
}

static void* release_worker(void* unused) {
  (void)unused;
  const short failed = POLLERR | POLLHUP | POLLNVAL;
  int peer = -1;
  uint32_t generation = 0;
  for (;;) {
    struct pollfd fds[2 + kDeferredReleases] = {{g_release_wake, POLLIN, 0}, {-1, POLLRDHUP, 0}};
    int slots[kDeferredReleases];
    int count = 0;
    pthread_mutex_lock(&g_client_lock);
    if (peer >= 0 && (g_client < 0 || generation != g_generation)) {
      close(peer);
      peer = -1;
    }
    for (int i = 0; i < kDeferredReleases; ++i) {
      if (!g_deferred[i].used) continue;
      struct FrameRelease* frame = &g_deferred[i].frame;
      if (g_client < 0 || frame->generation != g_generation) {
        clear_deferred(i);
        continue;
      }
      slots[count] = i;
      fds[2 + count++] = (struct pollfd){frame->fence, POLLIN, 0};
      if (frame->fence < 0) fds[1].events |= POLLOUT;
    }
    if (count && peer < 0) {
      generation = g_generation;
      peer = fcntl(g_client, F_DUPFD_CLOEXEC, 0);
      if (peer < 0) {
        shutdown(g_client, SHUT_RDWR);
        for (int i = 0; i < count; ++i) clear_deferred(slots[i]);
        count = 0;
      }
    }
    fds[1].fd = peer;
    pthread_mutex_unlock(&g_client_lock);

    int ready;
    do ready = poll(fds, (nfds_t)(2 + count), -1);
    while (ready < 0 && errno == EINTR);
    if (fds[0].revents & POLLIN) {
      eventfd_t value;
      eventfd_read(g_release_wake, &value);
    }
    pthread_mutex_lock(&g_client_lock);
    if (peer >= 0 && (ready < 0 || (fds[1].revents & (failed | POLLRDHUP)))) {
      if (generation == g_generation && g_client >= 0) shutdown(g_client, SHUT_RDWR);
      for (int i = 0; i < count; ++i) clear_deferred(slots[i]);
      close(peer);
      peer = -1;
    } else if (generation == g_generation && g_client >= 0) {
      for (int i = 0; i < count; ++i) {
        const int slot = slots[i];
        struct FrameRelease* frame = &g_deferred[slot].frame;
        const short events = fds[2 + i].revents;
        if (events & failed) {
          shutdown(g_client, SHUT_RDWR);
          clear_deferred(slot);
        } else if ((events & POLLIN) || (frame->fence < 0 && (fds[1].revents & POLLOUT))) {
          if (frame->fence >= 0) {
            close(frame->fence);
            frame->fence = -1;
          }
          int error = send_released(g_client, frame->seq, -1);
          if (error == EAGAIN) continue;
          if (error) shutdown(g_client, SHUT_RDWR);
          clear_deferred(slot);
        }
      }
    }
    pthread_mutex_unlock(&g_client_lock);
  }
}

// Takes ownership of the fence even when the socket has already gone away.
static void defer_release(const struct FrameRelease* frame) {
  pthread_mutex_lock(&g_client_lock);
  if (frame->generation == g_generation && g_client >= 0) {
    if (g_release_wake < 0) {
      g_release_wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
      if (g_release_wake >= 0) {
        pthread_t worker;
        if (pthread_create(&worker, NULL, release_worker, NULL) == 0) {
          pthread_detach(worker);
        } else {
          close(g_release_wake);
          g_release_wake = -1;
        }
      }
    }
    for (int i = 0; g_release_wake >= 0 && i < kDeferredReleases; ++i) {
      if (g_deferred[i].used) continue;
      g_deferred[i].frame = *frame;
      g_deferred[i].used = 1;
      int result;
      do result = eventfd_write(g_release_wake, 1);
      while (result < 0 && errno == EINTR);
      if (result < 0 && errno != EAGAIN) shutdown(g_client, SHUT_RDWR);
      pthread_mutex_unlock(&g_client_lock);
      return;
    }
    shutdown(g_client, SHUT_RDWR);
  }
  pthread_mutex_unlock(&g_client_lock);
  if (frame->fence >= 0) close(frame->fence);
}

static void on_buffer_release(void* context, int fence) {
  struct FrameRelease* frame = context;
  if (!frame) {
    if (fence >= 0) close(fence);
    return;
  }
  frame->fence = fence;
  if (release_now(frame)) {
    if (fence >= 0) close(fence);
  } else {
    defer_release(frame);
  }
  free(frame);
}

// A skipped frame or a legacy transaction already has its fence.
static void release_frame(uint32_t generation, uint32_t seq, int fence, int forward) {
  const struct FrameRelease request = {.generation = generation, .seq = seq,
                                       .forward_fence = forward, .fence = fence};
  if (release_now(&request)) {
    if (fence >= 0) close(fence);
    return;
  }
  defer_release(&request);
}

// When a frame is on the glass, for a host that asks (kDisplayGlassTime): the guest's display
// tells iOS of each swap by it (display.c).
struct Glass {
  int64_t submitted;  // 0: no readiness measurement asked
  int acquire;        // owned if submitted and >= 0
  uint32_t generation, seq;
  int64_t latch_ns;
  int fence;  // the present fence, owned; -1 where the screen gives none
};
enum { kGlassWaiting = 16 };
static pthread_mutex_t g_glass_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_glass_changed = PTHREAD_COND_INITIALIZER;
static struct Glass g_glass[kGlassWaiting];  // a ring: g_glass_count from g_glass_first
static int g_glass_first, g_glass_count;

// When the fence signalled, CLOCK_MONOTONIC nanoseconds: 0 where it has not or does not say.
static int64_t fence_time(int fd) {
  struct sync_fence_info fences[8];
  struct sync_file_info info;
  memset(&info, 0, sizeof info);
  if (ioctl(fd, SYNC_IOC_FILE_INFO, &info) != 0 || info.status != 1) return 0;  // how many, first
  if (!info.num_fences || info.num_fences > sizeof fences / sizeof fences[0]) return 0;
  memset(fences, 0, sizeof fences);
  info.sync_fence_info = (uint64_t)(uintptr_t)fences;
  if (ioctl(fd, SYNC_IOC_FILE_INFO, &info) != 0) return 0;
  int64_t t = 0;
  for (uint32_t i = 0; i < info.num_fences; ++i)
    if ((int64_t)fences[i].timestamp_ns > t) t = (int64_t)fences[i].timestamp_ns;
  return t;
}

static void* glass_main(void* arg) {
  (void)arg;
  pthread_setname_np(pthread_self(), "display-glass");
  for (;;) {
    pthread_mutex_lock(&g_glass_lock);
    while (!g_glass_count) pthread_cond_wait(&g_glass_changed, &g_glass_lock);
    struct Glass frame = g_glass[g_glass_first];
    g_glass_first = (g_glass_first + 1) % kGlassWaiting;
    --g_glass_count;
    pthread_mutex_unlock(&g_glass_lock);
    int64_t glass_ns = 0;
    if (frame.fence >= 0) {
      struct pollfd p = {frame.fence, POLLIN, 0};
      int ready;
      do ready = poll(&p, 1, 100);
      while (ready < 0 && errno == EINTR);
      if (ready > 0 && (p.revents & POLLIN)) glass_ns = fence_time(frame.fence);
      close(frame.fence);
    }
    int64_t lead_ns = glass_ns > frame.latch_ns ? glass_ns - frame.latch_ns : 0;
    if (lead_ns > 100000000LL) lead_ns = 0;
    int64_t ready = frame.submitted;
    if (frame.submitted && frame.acquire >= 0) {
      const int64_t signal = fence_time(frame.acquire);
      close(frame.acquire);
      if (!signal) ready = 0;
      else if (signal > ready) ready = signal;
    }
    struct DisplayPacket packet = {kDisplayOnGlass, frame.seq, (uint32_t)glass_ns,
                                   (uint32_t)(glass_ns >> 32), (uint32_t)lead_ns};
    pthread_mutex_lock(&g_client_lock);
    if (frame.generation == g_generation && g_client >= 0) {
      ssize_t sent;
      // Optional, paired by sequence: no deadline data (no timeline), and the readiness.
      if (ready && glass_ns > ready && glass_ns - ready <= UINT32_MAX) {
        struct DisplayPacket budget = {kDisplaySlack, frame.seq, 0, 0, (uint32_t)(glass_ns - ready)};
        send(g_client, &budget, sizeof budget, MSG_NOSIGNAL | MSG_DONTWAIT);
      }
      do sent = send(g_client, &packet, sizeof packet, MSG_NOSIGNAL | MSG_DONTWAIT);
      while (sent < 0 && errno == EINTR);
      if (sent != (ssize_t)sizeof packet && !(sent < 0 && errno == EAGAIN)) shutdown(g_client, SHUT_RDWR);
    }
    pthread_mutex_unlock(&g_client_lock);
  }
  return NULL;
}

// Takes the fence. A frame more than the thread can hold loses its time (the oldest waiting).
static void glass_wait(uint32_t generation, uint32_t seq, int64_t latch_ns, int fence, int64_t submitted,
                       int acquire) {
  pthread_mutex_lock(&g_glass_lock);
  if (g_glass_count == kGlassWaiting) {
    if (g_glass[g_glass_first].fence >= 0) close(g_glass[g_glass_first].fence);
    if (g_glass[g_glass_first].submitted && g_glass[g_glass_first].acquire >= 0)
      close(g_glass[g_glass_first].acquire);
    g_glass_first = (g_glass_first + 1) % kGlassWaiting;
    --g_glass_count;
  }
  g_glass[(g_glass_first + g_glass_count++) % kGlassWaiting] = (struct Glass){submitted, acquire, generation, seq, latch_ns, fence};
  pthread_cond_signal(&g_glass_changed);
  pthread_mutex_unlock(&g_glass_lock);
}

struct Shown {
  uint32_t generation, seq;
  int64_t submitted;
  int acquire;
};

static void on_complete(void* context, ASurfaceTransactionStats* stats) {
  struct Shown* shown = context;
  // A frame SurfaceFlinger never took has no latch time, and was never on the glass.
  const int64_t latch_ns = ASurfaceTransactionStats_getLatchTime(stats);
  const int fence = ASurfaceTransactionStats_getPresentFenceFd(stats);
  if (latch_ns > 0) {
    glass_wait(shown->generation, shown->seq, latch_ns, fence, shown->submitted, shown->acquire);
  } else {
    if (fence >= 0) close(fence);
    if (shown->submitted && shown->acquire >= 0) close(shown->acquire);
  }
  free(shown);
}

int igsi_rotated(uint32_t width, uint32_t height, int screen_width, int screen_height) {
  return width > height && screen_height > screen_width;
}

void igsi_fit(uint32_t width, uint32_t height, int screen_width, int screen_height, ARect* out) {
  // A phone's picture, at least twice as tall as wide: the whole screen, with no bars.
  // igsi-boot gives iOS the screen's own shape, so nothing is stretched, save on screens
  // outside the shapes iOS can draw (19.5:9 to 22.5:9).
  *out = (ARect){0, 0, screen_width, screen_height};
  if (!width || !height || height >= 2 * width) return;
  // The other systems' (an iPad's, a watch's, a Mac's) keep their shape, with bars.
  const int turned = igsi_rotated(width, height, screen_width, screen_height);
  const int64_t w = turned ? height : width, h = turned ? width : height;
  int fit_width = screen_width, fit_height = (int)(screen_width * h / w);
  if (fit_height > screen_height) {
    fit_height = screen_height;
    fit_width = (int)(screen_height * w / h);
  }
  out->left = (screen_width - fit_width) / 2;
  out->top = (screen_height - fit_height) / 2;
  out->right = out->left + fit_width;
  out->bottom = out->top + fit_height;
}

// Puts a frame's buffer (and its fence, taken) on `layer`, with its release and, where asked,
// its time on the glass (g_lock held).
static void set_buffer(ASurfaceTransaction* t, ASurfaceControl* layer, AHardwareBuffer* buffer, int fence,
                       uint32_t seq, uint32_t flags) {
  struct Shown* shown = NULL;
  if (flags & kDisplayGlassTime) {
    shown = malloc(sizeof *shown);
    *shown = (struct Shown){g_generation, seq, 0, -1};
    if (flags & kDisplayMeasure) {
      // Our own descriptor: setBuffer takes the original.
      shown->acquire = fence >= 0 ? fcntl(fence, F_DUPFD_CLOEXEC, 0) : -1;
      if (fence < 0 || shown->acquire >= 0) shown->submitted = mono_ns();
    }
  }
  struct FrameRelease* frame = malloc(sizeof *frame);
  *frame = (struct FrameRelease){.generation = g_generation, .seq = seq,
                                 .forward_fence = (flags & kDisplayReleaseFences) != 0};
  ASurfaceTransaction_setBufferWithRelease(t, layer, buffer, fence, frame, on_buffer_release);
  if (shown) ASurfaceTransaction_setOnComplete(t, shown, on_complete);
}

// What goes ahead of a layer's frame ('IDLY' and 'IDLP').
struct Plane {
  uint32_t index, count, commit;
  uint32_t src_at, src_size;  // display_pair, in 65535ths of the buffer
  uint32_t dst_at, dst_size;  // display_pair, in the panel's pixels
  uint32_t width, height;      // the panel's size; 0: the buffer's
};

static void set_shown(ASurfaceTransaction* t, ASurfaceControl* layer, int shown) {
  ASurfaceTransaction_setVisibility(t, layer, shown ? ASURFACE_TRANSACTION_VISIBILITY_SHOW
                                                    : ASURFACE_TRANSACTION_VISIBILITY_HIDE);
}

// Hides what only layers use (g_lock held): the whole picture or nothing is to show.
static void end_layers(ASurfaceTransaction* t) {
  if (g_batch) {  // a swap that never ended: its buffers are applied, for their releases, then hidden
    ASurfaceTransaction_apply(g_batch);
    ASurfaceTransaction_delete(g_batch);
    g_batch = NULL;
    g_layered = 1;
  }
  if (!g_layered) return;
  set_shown(t, g_black, 0);
  for (int i = 0; i < kDisplayMaxLayers - 1; ++i) set_shown(t, g_above[i], 0);
  g_layered = 0;
  g_placed_width = g_placed_height = 0;  // the whole picture takes its place again
}

static int make_layers(void) {  // g_lock held
  if (g_black) return 1;
  for (int i = 0; i < kDisplayMaxLayers - 1; ++i)
    if (!g_above[i] && !(g_above[i] = ASurfaceControl_create(g_parent, "iDroid GPU layer"))) return 0;
  g_black = ASurfaceControl_create(g_parent, "iDroid GPU black");
  if (!g_black) return 0;
  ASurfaceTransaction* t = ASurfaceTransaction_create();
  ASurfaceTransaction_setColor(t, g_black, 0, 0, 0, 1, ADATASPACE_SRGB);
  ASurfaceTransaction_setZOrder(t, g_black, 0);
  set_shown(t, g_black, 0);
  ASurfaceTransaction_apply(t);
  ASurfaceTransaction_delete(t);
  return 1;
}

// One layer of a swap into the swap's transaction (g_lock held), which its last one applies.
static void apply_plane(const struct Plane* p, AHardwareBuffer* buffer, uint32_t width, uint32_t height,
                        int fence, uint32_t seq, uint32_t flags, int64_t not_before_ns) {
  if (!g_batch) g_batch = ASurfaceTransaction_create();
  ASurfaceTransaction* t = g_batch;
  ASurfaceControl* layer = p->index ? g_above[p->index - 1] : g_layer;
  if (not_before_ns) ASurfaceTransaction_setDesiredPresentTime(t, not_before_ns);
  set_buffer(t, layer, buffer, fence, seq, flags);

  const int32_t sx = display_of(p->src_at & 0xffff, (int32_t)width);
  const int32_t sy = display_of(p->src_at >> 16, (int32_t)height);
  int32_t sw = display_of(p->src_size & 0xffff, (int32_t)width);
  int32_t sh = display_of(p->src_size >> 16, (int32_t)height);
  if (sw < 1) sw = 1;
  if (sh < 1) sh = 1;
  const ARect source = {sx, sy, sx + sw, sy + sh};
  // The panel's place on the screen, and the plane's in it.
  ARect panel, dest;
  // A surface's own buffer is of its own size: places are still the panel's.
  if (p->width && p->height) width = p->width, height = p->height;
  igsi_fit(width, height, g_screen_width, g_screen_height, &panel);
  const uint32_t x = p->dst_at & 0xffff, y = p->dst_at >> 16;
  const uint32_t w = p->dst_size & 0xffff, h = p->dst_size >> 16;
  dest.left = panel.left + (int32_t)((int64_t)x * (panel.right - panel.left) / width);
  dest.top = panel.top + (int32_t)((int64_t)y * (panel.bottom - panel.top) / height);
  dest.right = panel.left + (int32_t)((int64_t)(x + w) * (panel.right - panel.left) / width);
  dest.bottom = panel.top + (int32_t)((int64_t)(y + h) * (panel.bottom - panel.top) / height);
  ASurfaceTransaction_setGeometry(t, layer, &source, &dest, 0);
  // iOS's planes are premultiplied; the bottom one has black under it.
  ASurfaceTransaction_setBufferTransparency(t, layer, p->index ? ASURFACE_TRANSACTION_TRANSPARENCY_TRANSLUCENT
                                                              : ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE);
  ASurfaceTransaction_setBufferDataSpace(t, layer, ADATASPACE_SRGB);
  ASurfaceTransaction_setZOrder(t, layer, (int32_t)p->index + 1);
  set_shown(t, layer, 1);
  if (!p->commit) return;

  set_shown(t, g_black, 1);
  for (uint32_t i = p->count; i < kDisplayMaxLayers; ++i) set_shown(t, i ? g_above[i - 1] : g_layer, 0);
  ASurfaceTransaction_apply(t);
  ASurfaceTransaction_delete(t);
  g_batch = NULL;
  g_layered = 1;
  g_on_screen = 1;
  g_hidden = 0;
  g_visible = 1;
  g_frame_width = width, g_frame_height = height;
}

// Places the layer and shows or hides it (g_lock held), with a new frame where `buffer` is one.
// Its place goes with the transaction only when it changed: a transaction that is nothing but
// a buffer is one SurfaceFlinger may latch before the GPU is done (display.c).
static void apply(AHardwareBuffer* buffer, uint32_t width, uint32_t height, int fence, uint32_t seq,
                  uint32_t flags, int64_t not_before_ns) {
  ASurfaceTransaction* t = ASurfaceTransaction_create();
  end_layers(t);
  if (buffer) {
    if (not_before_ns) ASurfaceTransaction_setDesiredPresentTime(t, not_before_ns);
    set_buffer(t, g_layer, buffer, fence, seq, flags);
    g_on_screen = 1;
    g_hidden = 0;
    g_frame_width = width, g_frame_height = height;
  }
  const int visible = g_on_screen && !g_hidden;
  if (g_on_screen && (g_frame_width != (uint32_t)g_placed_width || g_frame_height != (uint32_t)g_placed_height)) {
    ARect source = {0, 0, (int32_t)g_frame_width, (int32_t)g_frame_height}, dest;
    igsi_fit(g_frame_width, g_frame_height, g_screen_width, g_screen_height, &dest);
    ASurfaceTransaction_setGeometry(
        t, g_layer, &source, &dest,
        igsi_rotated(g_frame_width, g_frame_height, g_screen_width, g_screen_height)
            ? ANATIVEWINDOW_TRANSFORM_ROTATE_90
            : 0);
    ASurfaceTransaction_setBufferTransparency(t, g_layer, ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE);
    ASurfaceTransaction_setBufferDataSpace(t, g_layer, ADATASPACE_SRGB);
    ASurfaceTransaction_setZOrder(t, g_layer, 1);
    g_placed_width = (int)g_frame_width, g_placed_height = (int)g_frame_height;
  }
  if (visible != g_visible) {
    ASurfaceTransaction_setVisibility(t, g_layer, visible ? ASURFACE_TRANSACTION_VISIBILITY_SHOW
                                                          : ASURFACE_TRANSACTION_VISIBILITY_HIDE);
    g_visible = visible;
  }
  ASurfaceTransaction_apply(t);
  ASurfaceTransaction_delete(t);
}

static void forget_buffers(void) {
  for (int i = 0; i < kBuffers; ++i) {
    if (g_buffers[i].buffer) AHardwareBuffer_release(g_buffers[i].buffer);
    g_buffers[i].buffer = NULL;
  }
}

static void serve(int fd) {
  pthread_mutex_lock(&g_lock);
  pthread_mutex_lock(&g_client_lock);
  g_client = fd;
  ++g_generation;
  pthread_mutex_unlock(&g_client_lock);
  g_on_screen = 0;
  g_hidden = 0;
  send_showing();
  if (g_period_ns) {
    struct DisplayPacket p = display_make_refresh_packet(g_period_ns);
    send(fd, &p, sizeof p, MSG_NOSIGNAL | MSG_DONTWAIT);
  }
  pthread_mutex_unlock(&g_lock);
  LOGI("display link: the host is here");
  // The time sent ahead of a frame ('IDTM'), and the sequence of the frame it is of.
  uint32_t timed_seq = 0;
  int64_t timed_ns = 0;
  // What was sent ahead of a layer's frame ('IDLY', 'IDLP'): 1 after the first, 2 after both.
  struct Plane plane = {0};
  int planed = 0;
  for (;;) {
    struct DisplayPacket p;
    _Alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int) * 4)];
    struct iovec iov = {&p, sizeof p};
    struct msghdr msg = {0};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof control;
    ssize_t n = recvmsg(fd, &msg, MSG_CMSG_CLOEXEC);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    int fence = -1;
    size_t descriptors = 0;
    for (struct cmsghdr* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
      if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
      int count = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
      descriptors += count;
      for (int i = 0; i < count; ++i) {
        int got;
        memcpy(&got, CMSG_DATA(c) + i * sizeof(int), sizeof got);
        if (fence < 0) fence = got; else close(got);
      }
    }
    if (n != (ssize_t)sizeof p || (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) {
      if (fence >= 0) close(fence);
      break;
    }
    uint64_t id = (uint64_t)p.b << 32 | p.a;
    if (p.magic == kDisplayBuffer) {
      if (fence >= 0) close(fence);
      AHardwareBuffer* buffer = NULL;
      if (AHardwareBuffer_recvHandleFromUnixSocket(fd, &buffer) != 0 || !buffer) break;
      pthread_mutex_lock(&g_lock);
      int slot = -1;
      for (int i = 0; i < kBuffers; ++i)
        if (g_buffers[i].buffer && g_buffers[i].id == id) slot = i;
      for (int i = 0; slot < 0 && i < kBuffers; ++i)
        if (!g_buffers[i].buffer) slot = i;
      if (slot < 0) {  // the least recently shown goes
        slot = 0;
        for (int i = 1; i < kBuffers; ++i)
          if (g_buffers[i].used < g_buffers[slot].used) slot = i;
      }
      if (g_buffers[slot].buffer && g_buffers[slot].id == id) {
        // The same buffer again (the host forgets what this end knows while the panel has no
        // surface): the handle held stays. Both carry the buffer's id, which SurfaceFlinger
        // caches the layer's buffers by; releasing the held one would uncache the id while the
        // new handle is sent as cached, and each frame in it would be lost ("invalid buffer id").
        AHardwareBuffer_release(buffer);
        g_buffers[slot].width = p.c, g_buffers[slot].height = p.d;
      } else {
        if (g_buffers[slot].buffer) AHardwareBuffer_release(g_buffers[slot].buffer);
        g_buffers[slot] = (struct Buffer){id, buffer, p.c, p.d, 0};
      }
      g_buffers[slot].used = ++g_uses;
      pthread_mutex_unlock(&g_lock);
    } else if (p.magic == kDisplayFrameTime) {
      if (fence >= 0) close(fence);
      timed_seq = p.a;
      timed_ns = (int64_t)((uint64_t)p.c << 32 | p.b);
    } else if (p.magic == kDisplayLayer) {
      if (fence >= 0) close(fence);
      plane = (struct Plane){p.a & 0xff, p.a >> 8 & 0xff, p.a >> 16 & 1, p.b, p.c, 0, 0, 0, 0};
      if (plane.count < 1 || plane.count > kDisplayMaxLayers || plane.index >= plane.count) break;
      planed = 1;
    } else if (p.magic == kDisplayLayerPlace) {
      if (fence >= 0) close(fence);
      if (planed != 1) break;
      plane.dst_at = p.a, plane.dst_size = p.b;
      plane.width = p.c, plane.height = p.d;
      planed = 2;
    } else if (p.magic == kDisplayFrame) {
      const int layered = planed == 2;
      planed = 0;
      if (descriptors != ((p.d & kDisplayAcquireFence) != 0)) {
        if (fence >= 0) close(fence);
        break;
      }
      if (g_on_activity) g_on_activity();  // the panel may have to leave DOZE_SUSPEND first
      if (id == 0) {  // the host hides the layer: the panel link's pictures under it show
        if (fence >= 0) close(fence);
        pthread_mutex_lock(&g_lock);
        g_hidden = 1;
        apply(NULL, 0, 0, -1, 0, 0, 0);
        pthread_mutex_unlock(&g_lock);
        continue;
      }
      const int64_t now = mono_ns();
      int64_t not_before_ns = timed_ns && timed_seq == p.c ? timed_ns : 0;
      if (not_before_ns < now - 1000000000LL || not_before_ns > now + 250000000LL) not_before_ns = 0;
      timed_ns = 0;
      pthread_mutex_lock(&g_lock);
      struct Buffer* b = NULL;
      for (int i = 0; i < kBuffers; ++i)
        if (g_buffers[i].buffer && g_buffers[i].id == id) b = &g_buffers[i];
      if (b && b->width && b->height) {
        const uint32_t width = b->width, height = b->height;
        b->used = ++g_uses;
        // Among layers the picture is the panel's size, whatever each layer's buffer is.
        const uint32_t picture_width = layered && plane.width ? plane.width : width;
        const uint32_t picture_height = layered && plane.height ? plane.height : height;
        const int resized = !g_on_screen || picture_width != g_frame_width || picture_height != g_frame_height;
        if (layered && make_layers())
          apply_plane(&plane, b->buffer, width, height, fence, p.c, p.d, not_before_ns);
        else
          apply(b->buffer, width, height, fence, p.c, p.d, not_before_ns);
        pthread_mutex_unlock(&g_lock);
        if (resized && g_on_frame) g_on_frame(picture_width, picture_height);
      } else {
        const uint32_t generation = g_generation;
        pthread_mutex_unlock(&g_lock);
        release_frame(generation, p.c, fence, (p.d & kDisplayReleaseFences) != 0);
      }
    } else {
      if (fence >= 0) close(fence);
      break;
    }
  }
  pthread_mutex_lock(&g_lock);
  pthread_mutex_lock(&g_client_lock);
  g_client = -1;
  ++g_generation;
  // Wake the release worker if it holds a duplicate of this socket.
  shutdown(fd, SHUT_RDWR);
  pthread_mutex_unlock(&g_client_lock);
  g_on_screen = 0;
  g_hidden = 0;
  forget_buffers();
  apply(NULL, 0, 0, -1, 0, 0, 0);  // the layer hides: what is under it shows
  pthread_mutex_unlock(&g_lock);
  close(fd);
  LOGI("display link: the host is gone");
}

static void* listen_main(void* arg) {
  const int ls = (int)(intptr_t)arg;
  pthread_setname_np(pthread_self(), "display-link");
  setpriority(PRIO_PROCESS, 0, -8);
  for (;;) {
    int fd = accept4(ls, NULL, NULL, SOCK_CLOEXEC);
    if (fd < 0) {
      if (errno == EINTR) continue;
      break;
    }
    // The name is abstract, anyone's to connect to: only the GPU host's user and root may draw.
    struct ucred peer;
    socklen_t len = sizeof peer;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) != 0 ||
        (peer.uid != kGuestUid && peer.uid != 0 && peer.uid != getuid())) {
      close(fd);
      continue;
    }
    serve(fd);
  }
  return NULL;
}

int igsi_link_start(ASurfaceControl* parent, int screen_width, int screen_height, int64_t period_ns,
                      void (*on_frame)(uint32_t width, uint32_t height)) {
  g_screen_width = screen_width, g_screen_height = screen_height;
  g_period_ns = period_ns;
  g_on_frame = on_frame;
  g_parent = parent;
  g_layer = ASurfaceControl_create(parent, "iDroid GPU");
  if (!g_layer) return -1;

  struct sockaddr_un sa = {0};
  sa.sun_family = AF_UNIX;
  const size_t n = strlen(IDROID_DISPLAY_LINK_NAME);
  memcpy(sa.sun_path + 1, IDROID_DISPLAY_LINK_NAME, n);
  const int ls = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
  if (ls < 0 || bind(ls, (struct sockaddr*)&sa, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n)) != 0 ||
      listen(ls, 1) != 0) {
    LOGI("display link: cannot listen: %s", strerror(errno));
    return -1;
  }
  pthread_t t;
  if (pthread_create(&t, NULL, glass_main, NULL) != 0) return -1;
  pthread_detach(t);
  if (pthread_create(&t, NULL, listen_main, (void*)(intptr_t)ls) != 0) return -1;
  pthread_detach(t);
  return 0;
}

void igsi_link_set_on_activity(void (*call)(void)) { g_on_activity = call; }

void igsi_link_set_powered(int on) {
  pthread_mutex_lock(&g_lock);
  g_powered = on;
  send_showing();
  pthread_mutex_unlock(&g_lock);
}
