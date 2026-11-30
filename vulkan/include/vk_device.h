#pragma once

#include <windows.h>

#include <memory>
#include <vector>

#include "vk_loader.h"
#include "nvk_render.h"

namespace nvk {

// Minimal Vulkan backend for N1: instance/device/surface/swapchain and a
// one-command-buffer-per-image clear path. No D3D9, no DXVK, no GLSL.
class VkBackend {
 public:
  ~VkBackend();

  bool Init(HWND hwnd, uint32_t width, uint32_t height);
  bool Resize(uint32_t width, uint32_t height);

  // N3 frame lifecycle. BeginScene/EndScene bracket the game's draw calls;
  // Present submits the already-recorded command buffer.
  bool BeginFrame(const float clear[4], float depth);
  bool RecordDraw(const NvkDrawDesc& desc);
  void EndFrame();
  HRESULT Present();
  void Shutdown();

  bool Initialized() const { return m_device != VK_NULL_HANDLE; }
  VkDevice Device() const { return m_device; }
  VkPhysicalDevice Physical() const { return m_physical; }
  VkQueue Queue() const { return m_queue; }
  VkCommandPool Pool() const { return m_pool; }
  VkSemaphore ImageAvailable() const { return m_imageAvailable; }
  VkSemaphore RenderDone() const { return m_renderDone; }
  VkFence FrameFence() const { return m_fence; }
  VkCommandBuffer FrameCommand(uint32_t index) const { return m_commands[index]; }
  const std::vector<VkImage>& Images() const { return m_images; }
  VkFormat Format() const { return m_format; }
  VkExtent2D Extent() const { return m_extent; }
  uint32_t ImageCount() const { return static_cast<uint32_t>(m_images.size()); }
  bool FrameActive() const { return m_frameActive; }

 private:
  bool CreateInstance();
  bool PickPhysicalDevice();
  bool CreateDevice();
  bool CreateSyncObjects();
  bool CreateSwapchain();
  void DestroySwapchain();

  VkInstance m_instance = VK_NULL_HANDLE;
  VkPhysicalDevice m_physical = VK_NULL_HANDLE;
  VkSurfaceKHR m_surface = VK_NULL_HANDLE;
  VkDevice m_device = VK_NULL_HANDLE;
  VkQueue m_queue = VK_NULL_HANDLE;
  uint32_t m_queueFamily = 0;

  VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
  VkFormat m_format = VK_FORMAT_B8G8R8A8_UNORM;
  VkPresentModeKHR m_presentMode = VK_PRESENT_MODE_FIFO_KHR;
  VkExtent2D m_extent = {640, 480};
  std::vector<VkImage> m_images;
  std::vector<VkImageLayout> m_layouts;
  std::vector<VkCommandBuffer> m_commands;

  VkCommandPool m_pool = VK_NULL_HANDLE;
  std::unique_ptr<NvkRenderer> m_renderer;
  bool m_frameActive = false;
  bool m_frameRecorded = false;
  bool m_fenceArmed = false;
  uint32_t m_frameImage = 0;
  VkCommandBuffer m_frameCommand = VK_NULL_HANDLE;
  VkSemaphore m_imageAvailable = VK_NULL_HANDLE;
  VkSemaphore m_renderDone = VK_NULL_HANDLE;
  VkFence m_fence = VK_NULL_HANDLE;

  enum : size_t { kFrameSamples = 4096 };

  LARGE_INTEGER m_start = {};
  LARGE_INTEGER m_lastLog = {};
  LARGE_INTEGER m_lastPresentTick = {};
  double m_frameMs[kFrameSamples]{};
  size_t m_frameCount = 0;
  size_t m_framePos = 0;
  uint64_t m_presents = 0;
};

}  // namespace nvk
