#include "vk_resource.h"

#include <native/directx/d3d8.h>

#include <algorithm>
#include <cstring>

#include "nvk_log.h"
#include "vk_device.h"
#include "vk_loader.h"

namespace nvk {

namespace {

N2Stats g_stats;

const char* ResultName(VkResult r) {
#define CASE(x) \
  case x:      \
    return #x
  switch (r) {
    CASE(VK_SUCCESS);
    CASE(VK_ERROR_OUT_OF_HOST_MEMORY);
    CASE(VK_ERROR_OUT_OF_DEVICE_MEMORY);
    default:
      return "VK_ERROR_...";
  }
#undef CASE
}

uint32_t Max(uint32_t a, uint32_t b) { return a > b ? a : b; }

}  // namespace

N2Stats& Stats() { return g_stats; }

void LogStats(const char* tag) {
  Log("N2 stats (%s): textures=%llu cube=%llu buffers=%llu images=%llu "
      "uploadBytes=%llu uploadCalls=%llu mappedBytes=%llu "
      "unsupportedFormats=%llu failedAllocations=%llu",
      tag, static_cast<unsigned long long>(g_stats.textures),
      static_cast<unsigned long long>(g_stats.cubeTextures),
      static_cast<unsigned long long>(g_stats.buffers),
      static_cast<unsigned long long>(g_stats.images),
      static_cast<unsigned long long>(g_stats.uploadBytes),
      static_cast<unsigned long long>(g_stats.uploadCalls),
      static_cast<unsigned long long>(g_stats.mappedBytes),
      static_cast<unsigned long long>(g_stats.unsupportedFormats),
      static_cast<unsigned long long>(g_stats.failedAllocations));
  Log("N2 draws (%s): drawCalls=%llu up=%llu indexed=%llu indexedUp=%llu "
      "primitive=%llu upBytes=%llu maxUpBytes=%llu setTexture=%llu "
      "streamSource=%llu setIndices=%llu",
      tag, static_cast<unsigned long long>(g_stats.drawCalls),
      static_cast<unsigned long long>(g_stats.drawPrimitiveUpCalls),
      static_cast<unsigned long long>(g_stats.drawIndexedCalls),
      static_cast<unsigned long long>(g_stats.drawIndexedPrimitiveUpCalls),
      static_cast<unsigned long long>(g_stats.drawPrimitiveCalls),
      static_cast<unsigned long long>(g_stats.upBytes),
      static_cast<unsigned long long>(g_stats.maxUpBytes),
      static_cast<unsigned long long>(g_stats.setTextureCalls),
      static_cast<unsigned long long>(g_stats.setStreamSourceCalls),
      static_cast<unsigned long long>(g_stats.setIndicesCalls));
  Log("N2 memory: allocated=%llu MiB (host-visible images/buffers)",
      static_cast<unsigned long long>(g_stats.mappedBytes / (1024u * 1024u)));
}

VkFormat MapD3DFormat(D3DFORMAT format) {
  switch (format) {
    case D3DFMT_A8R8G8B8:
    case D3DFMT_X8R8G8B8:
      return VK_FORMAT_B8G8R8A8_UNORM;
    case D3DFMT_R5G6B5:
      return VK_FORMAT_R5G6B5_UNORM_PACK16;
    case D3DFMT_A1R5G5B5:
    case D3DFMT_X1R5G5B5:
      return VK_FORMAT_R5G5B5A1_UNORM_PACK16;
    case D3DFMT_A8:
      return VK_FORMAT_R8_UNORM;
    case D3DFMT_L8:
      return VK_FORMAT_R8_UNORM;
    case D3DFMT_V8U8:
      return VK_FORMAT_R8G8_SNORM;
    default:
      return VK_FORMAT_UNDEFINED;
  }
}

uint32_t FindHostVisibleMemoryType(VkPhysicalDevice physical,
                                   uint32_t typeBits) {
  VkPhysicalDeviceMemoryProperties props{};
  fnGetPhysicalDeviceMemoryProperties(physical, &props);

  // Prefer host-visible + coherent + cached, then coherent, then any host
  // visible memory. Coherent is effectively required because the D3D8 game
  // writes through Lock pointers without explicit flush calls.
  for (int pass = 0; pass < 3; ++pass) {
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
      if (!(typeBits & (1u << i))) continue;
      VkMemoryPropertyFlags flags = props.memoryTypes[i].propertyFlags;
      if (!(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) continue;
      if (pass == 0 && !(flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) continue;
      if (pass == 0 && !(flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) continue;
      if (pass == 1 && !(flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) continue;
      return i;
    }
  }
  return UINT32_MAX;
}

VkGpuImage::~VkGpuImage() { Destroy(); }

void VkGpuImage::Destroy() {
  if (!m_backend || !m_backend->Initialized()) return;
  if (m_mapped) {
    fnUnmapMemory(m_device, m_memory);
    m_mapped = false;
  }
  if (m_view != VK_NULL_HANDLE) {
    fnDestroyImageView(m_device, m_view, nullptr);
    m_view = VK_NULL_HANDLE;
  }
  if (m_image != VK_NULL_HANDLE) {
    fnDestroyImage(m_device, m_image, nullptr);
    m_image = VK_NULL_HANDLE;
  }
  if (m_memory != VK_NULL_HANDLE) {
    fnFreeMemory(m_device, m_memory, nullptr);
    m_memory = VK_NULL_HANDLE;
  }
  m_data = nullptr;
}

bool VkGpuImage::Create(VkBackend* backend, VkFormat format, uint32_t width,
                        uint32_t height) {
  m_backend = backend;
  if (!backend || !backend->Initialized() || format == VK_FORMAT_UNDEFINED) {
    ++g_stats.failedAllocations;
    return false;
  }
  m_device = backend->Device();
  m_width = Max(1, width);
  m_height = Max(1, height);

  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {m_width, m_height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_LINEAR;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  // GENERAL keeps the image directly writable through LockRect while also
  // being valid for sampling. PREINITIALIZED would require a layout round trip
  // on every upload. N3 records a HOST_WRITE -> SHADER_READ barrier per frame.
  info.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

  VkResult r = fnCreateImage(m_device, &info, nullptr, &m_image);
  if (r != VK_SUCCESS) {
    Log("createImage %ux%u fmt=%d: %s", m_width, m_height,
        static_cast<int>(format), ResultName(r));
    ++g_stats.failedAllocations;
    m_image = VK_NULL_HANDLE;
    return false;
  }

  VkMemoryRequirements req{};
  fnGetImageMemoryRequirements(m_device, m_image, &req);
  uint32_t memoryType = FindHostVisibleMemoryType(backend->Physical(), req.memoryTypeBits);
  if (memoryType == UINT32_MAX) {
    Log("no host-visible memory for image %ux%u", m_width, m_height);
    ++g_stats.failedAllocations;
    Destroy();
    return false;
  }
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = memoryType;
  r = fnAllocateMemory(m_device, &alloc, nullptr, &m_memory);
  if (r != VK_SUCCESS) {
    Log("allocateMemory (image): %s", ResultName(r));
    ++g_stats.failedAllocations;
    Destroy();
    return false;
  }
  r = fnBindImageMemory(m_device, m_image, m_memory, 0);
  if (r != VK_SUCCESS) {
    Log("bindImageMemory: %s", ResultName(r));
    ++g_stats.failedAllocations;
    Destroy();
    return false;
  }

  VkImageSubresource sub{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
  VkSubresourceLayout layout{};
  fnGetImageSubresourceLayout(m_device, m_image, &sub, &layout);
  m_pitch = layout.rowPitch;
  m_size = layout.size;
  if (m_pitch == 0 || m_size == 0) {
    Destroy();
    ++g_stats.failedAllocations;
    return false;
  }

  VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  viewInfo.image = m_image;
  viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
  viewInfo.format = format;
  viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  r = fnCreateImageView(m_device, &viewInfo, nullptr, &m_view);
  if (r != VK_SUCCESS) {
    Log("createImageView: %s", ResultName(r));
    Destroy();
    ++g_stats.failedAllocations;
    return false;
  }

  ++g_stats.images;
  g_stats.mappedBytes += static_cast<uint64_t>(m_size);
  return true;
}

void* VkGpuImage::Map() {
  if (!Valid() || m_mapped) return nullptr;
  VkResult r = fnMapMemory(m_device, m_memory, 0, VK_WHOLE_SIZE, 0, &m_data);
  if (r != VK_SUCCESS) {
    Log("mapMemory (image): %s", ResultName(r));
    return nullptr;
  }
  m_mapped = true;
  return m_data;
}

void VkGpuImage::Unmap(uint64_t dirtyBytes) {
  if (!m_mapped) return;
  // N2 allocations are HOST_COHERENT, so no vkFlushMappedMemoryRanges is
  // required. Flushing the whole allocation on every unlock caused visible
  // present-time hitches during the smoke run.
  if (dirtyBytes) {
    g_stats.uploadBytes += dirtyBytes;
    ++g_stats.uploadCalls;
  }
  fnUnmapMemory(m_device, m_memory);
  m_mapped = false;
  m_data = nullptr;
}

VkGpuBuffer::~VkGpuBuffer() { Destroy(); }

void VkGpuBuffer::Destroy() {
  if (!m_backend || !m_backend->Initialized()) return;
  if (m_mapped) {
    fnUnmapMemory(m_device, m_memory);
    m_mapped = false;
  }
  if (m_buffer != VK_NULL_HANDLE) {
    fnDestroyBuffer(m_device, m_buffer, nullptr);
    m_buffer = VK_NULL_HANDLE;
  }
  if (m_memory != VK_NULL_HANDLE) {
    fnFreeMemory(m_device, m_memory, nullptr);
    m_memory = VK_NULL_HANDLE;
  }
  m_data = nullptr;
}

bool VkGpuBuffer::Create(VkBackend* backend, uint32_t size) {
  m_backend = backend;
  m_size = Max(4, size);
  if (!backend || !backend->Initialized()) {
    ++g_stats.failedAllocations;
    return false;
  }
  m_device = backend->Device();

  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = m_size;
  info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
               VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
               VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VkResult r = fnCreateBuffer(m_device, &info, nullptr, &m_buffer);
  if (r != VK_SUCCESS) {
    Log("createBuffer %u: %s", m_size, ResultName(r));
    ++g_stats.failedAllocations;
    m_buffer = VK_NULL_HANDLE;
    return false;
  }
  VkMemoryRequirements req{};
  fnGetBufferMemoryRequirements(m_device, m_buffer, &req);
  uint32_t memoryType = FindHostVisibleMemoryType(backend->Physical(), req.memoryTypeBits);
  if (memoryType == UINT32_MAX) {
    ++g_stats.failedAllocations;
    Destroy();
    return false;
  }
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = memoryType;
  r = fnAllocateMemory(m_device, &alloc, nullptr, &m_memory);
  if (r != VK_SUCCESS) {
    Log("allocateMemory (buffer): %s", ResultName(r));
    ++g_stats.failedAllocations;
    Destroy();
    return false;
  }
  r = fnBindBufferMemory(m_device, m_buffer, m_memory, 0);
  if (r != VK_SUCCESS) {
    Log("bindBufferMemory: %s", ResultName(r));
    ++g_stats.failedAllocations;
    Destroy();
    return false;
  }
  g_stats.mappedBytes += m_size;
  return true;
}

void* VkGpuBuffer::Map(uint32_t offset, uint32_t length) {
  if (!Valid()) return nullptr;
  if (!m_mapped) {
    VkResult r = fnMapMemory(m_device, m_memory, 0, VK_WHOLE_SIZE, 0, &m_data);
    if (r != VK_SUCCESS) {
      Log("mapMemory (buffer): %s", ResultName(r));
      return nullptr;
    }
    m_mapped = true;
  }
  if (offset >= m_size) return nullptr;
  if (!length || offset + length > m_size) length = m_size - offset;
  return static_cast<unsigned char*>(m_data) + offset;
}

void VkGpuBuffer::Unlock(uint64_t dirtyBytes) {
  if (!m_mapped) return;
  // N2 allocations are HOST_COHERENT, so no vkFlushMappedMemoryRanges is
  // required. Flushing the whole allocation on every unlock caused visible
  // present-time hitches during the smoke run.
  if (dirtyBytes) {
    g_stats.uploadBytes += dirtyBytes;
    ++g_stats.uploadCalls;
  }
}

VkTextureResource::VkTextureResource(VkBackend* backend, uint32_t width,
                                     uint32_t height, uint32_t levels,
                                     uint32_t faces, D3DFORMAT format)
    : m_backend(backend),
      m_width(Max(1, width)),
      m_height(Max(1, height)),
      m_levels(Max(1, levels)),
      m_faces(Max(1, faces)),
      m_format(MapD3DFormat(format)) {
  // Cap the level count to what the dimensions can actually express. The game
  // frequently asks for 0 (= full chain), which would otherwise allocate many
  // unnecessary 1x1 images.
  while (m_levels > 1 && (m_width >> (m_levels - 1)) == 0 &&
         (m_height >> (m_levels - 1)) == 0) {
    --m_levels;
  }
  m_levels = std::min<uint32_t>(m_levels, 14);

  if (m_format == VK_FORMAT_UNDEFINED) {
    ++g_stats.unsupportedFormats;
    Log("texture format %u not host-visible; CPU fallback",
        static_cast<unsigned>(format));
    return;
  }

  m_images.resize(static_cast<size_t>(m_faces) * m_levels);
  for (uint32_t face = 0; face < m_faces; ++face) {
    for (uint32_t level = 0; level < m_levels; ++level) {
      uint32_t w = Max(1, m_width >> level);
      uint32_t h = Max(1, m_height >> level);
      auto image = std::make_unique<VkGpuImage>();
      if (!image->Create(m_backend, m_format, w, h)) {
        Log("texture level %u face %u allocation failed", level, face);
        break;
      }
      m_images[Index(face, level)] = std::move(image);
    }
  }
}

size_t VkTextureResource::Index(uint32_t face, uint32_t level) const {
  return static_cast<size_t>(face) * m_levels + std::min(level, m_levels - 1);
}

VkImageView VkTextureResource::LevelView(uint32_t face, uint32_t level) const {
  if (m_images.empty()) return VK_NULL_HANDLE;
  const auto& image = m_images[Index(face, level)];
  return image ? image->View() : VK_NULL_HANDLE;
}

VkImage VkTextureResource::LevelImage(uint32_t face, uint32_t level) const {
  if (m_images.empty()) return VK_NULL_HANDLE;
  const auto& image = m_images[Index(face, level)];
  return image ? image->Image() : VK_NULL_HANDLE;
}

HRESULT VkTextureResource::LockRect(uint32_t face, uint32_t level,
                                    D3DLOCKED_RECT* locked, const RECT* rect,
                                    DWORD flags) {
  (void)flags;
  if (!locked) return D3DERR_INVALIDCALL;
  if (m_images.empty()) return D3DERR_INVALIDCALL;  // CPU fallback handled by caller
  const auto& image = m_images[Index(face, level)];
  if (!image) return D3DERR_INVALIDCALL;
  void* base = image->Map();
  if (!base) return D3DERR_INVALIDCALL;

  uint32_t w = Max(1, m_width >> level);
  uint32_t bytesPerPixel = (m_format == VK_FORMAT_R5G6B5_UNORM_PACK16 ||
                            m_format == VK_FORMAT_R5G5B5A1_UNORM_PACK16)
                               ? 2u
                               : 4u;
  if (rect) {
    LONG x = std::max<LONG>(0, rect->left);
    LONG y = std::max<LONG>(0, rect->top);
    if (x >= static_cast<LONG>(w)) x = 0;
    if (y >= static_cast<LONG>(image->Height())) y = 0;
    locked->pBits = static_cast<unsigned char*>(base) +
                    static_cast<size_t>(y) * static_cast<size_t>(image->Pitch()) +
                    static_cast<size_t>(x) * bytesPerPixel;
  } else {
    locked->pBits = base;
  }
  locked->Pitch = static_cast<INT>(image->Pitch());
  return D3D_OK;
}

HRESULT VkTextureResource::UnlockRect(uint32_t face, uint32_t level) {
  if (m_images.empty()) return D3D_OK;
  const auto& image = m_images[Index(face, level)];
  if (!image) return D3D_OK;
  uint32_t w = Max(1, m_width >> level);
  uint32_t h = Max(1, m_height >> level);
  uint64_t bytes = static_cast<uint64_t>(w) * h *
                   (m_format == VK_FORMAT_R5G6B5_UNORM_PACK16 ? 2u : 4u);
  image->Unmap(bytes);
  return D3D_OK;
}

}  // namespace nvk
