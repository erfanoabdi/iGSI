// SPDX-License-Identifier: GPL-3.0-or-later
// Can this phone scan out iOS's surfaces with no copy? Allocates AHardwareBuffers as the
// display would get them and asks Vulkan to draw into one, as an image and as a plain buffer
// (what reims-vgpu's surface device cache is). Changes nothing on the phone.
//
//   clang++ --target=aarch64-linux-android29 -static-libstdc++ scanout-probe.cpp \
//       -lnativewindow -lvulkan -ldl
#define VK_USE_PLATFORM_ANDROID_KHR
#include <android/hardware_buffer.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>
#include <vulkan/vulkan.h>

struct Handle {  // native_handle_t
  int version, numFds, numInts;
  int data[];
};

static AHardwareBuffer* alloc(uint32_t w, uint32_t h, uint32_t format, uint64_t usage, const char* name) {
  AHardwareBuffer_Desc d = {w, h, 1, format, usage, 0, 0, 0};
  AHardwareBuffer* b = nullptr;
  const int r = AHardwareBuffer_allocate(&d, &b);
  if (r) {
    printf("%s %ux%u: not allocatable (%d)\n", name, w, h, r);
    return nullptr;
  }
  AHardwareBuffer_describe(b, &d);
  printf("%s %ux%u: allocated, stride %u px\n", name, w, h, d.stride);
  return b;
}

static const Handle* handle_of(AHardwareBuffer* b) {
  using Get = const Handle* (*)(const AHardwareBuffer*);
  static Get get = reinterpret_cast<Get>(dlsym(RTLD_DEFAULT, "AHardwareBuffer_getNativeHandle"));
  return get ? get(b) : nullptr;
}

struct Device {
  VkPhysicalDevice pd;
  VkDevice dev;
  VkQueue queue;
  VkCommandPool pool;
};

static VkCommandBuffer begin(Device& d) {
  VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  ca.commandPool = d.pool;
  ca.commandBufferCount = 1;
  VkCommandBuffer cb;
  vkAllocateCommandBuffers(d.dev, &ca, &cb);
  VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  vkBeginCommandBuffer(cb, &bi);
  return cb;
}

static bool submit(Device& d, VkCommandBuffer cb) {
  vkEndCommandBuffer(cb);
  VkSubmitInfo s = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
  s.commandBufferCount = 1;
  s.pCommandBuffers = &cb;
  return !vkQueueSubmit(d.queue, 1, &s, VK_NULL_HANDLE) && !vkQueueWaitIdle(d.queue);
}

static uint32_t first_word(AHardwareBuffer* ahb) {
  void* p = nullptr;
  if (AHardwareBuffer_lock(ahb, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, nullptr, &p)) return 0;
  const uint32_t v = *static_cast<uint32_t*>(p);
  AHardwareBuffer_unlock(ahb, nullptr);
  return v;
}

// The route Android promises: the buffer as a VkImage of its own (VK_ANDROID_external_memory_
// android_hardware_buffer). Draws into it, and then asks whether the driver also lets a plain
// buffer lie over the same memory, as reims-vgpu's surface caches would need.
static void image_route(Device& d, AHardwareBuffer* ahb) {
  auto props_of = (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vkGetDeviceProcAddr(
      d.dev, "vkGetAndroidHardwareBufferPropertiesANDROID");
  VkAndroidHardwareBufferFormatPropertiesANDROID format = {
      VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
  VkAndroidHardwareBufferPropertiesANDROID props = {VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
                                                    &format};
  VkResult r = props_of(d.dev, ahb, &props);
  if (r) return (void)printf("image: no properties (%d)\n", r);
  AHardwareBuffer_Desc desc;
  AHardwareBuffer_describe(ahb, &desc);
  printf("image: vk format %d, external format %llu, memory types %#x, %llu bytes, features %#x\n", format.format,
         (unsigned long long)format.externalFormat, props.memoryTypeBits, (unsigned long long)props.allocationSize,
         format.formatFeatures);
  if (format.format == VK_FORMAT_UNDEFINED) return (void)printf("image: an external format only, no render target\n");
  VkExternalMemoryImageCreateInfo ext = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
  ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
  VkImageCreateInfo ic = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  ic.pNext = &ext;
  ic.imageType = VK_IMAGE_TYPE_2D;
  ic.format = format.format;
  ic.extent = {desc.width, desc.height, 1};
  ic.mipLevels = 1;
  ic.arrayLayers = 1;
  ic.samples = VK_SAMPLE_COUNT_1_BIT;
  ic.tiling = VK_IMAGE_TILING_OPTIMAL;
  ic.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  VkImage image;
  if ((r = vkCreateImage(d.dev, &ic, nullptr, &image))) return (void)printf("image: not creatable (%d)\n", r);
  VkMemoryDedicatedAllocateInfo dedicated = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
  dedicated.image = image;
  VkImportAndroidHardwareBufferInfoANDROID imp = {
      VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, &dedicated, ahb};
  VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &imp, props.allocationSize,
                             static_cast<uint32_t>(__builtin_ctz(props.memoryTypeBits))};
  VkDeviceMemory memory;
  if ((r = vkAllocateMemory(d.dev, &ai, nullptr, &memory))) return (void)printf("image: import refused (%d)\n", r);
  if ((r = vkBindImageMemory(d.dev, image, memory, 0))) return (void)printf("image: bind refused (%d)\n", r);
  VkCommandBuffer cb = begin(d);
  VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                       nullptr, 1, &b);
  VkClearColorValue color = {{1.0f, 0.0f, 1.0f, 1.0f}};
  vkCmdClearColorImage(cb, image, VK_IMAGE_LAYOUT_GENERAL, &color, 1, &b.subresourceRange);
  submit(d, cb);
  printf("image: a GPU clear of the image reads back %#x (%s)\n", first_word(ahb),
         first_word(ahb) == 0xffff00ffu ? "RIGHT" : "WRONG");

  // A linear image of the same memory would give reims-vgpu a row pitch to lay a buffer's bytes
  // out by; a buffer over it is what Vulkan does not promise.
  VkBufferCreateInfo bc = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bc.size = static_cast<VkDeviceSize>(desc.stride) * desc.height * 4;
  bc.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  VkExternalMemoryBufferCreateInfo eb = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, nullptr, ext.handleTypes};
  bc.pNext = &eb;
  VkBuffer buffer;
  if ((r = vkCreateBuffer(d.dev, &bc, nullptr, &buffer))) return (void)printf("alias: no buffer (%d)\n", r);
  VkMemoryRequirements req;
  vkGetBufferMemoryRequirements(d.dev, buffer, &req);
  if (!(req.memoryTypeBits & props.memoryTypeBits) || req.size > props.allocationSize)
    return (void)printf("alias: a buffer does not fit the image's memory (types %#x, %llu bytes)\n",
                        req.memoryTypeBits, (unsigned long long)req.size);
  if ((r = vkBindBufferMemory(d.dev, buffer, memory, 0))) return (void)printf("alias: bind refused (%d)\n", r);
  cb = begin(d);
  vkCmdFillBuffer(cb, buffer, 0, VK_WHOLE_SIZE, 0xff3366cc);
  submit(d, cb);
  void* p = nullptr;
  if (AHardwareBuffer_lock(ahb, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, nullptr, &p)) return;
  auto* words = static_cast<uint32_t*>(p);
  const size_t probe[] = {0, desc.width - 1, desc.stride * 7 + 13, size_t(desc.stride) * (desc.height - 1) + 5};
  bool right = true;
  for (size_t at : probe) right = right && words[at] == 0xff3366cc;
  AHardwareBuffer_unlock(ahb, nullptr);
  printf("alias: a buffer's write over the image reads back %s (not promised by Vulkan)\n", right ? "RIGHT" : "WRONG");
}

static void dma_buf_route(Device& d, AHardwareBuffer* ahb, uint32_t bytes, int fd, int index);

static void vulkan(AHardwareBuffer* ahb, uint32_t bytes, const Handle* h) {
  VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.apiVersion = VK_API_VERSION_1_1;
  VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  ic.pApplicationInfo = &app;
  VkInstance instance;
  if (vkCreateInstance(&ic, nullptr, &instance)) return (void)printf("vulkan: no instance\n");
  uint32_t n = 1;
  VkPhysicalDevice pd;
  vkEnumeratePhysicalDevices(instance, &n, &pd);
  uint32_t ne = 0;
  vkEnumerateDeviceExtensionProperties(pd, nullptr, &ne, nullptr);
  std::vector<VkExtensionProperties> ext(ne);
  vkEnumerateDeviceExtensionProperties(pd, nullptr, &ne, ext.data());
  auto has = [&](const char* e) {
    for (auto& x : ext)
      if (!strcmp(x.extensionName, e)) return true;
    return false;
  };
  const char* want[] = {"VK_KHR_external_memory_fd", "VK_EXT_external_memory_dma_buf",
                        "VK_ANDROID_external_memory_android_hardware_buffer", "VK_KHR_external_semaphore_fd",
                        "VK_EXT_queue_family_foreign"};
  std::vector<const char*> on;
  for (const char* e : want) {
    printf("vulkan: %s %s\n", e, has(e) ? "yes" : "no");
    if (has(e)) on.push_back(e);
  }
  const float one = 1;
  VkDeviceQueueCreateInfo q = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  q.queueCount = 1;
  q.pQueuePriorities = &one;
  VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  dc.queueCreateInfoCount = 1;
  dc.pQueueCreateInfos = &q;
  dc.enabledExtensionCount = on.size();
  dc.ppEnabledExtensionNames = on.data();
  VkDevice dev;
  if (vkCreateDevice(pd, &dc, nullptr, &dev)) return (void)printf("vulkan: no device\n");
  Device d = {pd, dev};
  vkGetDeviceQueue(dev, 0, 0, &d.queue);
  VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  vkCreateCommandPool(dev, &pc, nullptr, &d.pool);
  if (has(want[2])) image_route(d, ahb);
  if (!has(want[0]) || !has(want[1]) || !h) return;
  for (int i = 0; i < h->numFds; ++i) dma_buf_route(d, ahb, bytes, h->data[i], i);
}

// The dma-buf of a gralloc handle as a plain buffer's memory.
static void dma_buf_route(Device& d, AHardwareBuffer* ahb, uint32_t bytes, int fd, int index) {
  char link[64], name[128] = {};
  snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
  if (readlink(link, name, sizeof name - 1) < 0) name[0] = 0;
  const long long size = lseek(fd, 0, SEEK_END);
  printf("fd %d: %s, %lld bytes (the picture needs %u)\n", index, name, size, bytes);
  VkDevice dev = d.dev;
  auto fdProps = (PFN_vkGetMemoryFdPropertiesKHR)vkGetDeviceProcAddr(dev, "vkGetMemoryFdPropertiesKHR");
  VkMemoryFdPropertiesKHR props = {VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR};
  VkResult r = fdProps(dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, fd, &props);
  printf("fd %d: dma-buf memory types %#x (result %d)\n", index, props.memoryTypeBits, r);
  if (r) return;
  VkExternalMemoryBufferCreateInfo eb = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
  eb.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
  VkBufferCreateInfo bc = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bc.pNext = &eb;
  bc.size = bytes;
  bc.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  VkBuffer buffer;
  if (vkCreateBuffer(dev, &bc, nullptr, &buffer)) return (void)printf("vulkan: no external buffer\n");
  VkMemoryRequirements req;
  vkGetBufferMemoryRequirements(dev, buffer, &req);
  const uint32_t types = req.memoryTypeBits & props.memoryTypeBits;
  if (!types) return (void)printf("vulkan: no memory type for both\n");
  VkImportMemoryFdInfoKHR imp = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR};
  imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
  imp.fd = dup(fd);
  VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  ai.pNext = &imp;
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = __builtin_ctz(types);
  VkDeviceMemory memory;
  r = vkAllocateMemory(dev, &ai, nullptr, &memory);
  if (r) return (void)printf("vulkan: import refused (%d), size %llu\n", r, (unsigned long long)req.size);
  vkBindBufferMemory(dev, buffer, memory, 0);
  // Each row its number: right only where the buffer is linear at the pitch gralloc gave.
  AHardwareBuffer_Desc desc;
  AHardwareBuffer_describe(ahb, &desc);
  const VkDeviceSize pitch = VkDeviceSize(desc.stride) * 4;
  VkCommandBuffer cb = begin(d);
  for (uint32_t y = 0; y < desc.height; ++y) vkCmdFillBuffer(cb, buffer, y * pitch, pitch, 0xff000000 | y);
  submit(d, cb);
  void* p = nullptr;
  if (AHardwareBuffer_lock(ahb, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, nullptr, &p))
    return (void)printf("vulkan: cannot lock to check\n");
  auto* words = static_cast<uint32_t*>(p);
  uint32_t wrong = 0;
  for (uint32_t y = 0; y < desc.height; ++y)
    for (uint32_t x : {0u, 100u, desc.width - 1}) wrong += words[size_t(y) * desc.stride + x] != (0xff000000 | y);
  printf("vulkan: rows written by the GPU through the dma-buf read back with %u wrong: %s\n", wrong,
         wrong ? "NOT linear" : "RIGHT, linear at the gralloc's stride");
  AHardwareBuffer_unlock(ahb, nullptr);
}

int main() {
  const uint64_t shown = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER |
                         AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
  const uint64_t cpu = AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN;
  AHardwareBuffer* bgra = alloc(1170, 2598, 5 /* BGRA_8888 */, shown | cpu, "BGRA");
  alloc(1170, 2598, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, shown | cpu, "RGBA");
  for (auto [format, name] : {std::pair<uint32_t, const char*>{0x23, "YUV420"}, {0x36, "P010"}}) {
    AHardwareBuffer* b = alloc(1920, 1080, format,
                               AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY | cpu, name);
    AHardwareBuffer_Planes planes = {};
    if (b && !AHardwareBuffer_lockPlanes(b, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, -1, nullptr, &planes)) {
      for (uint32_t i = 0; i < planes.planeCount; ++i)
        printf("  plane %u: offset %td, pixel stride %u, row stride %u\n", i,
               static_cast<uint8_t*>(planes.planes[i].data) - static_cast<uint8_t*>(planes.planes[0].data),
               planes.planes[i].pixelStride, planes.planes[i].rowStride);
      AHardwareBuffer_unlock(b, nullptr);
    }
  }
  if (!bgra) return 1;
  AHardwareBuffer_Desc d;
  AHardwareBuffer_describe(bgra, &d);
  const Handle* h = handle_of(bgra);
  vulkan(bgra, d.stride * d.height * 4, h);
}
