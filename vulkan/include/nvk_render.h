#pragma once

#include <windows.h>

#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include "vk_loader.h"
#include "vk_resource.h"

namespace nvk {

class VkBackend;

// One draw call captured by the D3D8 device and replayed into the Vulkan
// command buffer at present time. All values are snapshots: command buffers
// are recorded after the game has finished filling the scene.
struct NvkDrawDesc {
  VkBuffer vertexBuffer = VK_NULL_HANDLE;
  uint32_t vertexOffset = 0;  // bytes into vertexBuffer
  uint32_t firstVertex = 0;
  uint32_t vertexCount = 0;
  VkBuffer indexBuffer = VK_NULL_HANDLE;
  uint32_t indexOffset = 0;  // bytes into indexBuffer
  uint32_t indexCount = 0;
  uint32_t firstIndex = 0;
  int32_t baseVertex = 0;
  VkIndexType indexType = VK_INDEX_TYPE_UINT16;
  VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  uint32_t fvf = 0;
  uint32_t stride = 0;
  VkImageView texture = VK_NULL_HANDLE;
  VkImage textureImage = VK_NULL_HANDLE;
  float inverseExtent[4] = {2.0f, -2.0f, 0.0f, 1.0f};
  float inverseOffset[4] = {-1.0f, 1.0f, 0.0f, 0.0f};
  uint32_t colorOp = 4;     // D3DTOP_MODULATE
  uint32_t colorArg1 = 2;   // D3DTA_TEXTURE
  uint32_t colorArg2 = 1;   // D3DTA_CURRENT
  uint32_t alphaOp = 2;     // D3DTOP_SELECTARG1
  uint32_t alphaArg1 = 2;   // D3DTA_TEXTURE
  uint32_t alphaArg2 = 2;
  uint32_t alphaTest = 0;
  uint32_t magFilter = 1;   // D3DTEXF_POINT
  uint32_t minFilter = 1;
  uint32_t addressU = 1;    // D3DTADDRESS_WRAP
  uint32_t addressV = 1;
  uint32_t blendEnable = 0;
  uint32_t srcBlend = 1;    // D3DBLEND_ZERO
  uint32_t destBlend = 0;
  uint32_t cullMode = 1;    // D3DCULL_NONE
  uint32_t depthTest = 1;
  uint32_t depthCompare = 4;  // D3DZFUNC_LESSEQUAL
  uint32_t depthWrite = 1;
};

// Minimal fixed-function Vulkan renderer. It owns the render pass, framebuffer
// set, pipeline cache, sampler cache and descriptor sets. Synchronization and
// command buffers stay in VkBackend.
class NvkRenderer final {
 public:
  explicit NvkRenderer(VkBackend* backend);
  ~NvkRenderer();

  bool Init();
  void Shutdown();
  bool SwapchainChanged();

  bool BeginRenderPass(VkCommandBuffer cb, uint32_t imageIndex,
                       const float clear[4], float depth);
  bool Draw(VkCommandBuffer cb, const NvkDrawDesc& desc);
  void EndRenderPass(VkCommandBuffer cb);

  bool Ready() const { return m_ready; }
  uint64_t DrawnVertices() const { return m_drawnVertices; }
  uint64_t DrawCalls() const { return m_drawCalls; }
  uint64_t IndexedDraws() const { return m_indexedDraws; }
  uint64_t SkippedDraws() const { return m_skippedDraws; }

 private:
  struct PipelineKey {
    uint32_t topology;
    uint32_t attributes;
    uint32_t cull;
    uint32_t depthTest;
    uint32_t compare;
    uint32_t depthWrite;
    uint32_t blendEnable;
    uint32_t srcBlend;
    uint32_t destBlend;
    bool operator<(const PipelineKey& o) const {
      if (topology != o.topology) return topology < o.topology;
      if (attributes != o.attributes) return attributes < o.attributes;
      if (cull != o.cull) return cull < o.cull;
      if (depthTest != o.depthTest) return depthTest < o.depthTest;
      if (compare != o.compare) return compare < o.compare;
      if (depthWrite != o.depthWrite) return depthWrite < o.depthWrite;
      if (blendEnable != o.blendEnable) return blendEnable < o.blendEnable;
      if (srcBlend != o.srcBlend) return srcBlend < o.srcBlend;
      return destBlend < o.destBlend;
    }
  };

  struct SkipKey {
    uint32_t fvf;
    uint32_t stride;
    uint32_t topology;
    bool operator<(const SkipKey& o) const {
      if (fvf != o.fvf) return fvf < o.fvf;
      if (stride != o.stride) return stride < o.stride;
      return topology < o.topology;
    }
  };

  struct SamplerKey {
    uint32_t mag;
    uint32_t min;
    uint32_t addressU;
    uint32_t addressV;
    bool operator<(const SamplerKey& o) const {
      if (mag != o.mag) return mag < o.mag;
      if (min != o.min) return min < o.min;
      if (addressU != o.addressU) return addressU < o.addressU;
      return addressV < o.addressV;
    }
  };

  using DescriptorKey = std::pair<VkImageView, SamplerKey>;

  bool CreateRenderPass();
  bool CreateShaders();
  bool CreateDescriptors();
  bool CreateDepthBuffer();
  bool CreateFramebuffers();
  void DestroyFramebuffers();
  VkPipeline GetPipeline(const NvkDrawDesc& desc);
  VkSampler GetSampler(const NvkDrawDesc& desc);
  VkDescriptorSet GetDescriptor(VkImageView view, VkSampler sampler,
                                const SamplerKey& key);
  void ClearFrameState();

  VkBackend* m_backend = nullptr;
  bool m_ready = false;

  VkRenderPass m_renderPass = VK_NULL_HANDLE;
  VkShaderModule m_vertexModule = VK_NULL_HANDLE;
  VkShaderModule m_fragmentModule = VK_NULL_HANDLE;
  VkDescriptorSetLayout m_descriptorLayout = VK_NULL_HANDLE;
  VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
  VkDescriptorPool m_descriptorPool = VK_NULL_HANDLE;
  VkFormat m_depthFormat = VK_FORMAT_UNDEFINED;
  VkImage m_depthImage = VK_NULL_HANDLE;
  VkDeviceMemory m_depthMemory = VK_NULL_HANDLE;
  VkImageView m_depthView = VK_NULL_HANDLE;
  std::vector<VkImageView> m_colorViews;
  std::vector<VkFramebuffer> m_framebuffers;
  std::map<PipelineKey, VkPipeline> m_pipelines;
  std::map<SkipKey, uint64_t> m_skipReasons;
  std::map<SamplerKey, VkSampler> m_samplers;
  std::map<DescriptorKey, VkDescriptorSet> m_descriptors;
  std::unique_ptr<VkGpuImage> m_whiteImage;
  VkImageView m_whiteView = VK_NULL_HANDLE;
  VkSampler m_defaultSampler = VK_NULL_HANDLE;
  std::vector<VkImage> m_barrieredImages;
  uint64_t m_drawnVertices = 0;
  uint64_t m_drawCalls = 0;
  uint64_t m_indexedDraws = 0;
  uint64_t m_skippedDraws = 0;
};

}  // namespace nvk
