#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <vector>

#include <native/directx/d3d8types.h>

#include "vk_loader.h"

namespace nvk {

class VkBackend;

// N2 counters. Everything here is diagnostic-only: the data is written to the
// native-vk log and used to compare upload pressure against the DXVK stack.
struct N2Stats {
  uint64_t textures = 0;
  uint64_t cubeTextures = 0;
  uint64_t buffers = 0;
  uint64_t images = 0;
  uint64_t uploadBytes = 0;
  uint64_t uploadCalls = 0;
  uint64_t mappedBytes = 0;
  uint64_t unsupportedFormats = 0;
  uint64_t failedAllocations = 0;
  uint64_t drawCalls = 0;
  uint64_t drawPrimitiveUpCalls = 0;
  uint64_t drawIndexedCalls = 0;
  uint64_t drawIndexedPrimitiveUpCalls = 0;
  uint64_t drawPrimitiveCalls = 0;
  uint64_t upBytes = 0;
  uint64_t maxUpBytes = 0;
  uint64_t setTextureCalls = 0;
  uint64_t setStreamSourceCalls = 0;
  uint64_t setIndicesCalls = 0;
};

N2Stats& Stats();
void LogStats(const char* tag);

// Best-effort D3D8 -> Vulkan format mapping. Returns VK_FORMAT_UNDEFINED for
// formats we cannot expose as a linearly tiled, host-visible image (DXT, etc.).
VkFormat MapD3DFormat(D3DFORMAT format);

uint32_t FindHostVisibleMemoryType(VkPhysicalDevice physical,
                                   uint32_t typeBits);

// A single host-visible, linearly tiled 2D image. GENERAL allows both direct
// CPU writes through LockRect and sampling from the N3 pipeline.
class VkGpuImage final {
 public:
  VkGpuImage() = default;
  ~VkGpuImage();

  VkGpuImage(const VkGpuImage&) = delete;
  VkGpuImage& operator=(const VkGpuImage&) = delete;

  bool Create(VkBackend* backend, VkFormat format, uint32_t width,
              uint32_t height);
  void* Map();
  void Unmap(uint64_t dirtyBytes);

  VkImage Image() const { return m_image; }
  VkImageView View() const { return m_view; }
  VkDeviceSize Pitch() const { return m_pitch; }
  VkDeviceSize Size() const { return m_size; }
  uint32_t Width() const { return m_width; }
  uint32_t Height() const { return m_height; }
  bool Valid() const { return m_image != VK_NULL_HANDLE; }

 private:
  void Destroy();

  VkBackend* m_backend = nullptr;
  VkDevice m_device = VK_NULL_HANDLE;
  VkImage m_image = VK_NULL_HANDLE;
  VkDeviceMemory m_memory = VK_NULL_HANDLE;
  VkImageView m_view = VK_NULL_HANDLE;
  void* m_data = nullptr;
  VkDeviceSize m_pitch = 0;
  VkDeviceSize m_size = 0;
  uint32_t m_width = 0;
  uint32_t m_height = 0;
  bool m_mapped = false;
};

// Host-visible vertex/index buffer. Lock returns the mapped pointer directly;
// Unlock flushes it so the GPU sees subsequent draws.
class VkGpuBuffer final {
 public:
  VkGpuBuffer() = default;
  ~VkGpuBuffer();

  VkGpuBuffer(const VkGpuBuffer&) = delete;
  VkGpuBuffer& operator=(const VkGpuBuffer&) = delete;

  bool Create(VkBackend* backend, uint32_t size);
  void* Map(uint32_t offset, uint32_t length);
  void Unlock(uint64_t dirtyBytes);

  VkBuffer Buffer() const { return m_buffer; }
  uint32_t Size() const { return m_size; }
  bool Valid() const { return m_buffer != VK_NULL_HANDLE; }

 private:
  void Destroy();

  VkBackend* m_backend = nullptr;
  VkDevice m_device = VK_NULL_HANDLE;
  VkBuffer m_buffer = VK_NULL_HANDLE;
  VkDeviceMemory m_memory = VK_NULL_HANDLE;
  void* m_data = nullptr;
  uint32_t m_size = 0;
  bool m_mapped = false;
};

// Texture with one linearly tiled image per mip level (and per cube face).
// Mip filtering is not wired up yet; level 0 is the image N3 will sample.
class VkTextureResource final {
 public:
  VkTextureResource(VkBackend* backend, uint32_t width, uint32_t height,
                    uint32_t levels, uint32_t faces, D3DFORMAT format);

  HRESULT LockRect(uint32_t face, uint32_t level, D3DLOCKED_RECT* locked,
                   const RECT* rect, DWORD flags);
  HRESULT UnlockRect(uint32_t face, uint32_t level);
  VkImageView LevelView(uint32_t face, uint32_t level) const;
  VkImage LevelImage(uint32_t face, uint32_t level) const;
  bool Valid() const { return !m_images.empty() && m_images[0] && m_images[0]->Valid(); }
  VkFormat Format() const { return m_format; }

 private:
  size_t Index(uint32_t face, uint32_t level) const;
  VkBackend* m_backend = nullptr;
  uint32_t m_width = 1;
  uint32_t m_height = 1;
  uint32_t m_levels = 1;
  uint32_t m_faces = 1;
  VkFormat m_format = VK_FORMAT_UNDEFINED;
  std::vector<std::unique_ptr<VkGpuImage>> m_images;
};

}  // namespace nvk
