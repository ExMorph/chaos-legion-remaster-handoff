#include "vk_device.h"

#include <cstdlib>
#include <cstring>

#include <algorithm>
#include <cstdio>

#include <native/directx/d3d8.h>

#include "nvk_log.h"
#include "vk_resource.h"

namespace nvk {

namespace {

const char* VkResultName(VkResult r) {
#define CASE(x) \
  case x:      \
    return #x
  switch (r) {
    CASE(VK_SUCCESS);
    CASE(VK_TIMEOUT);
    CASE(VK_ERROR_OUT_OF_DATE_KHR);
    CASE(VK_ERROR_SURFACE_LOST_KHR);
    CASE(VK_SUBOPTIMAL_KHR);
    CASE(VK_ERROR_DEVICE_LOST);
    default:
      return "VK_ERROR_...";
  }
#undef CASE
}

uint32_t Clamp(uint32_t value, uint32_t low, uint32_t high) {
  if (high != 0 && high != 0xFFFFFFFFu) {
    value = std::min(value, high);
  }
  return std::max(value, low);
}

double QpcDeltaMs(LARGE_INTEGER from, LARGE_INTEGER to) {
  static double frequency = 0.0;
  if (frequency == 0.0) {
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    frequency = f.QuadPart ? static_cast<double>(f.QuadPart) : 1.0;
  }
  return static_cast<double>(to.QuadPart - from.QuadPart) * 1000.0 / frequency;
}

double Percentile(const double* sorted, size_t count, double fraction) {
  if (!count) return 0.0;
  const double position = fraction * static_cast<double>(count - 1);
  const size_t low = static_cast<size_t>(position);
  const size_t high = std::min(low + 1, count - 1);
  const double weight = position - static_cast<double>(low);
  return sorted[low] * (1.0 - weight) + sorted[high] * weight;
}

}  // namespace

VkBackend::~VkBackend() { Shutdown(); }

bool VkBackend::Init(HWND hwnd, uint32_t width, uint32_t height) {
  if (!VkLoad()) {
    Log("vulkan loader: %s", VkLastError());
    return false;
  }
  if (!hwnd) {
    hwnd = GetForegroundWindow();
  }
  if (!hwnd) {
    Log("no HWND for surface");
    return false;
  }
  if (!width) width = 640;
  if (!height) height = 480;
  m_extent = {width, height};

  QueryPerformanceCounter(&m_start);
  m_lastLog = m_start;

  if (!CreateInstance()) return false;

  VkWin32SurfaceCreateInfoKHR surfaceInfo{
      VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
  surfaceInfo.hinstance = GetModuleHandle(nullptr);
  surfaceInfo.hwnd = hwnd;
  VkResult r = fnCreateWin32SurfaceKHR(m_instance, &surfaceInfo, nullptr,
                                       &m_surface);
  if (r != VK_SUCCESS) {
    Log("CreateWin32SurfaceKHR: %s", VkResultName(r));
    return false;
  }

  if (!PickPhysicalDevice()) return false;
  if (!CreateDevice()) return false;
  if (!CreateSyncObjects()) return false;
  if (!CreateSwapchain()) return false;

  m_renderer = std::make_unique<NvkRenderer>(this);
  if (!m_renderer->Init()) {
    Log("N3 renderer init failed; drawing stays disabled");
    m_renderer.reset();
  }

  VkPhysicalDeviceProperties props{};
  fnGetPhysicalDeviceProperties(m_physical, &props);
  Log("device: %s (%04x:%04x), api %u.%u.%u, queue family %u",
      props.deviceName, props.vendorID, props.deviceID,
      VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
      VK_VERSION_PATCH(props.apiVersion), m_queueFamily);
  Log("swapchain: %ux%u format=%d presentMode=%d images=%zu", m_extent.width,
      m_extent.height, static_cast<int>(m_format),
      static_cast<int>(m_presentMode), m_images.size());
  return true;
}

bool VkBackend::CreateInstance() {
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = "Chaos Legion native-vk";
  app.applicationVersion = 1;
  app.pEngineName = "native-vk N1";
  app.engineVersion = 1;
  app.apiVersion = VK_API_VERSION_1_0;

  const char* extensions[] = {"VK_KHR_surface", "VK_KHR_win32_surface"};
  VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  info.pApplicationInfo = &app;
  info.enabledExtensionCount = 2;
  info.ppEnabledExtensionNames = extensions;

  VkResult r = fnCreateInstance(&info, nullptr, &m_instance);
  if (r != VK_SUCCESS) {
    Log("CreateInstance: %s", VkResultName(r));
    return false;
  }
  if (!VkLoadInstance(m_instance)) {
    Log("VkLoadInstance: %s", VkLastError());
    return false;
  }
  return true;
}

bool VkBackend::PickPhysicalDevice() {
  uint32_t count = 0;
  VkResult r = fnEnumeratePhysicalDevices(m_instance, &count, nullptr);
  if (r != VK_SUCCESS || count == 0) {
    Log("EnumeratePhysicalDevices: %s (%u)", VkResultName(r), count);
    return false;
  }

  std::vector<VkPhysicalDevice> devices(count);
  fnEnumeratePhysicalDevices(m_instance, &count, devices.data());

  for (VkPhysicalDevice device : devices) {
    VkPhysicalDeviceProperties props{};
    fnGetPhysicalDeviceProperties(device, &props);

    uint32_t families = 0;
    fnGetPhysicalDeviceQueueFamilyProperties(device, &families, nullptr);
    std::vector<VkQueueFamilyProperties> propsList(families);
    fnGetPhysicalDeviceQueueFamilyProperties(device, &families,
                                             propsList.data());

    for (uint32_t i = 0; i < families; ++i) {
      if (!(propsList[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
      VkBool32 present = VK_FALSE;
      r = fnGetPhysicalDeviceSurfaceSupportKHR(device, i, m_surface, &present);
      if (r == VK_SUCCESS && present) {
        m_physical = device;
        m_queueFamily = i;
        Log("selected adapter: %s, family %u", props.deviceName, i);

        VkPhysicalDeviceMemoryProperties memory{};
        fnGetPhysicalDeviceMemoryProperties(device, &memory);
        bool localHeap[VK_MAX_MEMORY_HEAPS]{};
        bool hostHeap[VK_MAX_MEMORY_HEAPS]{};
        for (uint32_t t = 0; t < memory.memoryTypeCount; ++t) {
          VkMemoryPropertyFlags flags = memory.memoryTypes[t].propertyFlags;
          if (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) {
            localHeap[memory.memoryTypes[t].heapIndex] = true;
          }
          if (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
            hostHeap[memory.memoryTypes[t].heapIndex] = true;
          }
        }
        uint64_t localBytes = 0;
        uint64_t hostBytes = 0;
        for (uint32_t h = 0; h < memory.memoryHeapCount; ++h) {
          if (localHeap[h]) localBytes += memory.memoryHeaps[h].size;
          if (hostHeap[h]) hostBytes += memory.memoryHeaps[h].size;
        }
        Log("memory budget: deviceLocal=%llu MiB hostVisible=%llu MiB heaps=%u",
            static_cast<unsigned long long>(localBytes / (1024u * 1024u)),
            static_cast<unsigned long long>(hostBytes / (1024u * 1024u)),
            memory.memoryHeapCount);
        return true;
      }
    }
  }

  Log("no device with graphics+present support");
  return false;
}

bool VkBackend::CreateDevice() {
  float priority = 1.0f;
  VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  queueInfo.queueFamilyIndex = m_queueFamily;
  queueInfo.queueCount = 1;
  queueInfo.pQueuePriorities = &priority;

  const char* extensions[] = {"VK_KHR_swapchain"};
  VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  info.queueCreateInfoCount = 1;
  info.pQueueCreateInfos = &queueInfo;
  info.enabledExtensionCount = 1;
  info.ppEnabledExtensionNames = extensions;

  VkResult r = fnCreateDevice(m_physical, &info, nullptr, &m_device);
  if (r != VK_SUCCESS) {
    Log("CreateDevice: %s", VkResultName(r));
    return false;
  }
  fnGetDeviceQueue(m_device, m_queueFamily, 0, &m_queue);

  VkCommandPoolCreateInfo poolInfo{
      VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  poolInfo.queueFamilyIndex = m_queueFamily;
  r = fnCreateCommandPool(m_device, &poolInfo, nullptr, &m_pool);
  if (r != VK_SUCCESS) {
    Log("CreateCommandPool: %s", VkResultName(r));
    return false;
  }
  return true;
}

bool VkBackend::CreateSyncObjects() {
  VkSemaphoreCreateInfo semaInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  VkResult r = fnCreateSemaphore(m_device, &semaInfo, nullptr,
                                 &m_imageAvailable);
  if (r != VK_SUCCESS) {
    Log("CreateSemaphore(imageAvailable): %s", VkResultName(r));
    return false;
  }
  r = fnCreateSemaphore(m_device, &semaInfo, nullptr, &m_renderDone);
  if (r != VK_SUCCESS) {
    Log("CreateSemaphore(renderDone): %s", VkResultName(r));
    return false;
  }

  VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
  r = fnCreateFence(m_device, &fenceInfo, nullptr, &m_fence);
  if (r != VK_SUCCESS) {
    Log("CreateFence: %s", VkResultName(r));
    return false;
  }
  return true;
}

bool VkBackend::CreateSwapchain() {
  VkSurfaceCapabilitiesKHR caps{};
  VkResult r = fnGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physical, m_surface,
                                                         &caps);
  if (r != VK_SUCCESS) {
    Log("GetSurfaceCapabilities: %s", VkResultName(r));
    return false;
  }

  uint32_t formatCount = 0;
  fnGetPhysicalDeviceSurfaceFormatsKHR(m_physical, m_surface, &formatCount,
                                       nullptr);
  std::vector<VkSurfaceFormatKHR> formats(formatCount);
  fnGetPhysicalDeviceSurfaceFormatsKHR(m_physical, m_surface, &formatCount,
                                       formats.data());
  if (formats.empty()) {
    Log("no surface formats");
    return false;
  }
  VkSurfaceFormatKHR chosen = formats[0];
  for (const auto& f : formats) {
    if (f.format == VK_FORMAT_B8G8R8A8_UNORM &&
        f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
      chosen = f;
      break;
    }
  }

  uint32_t modeCount = 0;
  fnGetPhysicalDeviceSurfacePresentModesKHR(m_physical, m_surface, &modeCount,
                                            nullptr);
  std::vector<VkPresentModeKHR> modes(modeCount);
  fnGetPhysicalDeviceSurfacePresentModesKHR(m_physical, m_surface, &modeCount,
                                            modes.data());
  VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
  for (VkPresentModeKHR m : modes) {
    if (m == VK_PRESENT_MODE_IMMEDIATE_KHR) {
      mode = m;
      break;
    }
  }

  uint32_t minImages = std::max(2u, caps.minImageCount);
  if (caps.maxImageCount != 0 && minImages > caps.maxImageCount) {
    minImages = caps.maxImageCount;
  }
  m_extent.width = Clamp(m_extent.width, caps.minImageExtent.width,
                         caps.maxImageExtent.width);
  m_extent.height = Clamp(m_extent.height, caps.minImageExtent.height,
                          caps.maxImageExtent.height);

  VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
  info.surface = m_surface;
  info.minImageCount = minImages;
  info.imageFormat = chosen.format;
  info.imageColorSpace = chosen.colorSpace;
  info.imageExtent = m_extent;
  info.imageArrayLayers = 1;
  info.imageUsage =
      VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.preTransform = caps.currentTransform;
  info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  info.presentMode = mode;
  info.clipped = VK_TRUE;
  info.oldSwapchain = m_swapchain;

  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  r = fnCreateSwapchainKHR(m_device, &info, nullptr, &swapchain);
  if (r != VK_SUCCESS) {
    Log("CreateSwapchain: %s", VkResultName(r));
    return false;
  }
  if (m_swapchain != VK_NULL_HANDLE) {
    fnDestroySwapchainKHR(m_device, m_swapchain, nullptr);
  }
  m_swapchain = swapchain;
  m_format = chosen.format;
  m_presentMode = mode;

  uint32_t count = 0;
  fnGetSwapchainImagesKHR(m_device, m_swapchain, &count, nullptr);
  m_images.resize(count);
  fnGetSwapchainImagesKHR(m_device, m_swapchain, &count, m_images.data());
  m_layouts.assign(count, VK_IMAGE_LAYOUT_UNDEFINED);

  if (!m_commands.empty()) {
    fnFreeCommandBuffers(m_device, m_pool,
                         static_cast<uint32_t>(m_commands.size()),
                         m_commands.data());
    m_commands.clear();
  }
  m_commands.resize(count);
  VkCommandBufferAllocateInfo allocInfo{
      VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  allocInfo.commandPool = m_pool;
  allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  allocInfo.commandBufferCount = count;
  r = fnAllocateCommandBuffers(m_device, &allocInfo, m_commands.data());
  if (r != VK_SUCCESS) {
    Log("AllocateCommandBuffers: %s", VkResultName(r));
    return false;
  }
  return true;
}

void VkBackend::DestroySwapchain() {
  if (m_device != VK_NULL_HANDLE && !m_commands.empty()) {
    fnFreeCommandBuffers(m_device, m_pool,
                         static_cast<uint32_t>(m_commands.size()),
                         m_commands.data());
  }
  m_commands.clear();
  m_images.clear();
  m_layouts.clear();
  if (m_device != VK_NULL_HANDLE && m_swapchain != VK_NULL_HANDLE) {
    fnDestroySwapchainKHR(m_device, m_swapchain, nullptr);
  }
  m_swapchain = VK_NULL_HANDLE;
}

bool VkBackend::Resize(uint32_t width, uint32_t height) {
  if (!Initialized()) return false;
  if (width) m_extent.width = width;
  if (height) m_extent.height = height;
  fnDeviceWaitIdle(m_device);
  DestroySwapchain();
  bool ok = CreateSwapchain();
  if (ok && m_renderer) ok = m_renderer->SwapchainChanged();
  m_frameActive = false;
  m_frameRecorded = false;
  Log("resize: %ux%u -> %s", m_extent.width, m_extent.height,
      ok ? "ok" : "failed");
  return ok;
}

bool VkBackend::BeginFrame(const float clear[4], float depth) {
  const char* traceEnv = std::getenv("NVK_TRACE_GAME");
  const bool trace = traceEnv && *traceEnv && std::strcmp(traceEnv, "0") != 0;
  if (trace) Log("BeginFrame: enter active=%u", m_frameActive ? 1u : 0u);
  if (!Initialized() || m_swapchain == VK_NULL_HANDLE || m_frameActive) {
    return false;
  }
  // A freshly created device has an unsignalled fence in practice, and no
  // submit has happened yet. Waiting would deadlock on the first frame.
  if (m_fenceArmed) {
    VkResult result =
        fnWaitForFences(m_device, 1, &m_fence, VK_TRUE, 1000000000ULL);
    if (trace) Log("BeginFrame: fence wait %s", VkResultName(result));
    if (result == VK_TIMEOUT) {
      // Never deadlock the game on a stuck GPU; the next submit re-arms it.
      Log("WARNING: fence wait timeout; continuing without GPU sync");
    } else if (result != VK_SUCCESS) {
      Log("WaitForFences: %s", VkResultName(result));
      return false;
    }
    m_fenceArmed = false;
    fnResetFences(m_device, 1, &m_fence);
    if (trace) Log("BeginFrame: fence reset");
  } else if (trace) {
    Log("BeginFrame: first frame, skip fence wait");
  }

  uint32_t imageIndex = 0;
  VkResult result = fnAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX,
                                 m_imageAvailable, VK_NULL_HANDLE, &imageIndex);
  if (trace) Log("BeginFrame: acquire %s image=%u", VkResultName(result), imageIndex);
  if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
    if (!Resize(m_extent.width, m_extent.height)) return false;
    result = fnAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX,
                                   m_imageAvailable, VK_NULL_HANDLE,
                                   &imageIndex);
  }
  if (result != VK_SUCCESS) {
    Log("AcquireNextImage: %s", VkResultName(result));
    return false;
  }

  VkCommandBuffer cb = m_commands[imageIndex];
  VkCommandBufferBeginInfo beginInfo{
      VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  result = fnBeginCommandBuffer(cb, &beginInfo);
  if (trace) Log("BeginFrame: cb begin %s", VkResultName(result));
  if (result != VK_SUCCESS) {
    Log("BeginCommandBuffer: %s", VkResultName(result));
    return false;
  }
  if (m_renderer && !m_renderer->BeginRenderPass(cb, imageIndex, clear, depth)) {
    Log("BeginRenderPass failed");
    fnEndCommandBuffer(cb);
    return false;
  }
  if (trace) Log("BeginFrame: render pass begun");

  m_frameActive = true;
  m_frameRecorded = false;
  m_frameImage = imageIndex;
  m_frameCommand = cb;
  return true;
}

bool VkBackend::RecordDraw(const NvkDrawDesc& desc) {
  if (!m_frameActive || !m_renderer) return false;
  return m_renderer->Draw(m_frameCommand, desc);
}

void VkBackend::EndFrame() {
  if (!m_frameActive || m_frameRecorded) return;
  if (m_renderer) m_renderer->EndRenderPass(m_frameCommand);
  VkResult result = fnEndCommandBuffer(m_frameCommand);
  if (result != VK_SUCCESS) Log("EndCommandBuffer: %s", VkResultName(result));
  m_frameRecorded = true;
}

HRESULT VkBackend::Present() {
  if (!Initialized() || m_swapchain == VK_NULL_HANDLE) {
    return D3DERR_INVALIDCALL;
  }
  if (!m_frameActive) {
    // Defensive path: the game skipped BeginScene/EndScene. Submit an empty
    // frame so the presentation cadence stays intact.
    float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    if (!BeginFrame(black, 1.0f)) return E_FAIL;
    EndFrame();
  }
  if (!m_frameRecorded) EndFrame();

  VkPipelineStageFlags waitStage =
      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.waitSemaphoreCount = 1;
  submit.pWaitSemaphores = &m_imageAvailable;
  submit.pWaitDstStageMask = &waitStage;
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &m_frameCommand;
  submit.signalSemaphoreCount = 1;
  submit.pSignalSemaphores = &m_renderDone;
  VkResult result = fnQueueSubmit(m_queue, 1, &submit, m_fence);
  if (result != VK_SUCCESS) {
    Log("QueueSubmit: %s", VkResultName(result));
    return E_FAIL;
  }
  m_fenceArmed = true;

  VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
  present.waitSemaphoreCount = 1;
  present.pWaitSemaphores = &m_renderDone;
  present.swapchainCount = 1;
  present.pSwapchains = &m_swapchain;
  present.pImageIndices = &m_frameImage;
  result = fnQueuePresentKHR(m_queue, &present);
  m_layouts[m_frameImage] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  m_frameActive = false;
  m_frameRecorded = false;
  if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
    Resize(m_extent.width, m_extent.height);
  } else if (result != VK_SUCCESS) {
    Log("QueuePresent: %s", VkResultName(result));
    return E_FAIL;
  }

  ++m_presents;
  LARGE_INTEGER now = {};
  QueryPerformanceCounter(&now);
  if (m_presents == 1) m_lastLog = now;
  if (m_lastPresentTick.QuadPart != 0) {
    const double ms = QpcDeltaMs(m_lastPresentTick, now);
    if (ms > 0.0 && ms < 1000.0) {
      m_frameMs[m_framePos] = ms;
      m_framePos = (m_framePos + 1) % kFrameSamples;
      if (m_frameCount < kFrameSamples) ++m_frameCount;
    }
  }
  m_lastPresentTick = now;

  if (m_presents % 120 == 0) {
    const double seconds = QpcDeltaMs(m_lastLog, now) / 1000.0;
    double sorted[kFrameSamples];
    const size_t samples =
        std::min(m_frameCount, static_cast<size_t>(kFrameSamples));
    for (size_t i = 0; i < samples; ++i) {
      sorted[i] = m_frameMs[(m_framePos + kFrameSamples - samples + i) %
                            kFrameSamples];
    }
    std::sort(sorted, sorted + samples);
    const double p50 = Percentile(sorted, samples, 0.50);
    const double p95 = Percentile(sorted, samples, 0.95);
    const double p99 = Percentile(sorted, samples, 0.99);
    const double worst = samples ? sorted[samples - 1] : 0.0;
    Log("presents=%llu avg_fps=%.1f frameMs p50=%.2f p95=%.2f p99=%.2f "
        "max=%.2f n=%llu",
        static_cast<unsigned long long>(m_presents),
        seconds > 0 ? 120.0 / seconds : 0.0, p50, p95, p99, worst,
        static_cast<unsigned long long>(samples));
    if (m_renderer) {
      Log("N3 renderer: draws=%llu indexed=%llu vertices=%llu skipped=%llu",
          static_cast<unsigned long long>(m_renderer->DrawCalls()),
          static_cast<unsigned long long>(m_renderer->IndexedDraws()),
          static_cast<unsigned long long>(m_renderer->DrawnVertices()),
          static_cast<unsigned long long>(m_renderer->SkippedDraws()));
    }
    if (m_presents % 600 == 0) LogStats("present");
    m_lastLog = now;
  }
  return D3D_OK;
}

void VkBackend::Shutdown() {
  if (m_device == VK_NULL_HANDLE) return;
  fnDeviceWaitIdle(m_device);
  if (m_renderer) {
    m_renderer->Shutdown();
    m_renderer.reset();
  }
  fnDestroyFence(m_device, m_fence, nullptr);
  fnDestroySemaphore(m_device, m_imageAvailable, nullptr);
  fnDestroySemaphore(m_device, m_renderDone, nullptr);
  DestroySwapchain();
  fnDestroyCommandPool(m_device, m_pool, nullptr);
  fnDestroyDevice(m_device, nullptr);
  m_device = VK_NULL_HANDLE;
  if (m_instance != VK_NULL_HANDLE) {
    fnDestroySurfaceKHR(m_instance, m_surface, nullptr);
    fnDestroyInstance(m_instance, nullptr);
    m_instance = VK_NULL_HANDLE;
  }
  Log("shutdown: %llu presents",
      static_cast<unsigned long long>(m_presents));
  LogStats("backend shutdown");
}

}  // namespace nvk
