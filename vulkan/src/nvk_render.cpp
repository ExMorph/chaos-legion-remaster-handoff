#include "nvk_render.h"

#include <algorithm>
#include <cstring>

#include "nvk_log.h"
#include "nvk_shaders.h"
#include "vk_device.h"

namespace nvk {

namespace {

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

uint32_t FindMemoryType(VkPhysicalDevice physical, uint32_t typeBits,
                        VkMemoryPropertyFlags wanted) {
  VkPhysicalDeviceMemoryProperties props{};
  fnGetPhysicalDeviceMemoryProperties(physical, &props);
  for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
    if (!(typeBits & (1u << i))) continue;
    if ((props.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
  }
  return UINT32_MAX;
}

VkBlendFactor MapBlend(uint32_t d3d) {
  switch (d3d) {
    case 1:
      return VK_BLEND_FACTOR_ZERO;
    case 2:
      return VK_BLEND_FACTOR_ONE;
    case 3:
      return VK_BLEND_FACTOR_SRC_COLOR;
    case 4:
      return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 5:
      return VK_BLEND_FACTOR_SRC_ALPHA;
    case 6:
      return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 7:
      return VK_BLEND_FACTOR_DST_COLOR;
    case 8:
      return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case 9:
      return VK_BLEND_FACTOR_DST_ALPHA;
    case 10:
      return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case 11:
      return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    default:
      return VK_BLEND_FACTOR_ZERO;
  }
}

VkCompareOp MapCompare(uint32_t d3d) {
  switch (d3d) {
    case 1:
      return VK_COMPARE_OP_NEVER;
    case 2:
      return VK_COMPARE_OP_LESS;
    case 3:
      return VK_COMPARE_OP_EQUAL;
    case 4:
      return VK_COMPARE_OP_LESS_OR_EQUAL;
    case 5:
      return VK_COMPARE_OP_GREATER;
    case 6:
      return VK_COMPARE_OP_NOT_EQUAL;
    case 7:
      return VK_COMPARE_OP_GREATER_OR_EQUAL;
    default:
      return VK_COMPARE_OP_ALWAYS;
  }
}

VkCullModeFlags MapCull(uint32_t d3d) {
  if (d3d == 1) return VK_CULL_MODE_NONE;    // D3DCULL_NONE
  if (d3d == 2) return VK_CULL_MODE_FRONT_BIT;  // D3DCULL_CW
  return VK_CULL_MODE_BACK_BIT;              // D3DCULL_CCW
}

VkFilter MapFilter(uint32_t d3d) {
  return d3d >= 2 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
}

VkSamplerAddressMode MapAddress(uint32_t d3d) {
  switch (d3d) {
    case 2:
      return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case 3:
      return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case 4:
      return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    case 5:
      return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
    default:
      return VK_SAMPLER_ADDRESS_MODE_REPEAT;
  }
}

// 0 = XYZRHW|DIFFUSE|SPECULAR|TEX1 (0x1c4, stride 32)
// 1 = XYZRHW|DIFFUSE|TEX1          (0x144, stride 28)
uint32_t AttributeLayout(const NvkDrawDesc& desc) {
  if (desc.fvf == 0x1c4 && desc.stride >= 32) return 0;
  if ((desc.fvf == 0x144 || desc.fvf == 0x1c4) && desc.stride >= 28) return 1;
  return UINT32_MAX;
}

uint32_t VertexStride(uint32_t layout) { return layout == 0 ? 32u : 28u; }

struct PushConstants {
  float inverseExtent[4];
  float inverseOffset[4];
  uint32_t ops[4];
  uint32_t args[4];
};

}  // namespace

NvkRenderer::NvkRenderer(VkBackend* backend) : m_backend(backend) {}

NvkRenderer::~NvkRenderer() { Shutdown(); }

bool NvkRenderer::CreateRenderPass() {
  VkAttachmentDescription color{};
  color.format = m_backend->Format();
  color.samples = VK_SAMPLE_COUNT_1_BIT;
  color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  color.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

  VkAttachmentDescription depth{};
  depth.format = m_depthFormat;
  depth.samples = VK_SAMPLE_COUNT_1_BIT;
  depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  depth.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  depth.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  depth.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  depth.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

  VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkAttachmentReference depthRef{1,
                                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
  VkSubpassDescription sub{};
  sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  sub.colorAttachmentCount = 1;
  sub.pColorAttachments = &colorRef;
  sub.pDepthStencilAttachment = &depthRef;

  VkSubpassDependency dep{};
  dep.srcSubpass = VK_SUBPASS_EXTERNAL;
  dep.dstSubpass = 0;
  dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                     VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
  dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                     VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
  dep.srcAccessMask = 0;
  dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                      VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

  VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  info.attachmentCount = 2;
  VkAttachmentDescription attachments[] = {color, depth};
  info.pAttachments = attachments;
  info.subpassCount = 1;
  info.pSubpasses = &sub;
  info.dependencyCount = 1;
  info.pDependencies = &dep;

  VkResult r = fnCreateRenderPass(m_backend->Device(), &info, nullptr,
                                  &m_renderPass);
  if (r != VK_SUCCESS) {
    Log("CreateRenderPass: %s", ResultName(r));
    return false;
  }
  return true;
}

bool NvkRenderer::CreateShaders() {
  VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  info.codeSize = sizeof(nvk_ff_vert_spv);
  info.pCode = nvk_ff_vert_spv;
  VkResult r = fnCreateShaderModule(m_backend->Device(), &info, nullptr,
                                    &m_vertexModule);
  if (r != VK_SUCCESS) {
    Log("CreateShaderModule(vert): %s", ResultName(r));
    return false;
  }
  info.codeSize = sizeof(nvk_ff_frag_spv);
  info.pCode = nvk_ff_frag_spv;
  r = fnCreateShaderModule(m_backend->Device(), &info, nullptr,
                           &m_fragmentModule);
  if (r != VK_SUCCESS) {
    Log("CreateShaderModule(frag): %s", ResultName(r));
    return false;
  }
  return true;
}

bool NvkRenderer::CreateDescriptors() {
  VkDescriptorSetLayoutBinding binding{};
  binding.binding = 0;
  binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  binding.descriptorCount = 1;
  binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  VkDescriptorSetLayoutCreateInfo layoutInfo{
      VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  layoutInfo.bindingCount = 1;
  layoutInfo.pBindings = &binding;
  VkResult r = fnCreateDescriptorSetLayout(m_backend->Device(), &layoutInfo,
                                           nullptr, &m_descriptorLayout);
  if (r != VK_SUCCESS) {
    Log("CreateDescriptorSetLayout: %s", ResultName(r));
    return false;
  }

  VkPushConstantRange range{};
  range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  range.offset = 0;
  range.size = sizeof(PushConstants);
  VkPipelineLayoutCreateInfo pipelineLayout{
      VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pipelineLayout.setLayoutCount = 1;
  pipelineLayout.pSetLayouts = &m_descriptorLayout;
  pipelineLayout.pushConstantRangeCount = 1;
  pipelineLayout.pPushConstantRanges = &range;
  r = fnCreatePipelineLayout(m_backend->Device(), &pipelineLayout, nullptr,
                             &m_pipelineLayout);
  if (r != VK_SUCCESS) {
    Log("CreatePipelineLayout: %s", ResultName(r));
    return false;
  }

  VkDescriptorPoolSize poolSize{};
  poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  poolSize.descriptorCount = 1024;
  VkDescriptorPoolCreateInfo poolInfo{
      VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  poolInfo.maxSets = 1024;
  poolInfo.poolSizeCount = 1;
  poolInfo.pPoolSizes = &poolSize;
  r = fnCreateDescriptorPool(m_backend->Device(), &poolInfo, nullptr,
                             &m_descriptorPool);
  if (r != VK_SUCCESS) {
    Log("CreateDescriptorPool: %s", ResultName(r));
    return false;
  }

  m_whiteImage = std::make_unique<VkGpuImage>();
  if (!m_whiteImage->Create(m_backend, VK_FORMAT_B8G8R8A8_UNORM, 1, 1)) {
    Log("white fallback texture allocation failed");
    return false;
  }
  void* bits = m_whiteImage->Map();
  if (bits) {
    uint32_t white = 0xffffffffu;
    std::memcpy(bits, &white, sizeof(white));
    m_whiteImage->Unmap(sizeof(white));
  }
  m_whiteView = m_whiteImage->View();
  return true;
}

bool NvkRenderer::CreateDepthBuffer() {
  struct Candidate {
    VkFormat format;
    VkImageAspectFlags aspect;
  };
  const Candidate candidates[] = {
      {VK_FORMAT_D16_UNORM, VK_IMAGE_ASPECT_DEPTH_BIT},
      {VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT},
      {VK_FORMAT_D24_UNORM_S8_UINT,
       VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT},
  };
  for (const Candidate& c : candidates) {
    VkFormatProperties props{};
    fnGetPhysicalDeviceFormatProperties(m_backend->Physical(), c.format,
                                        &props);
    if (props.optimalTilingFeatures &
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
      m_depthFormat = c.format;
      break;
    }
  }
  if (m_depthFormat == VK_FORMAT_UNDEFINED) {
    Log("no depth-stencil format supported");
    return false;
  }

  VkExtent2D extent = m_backend->Extent();
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = m_depthFormat;
  info.extent = {extent.width, extent.height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VkResult r = fnCreateImage(m_backend->Device(), &info, nullptr,
                             &m_depthImage);
  if (r != VK_SUCCESS) {
    Log("CreateImage(depth): %s", ResultName(r));
    return false;
  }
  VkMemoryRequirements req{};
  fnGetImageMemoryRequirements(m_backend->Device(), m_depthImage, &req);
  uint32_t memoryType = FindMemoryType(m_backend->Physical(), req.memoryTypeBits,
                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (memoryType == UINT32_MAX) {
    memoryType = FindMemoryType(m_backend->Physical(), req.memoryTypeBits, 0);
  }
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = memoryType;
  r = fnAllocateMemory(m_backend->Device(), &alloc, nullptr, &m_depthMemory);
  if (r != VK_SUCCESS) {
    Log("AllocateMemory(depth): %s", ResultName(r));
    return false;
  }
  r = fnBindImageMemory(m_backend->Device(), m_depthImage, m_depthMemory, 0);
  if (r != VK_SUCCESS) {
    Log("BindImageMemory(depth): %s", ResultName(r));
    return false;
  }

  VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  viewInfo.image = m_depthImage;
  viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
  viewInfo.format = m_depthFormat;
  viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
  if (m_depthFormat == VK_FORMAT_D24_UNORM_S8_UINT) {
    viewInfo.subresourceRange.aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
  }
  viewInfo.subresourceRange.levelCount = 1;
  viewInfo.subresourceRange.layerCount = 1;
  r = fnCreateImageView(m_backend->Device(), &viewInfo, nullptr, &m_depthView);
  if (r != VK_SUCCESS) {
    Log("CreateImageView(depth): %s", ResultName(r));
    return false;
  }
  return true;
}

bool NvkRenderer::CreateFramebuffers() {
  DestroyFramebuffers();
  const std::vector<VkImage>& images = m_backend->Images();
  m_colorViews.resize(images.size());
  m_framebuffers.resize(images.size());
  for (size_t i = 0; i < images.size(); ++i) {
    VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    viewInfo.image = images[i];
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = m_backend->Format();
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkResult r = fnCreateImageView(m_backend->Device(), &viewInfo, nullptr,
                                   &m_colorViews[i]);
    if (r != VK_SUCCESS) {
      Log("CreateImageView(swapchain %zu): %s", i, ResultName(r));
      return false;
    }
    VkImageView attachments[] = {m_colorViews[i], m_depthView};
    VkFramebufferCreateInfo fbInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fbInfo.renderPass = m_renderPass;
    fbInfo.attachmentCount = 2;
    fbInfo.pAttachments = attachments;
    VkExtent2D extent = m_backend->Extent();
    fbInfo.width = extent.width;
    fbInfo.height = extent.height;
    fbInfo.layers = 1;
    r = fnCreateFramebuffer(m_backend->Device(), &fbInfo, nullptr,
                            &m_framebuffers[i]);
    if (r != VK_SUCCESS) {
      Log("CreateFramebuffer(%zu): %s", i, ResultName(r));
      return false;
    }
  }
  return true;
}

void NvkRenderer::DestroyFramebuffers() {
  for (VkFramebuffer fb : m_framebuffers) {
    if (fb != VK_NULL_HANDLE) fnDestroyFramebuffer(m_backend->Device(), fb, nullptr);
  }
  m_framebuffers.clear();
  for (VkImageView view : m_colorViews) {
    if (view != VK_NULL_HANDLE) fnDestroyImageView(m_backend->Device(), view, nullptr);
  }
  m_colorViews.clear();
}

bool NvkRenderer::Init() {
  if (!m_backend || !m_backend->Initialized()) return false;
  if (!CreateRenderPass()) return false;
  if (!CreateShaders()) return false;
  if (!CreateDescriptors()) return false;
  if (!CreateDepthBuffer()) return false;
  if (!CreateFramebuffers()) return false;
  m_ready = true;
  VkExtent2D extent = m_backend->Extent();
  Log("N3 renderer: %ux%u depth=%d push=%u bytes", extent.width, extent.height,
      static_cast<int>(m_depthFormat), static_cast<unsigned>(sizeof(PushConstants)));
  return true;
}

bool NvkRenderer::SwapchainChanged() {
  if (!m_renderPass || !m_depthView) return false;
  return CreateFramebuffers();
}

void NvkRenderer::ClearFrameState() { m_barrieredImages.clear(); }

bool NvkRenderer::BeginRenderPass(VkCommandBuffer cb, uint32_t imageIndex,
                                  const float clear[4], float depth) {
  if (!m_ready || imageIndex >= m_framebuffers.size()) return false;
  VkClearValue clears[2]{};
  clears[0].color.float32[0] = clear[0];
  clears[0].color.float32[1] = clear[1];
  clears[0].color.float32[2] = clear[2];
  clears[0].color.float32[3] = clear[3];
  clears[1].depthStencil.depth = depth;

  VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  info.renderPass = m_renderPass;
  info.framebuffer = m_framebuffers[imageIndex];
  VkExtent2D extent = m_backend->Extent();
  info.renderArea = {{0, 0}, extent};
  info.clearValueCount = 2;
  info.pClearValues = clears;
  fnCmdBeginRenderPass(cb, &info, VK_SUBPASS_CONTENTS_INLINE);

  VkViewport viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                      static_cast<float>(extent.height), 0.0f, 1.0f};
  VkRect2D scissor{{0, 0}, extent};
  fnCmdSetViewport(cb, 0, 1, &viewport);
  fnCmdSetScissor(cb, 0, 1, &scissor);
  ClearFrameState();
  return true;
}

VkPipeline NvkRenderer::GetPipeline(const NvkDrawDesc& desc) {
  const uint32_t layout = AttributeLayout(desc);
  if (layout == UINT32_MAX) {
    ++m_skipReasons[SkipKey{desc.fvf, desc.stride,
                            static_cast<uint32_t>(desc.topology)}];
    return VK_NULL_HANDLE;
  }
  PipelineKey key{static_cast<uint32_t>(desc.topology), layout,
                  desc.cullMode, desc.depthTest, desc.depthCompare,
                  desc.depthWrite, desc.blendEnable, desc.srcBlend,
                  desc.destBlend};
  auto found = m_pipelines.find(key);
  if (found != m_pipelines.end()) return found->second;

  VkVertexInputBindingDescription binding{};
  binding.binding = 0;
  binding.stride = VertexStride(layout);
  binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
  VkVertexInputAttributeDescription attrs[3]{};
  attrs[0] = {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
  attrs[1] = {1, 0, VK_FORMAT_B8G8R8A8_UNORM, 16};
  attrs[2] = {3, 0, VK_FORMAT_R32G32_SFLOAT, layout == 0 ? 24u : 20u};
  VkPipelineVertexInputStateCreateInfo vertexInput{
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  vertexInput.vertexBindingDescriptionCount = 1;
  vertexInput.pVertexBindingDescriptions = &binding;
  vertexInput.vertexAttributeDescriptionCount = 3;
  vertexInput.pVertexAttributeDescriptions = attrs;

  VkPipelineInputAssemblyStateCreateInfo inputAssembly{
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  inputAssembly.topology = desc.topology;
  inputAssembly.primitiveRestartEnable = VK_FALSE;

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = m_vertexModule;
  stages[0].pName = "main";
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = m_fragmentModule;
  stages[1].pName = "main";

  VkPipelineRasterizationStateCreateInfo raster{
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.depthClampEnable = VK_FALSE;
  raster.rasterizerDiscardEnable = VK_FALSE;
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = MapCull(desc.cullMode);
  raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
  raster.lineWidth = 1.0f;

  VkPipelineMultisampleStateCreateInfo multisample{
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

  VkPipelineDepthStencilStateCreateInfo depth{
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  depth.depthTestEnable = desc.depthTest ? VK_TRUE : VK_FALSE;
  depth.depthWriteEnable = desc.depthWrite && desc.depthTest ? VK_TRUE : VK_FALSE;
  depth.depthCompareOp = MapCompare(desc.depthCompare);

  VkPipelineColorBlendAttachmentState colorAttachment{};
  colorAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT |
                                   VK_COLOR_COMPONENT_G_BIT |
                                   VK_COLOR_COMPONENT_B_BIT |
                                   VK_COLOR_COMPONENT_A_BIT;
  colorAttachment.blendEnable = desc.blendEnable ? VK_TRUE : VK_FALSE;
  colorAttachment.srcColorBlendFactor = MapBlend(desc.srcBlend);
  colorAttachment.dstColorBlendFactor = MapBlend(desc.destBlend);
  colorAttachment.colorBlendOp = VK_BLEND_OP_ADD;
  colorAttachment.srcAlphaBlendFactor = MapBlend(desc.srcBlend);
  colorAttachment.dstAlphaBlendFactor = MapBlend(desc.destBlend);
  colorAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
  VkPipelineColorBlendStateCreateInfo blend{
      VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 1;
  blend.pAttachments = &colorAttachment;

  VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                    VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic{
      VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = 2;
  dynamic.pDynamicStates = dynamicStates;

  VkGraphicsPipelineCreateInfo info{
      VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  info.stageCount = 2;
  info.pStages = stages;
  info.pVertexInputState = &vertexInput;
  info.pInputAssemblyState = &inputAssembly;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &multisample;
  info.pDepthStencilState = &depth;
  info.pColorBlendState = &blend;
  info.pDynamicState = &dynamic;
  info.layout = m_pipelineLayout;
  info.renderPass = m_renderPass;
  info.subpass = 0;

  VkPipeline pipeline = VK_NULL_HANDLE;
  VkResult r = fnCreateGraphicsPipelines(m_backend->Device(), VK_NULL_HANDLE, 1,
                                         &info, nullptr, &pipeline);
  if (r != VK_SUCCESS) {
    Log("CreateGraphicsPipelines: %s", ResultName(r));
    return VK_NULL_HANDLE;
  }
  m_pipelines[key] = pipeline;
  return pipeline;
}

VkSampler NvkRenderer::GetSampler(const NvkDrawDesc& desc) {
  SamplerKey key{static_cast<uint32_t>(MapFilter(desc.magFilter)),
                 static_cast<uint32_t>(MapFilter(desc.minFilter)),
                 static_cast<uint32_t>(MapAddress(desc.addressU)),
                 static_cast<uint32_t>(MapAddress(desc.addressV))};
  auto found = m_samplers.find(key);
  if (found != m_samplers.end()) return found->second;

  VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  info.magFilter = static_cast<VkFilter>(key.mag);
  info.minFilter = static_cast<VkFilter>(key.min);
  info.addressModeU = static_cast<VkSamplerAddressMode>(key.addressU);
  info.addressModeV = static_cast<VkSamplerAddressMode>(key.addressV);
  info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  info.minLod = 0.0f;
  info.maxLod = 0.0f;
  VkSampler sampler = VK_NULL_HANDLE;
  VkResult r = fnCreateSampler(m_backend->Device(), &info, nullptr, &sampler);
  if (r != VK_SUCCESS) {
    Log("CreateSampler: %s", ResultName(r));
    return VK_NULL_HANDLE;
  }
  m_samplers[key] = sampler;
  return sampler;
}

VkDescriptorSet NvkRenderer::GetDescriptor(VkImageView view, VkSampler sampler,
                                           const SamplerKey& key) {
  DescriptorKey descriptorKey{view, key};
  auto found = m_descriptors.find(descriptorKey);
  if (found != m_descriptors.end()) return found->second;

  VkDescriptorSetAllocateInfo alloc{
      VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  alloc.descriptorPool = m_descriptorPool;
  alloc.pSetLayouts = &m_descriptorLayout;
  alloc.descriptorSetCount = 1;
  VkDescriptorSet set = VK_NULL_HANDLE;
  VkResult r = fnAllocateDescriptorSets(m_backend->Device(), &alloc, &set);
  if (r != VK_SUCCESS) {
    Log("AllocateDescriptorSets: %s", ResultName(r));
    return VK_NULL_HANDLE;
  }
  VkDescriptorImageInfo imageInfo{};
  imageInfo.sampler = sampler;
  imageInfo.imageView = view;
  imageInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
  VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  write.dstSet = set;
  write.dstBinding = 0;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &imageInfo;
  fnUpdateDescriptorSets(m_backend->Device(), 1, &write, 0, nullptr);
  m_descriptors[descriptorKey] = set;
  return set;
}

bool NvkRenderer::Draw(VkCommandBuffer cb, const NvkDrawDesc& desc) {
  if (!m_ready || desc.vertexCount == 0) return false;
  VkPipeline pipeline = GetPipeline(desc);
  if (pipeline == VK_NULL_HANDLE) {
    ++m_skippedDraws;
    return false;
  }

  VkSampler sampler = GetSampler(desc);
  if (sampler == VK_NULL_HANDLE) return false;
  const SamplerKey samplerKey{static_cast<uint32_t>(MapFilter(desc.magFilter)),
                              static_cast<uint32_t>(MapFilter(desc.minFilter)),
                              static_cast<uint32_t>(MapAddress(desc.addressU)),
                              static_cast<uint32_t>(MapAddress(desc.addressV))};
  VkImageView view = desc.texture != VK_NULL_HANDLE ? desc.texture : m_whiteView;
  VkDescriptorSet set = GetDescriptor(view, sampler, samplerKey);
  if (set == VK_NULL_HANDLE) return false;

  if (desc.textureImage != VK_NULL_HANDLE &&
      std::find(m_barrieredImages.begin(), m_barrieredImages.end(),
                desc.textureImage) == m_barrieredImages.end()) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.image = desc.textureImage;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fnCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_HOST_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &barrier);
    m_barrieredImages.push_back(desc.textureImage);
  }

  PushConstants pc{};
  std::memcpy(pc.inverseExtent, desc.inverseExtent, sizeof(pc.inverseExtent));
  std::memcpy(pc.inverseOffset, desc.inverseOffset, sizeof(pc.inverseOffset));
  pc.ops[0] = desc.colorOp;
  pc.ops[1] = desc.colorArg1;
  pc.ops[2] = desc.colorArg2;
  pc.ops[3] = desc.alphaOp;
  pc.args[0] = desc.alphaArg1;
  pc.args[1] = desc.alphaArg2;
  pc.args[2] = desc.alphaTest;
  fnCmdPushConstants(cb, m_pipelineLayout,
                     VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, sizeof(pc), &pc);

  fnCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  fnCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout,
                          0, 1, &set, 0, nullptr);
  VkDeviceSize vertexOffset = desc.vertexOffset;
  fnCmdBindVertexBuffers(cb, 0, 1, &desc.vertexBuffer, &vertexOffset);
  if (desc.indexBuffer != VK_NULL_HANDLE && desc.indexCount != 0) {
    VkDeviceSize indexOffset = desc.indexOffset;
    fnCmdBindIndexBuffer(cb, desc.indexBuffer, indexOffset, desc.indexType);
    fnCmdDrawIndexed(cb, desc.indexCount, 1, desc.firstIndex,
                     desc.baseVertex, 0);
    ++m_indexedDraws;
    m_drawnVertices += desc.indexCount;
  } else {
    fnCmdDraw(cb, desc.vertexCount, 1, desc.firstVertex, 0);
    m_drawnVertices += desc.vertexCount;
  }
  ++m_drawCalls;
  return true;
}

void NvkRenderer::EndRenderPass(VkCommandBuffer cb) {
  if (m_ready) fnCmdEndRenderPass(cb);
}

void NvkRenderer::Shutdown() {
  if (!m_backend || !m_backend->Initialized()) return;
  VkDevice device = m_backend->Device();
  for (auto& entry : m_pipelines) {
    fnDestroyPipeline(device, entry.second, nullptr);
  }
  m_pipelines.clear();
  for (auto& entry : m_samplers) {
    fnDestroySampler(device, entry.second, nullptr);
  }
  m_samplers.clear();
  m_descriptors.clear();
  if (m_descriptorPool != VK_NULL_HANDLE) {
    fnDestroyDescriptorPool(device, m_descriptorPool, nullptr);
    m_descriptorPool = VK_NULL_HANDLE;
  }
  if (m_whiteImage) {
    m_whiteImage.reset();
  }
  DestroyFramebuffers();
  if (m_depthView != VK_NULL_HANDLE) {
    fnDestroyImageView(device, m_depthView, nullptr);
    m_depthView = VK_NULL_HANDLE;
  }
  if (m_depthImage != VK_NULL_HANDLE) {
    fnDestroyImage(device, m_depthImage, nullptr);
    m_depthImage = VK_NULL_HANDLE;
  }
  if (m_depthMemory != VK_NULL_HANDLE) {
    fnFreeMemory(device, m_depthMemory, nullptr);
    m_depthMemory = VK_NULL_HANDLE;
  }
  if (m_pipelineLayout != VK_NULL_HANDLE) {
    fnDestroyPipelineLayout(device, m_pipelineLayout, nullptr);
    m_pipelineLayout = VK_NULL_HANDLE;
  }
  if (m_descriptorLayout != VK_NULL_HANDLE) {
    fnDestroyDescriptorSetLayout(device, m_descriptorLayout, nullptr);
    m_descriptorLayout = VK_NULL_HANDLE;
  }
  if (m_vertexModule != VK_NULL_HANDLE) {
    fnDestroyShaderModule(device, m_vertexModule, nullptr);
    m_vertexModule = VK_NULL_HANDLE;
  }
  if (m_fragmentModule != VK_NULL_HANDLE) {
    fnDestroyShaderModule(device, m_fragmentModule, nullptr);
    m_fragmentModule = VK_NULL_HANDLE;
  }
  if (m_renderPass != VK_NULL_HANDLE) {
    fnDestroyRenderPass(device, m_renderPass, nullptr);
    m_renderPass = VK_NULL_HANDLE;
  }
  m_ready = false;
  Log("N3 renderer shutdown: draws=%llu indexed=%llu vertices=%llu skipped=%llu pipelines=%zu",
      static_cast<unsigned long long>(m_drawCalls),
      static_cast<unsigned long long>(m_indexedDraws),
      static_cast<unsigned long long>(m_drawnVertices),
      static_cast<unsigned long long>(m_skippedDraws), m_pipelines.size());
  if (!m_skipReasons.empty()) {
    std::vector<std::pair<uint64_t, SkipKey>> ranked;
    ranked.reserve(m_skipReasons.size());
    for (const auto& item : m_skipReasons) {
      ranked.emplace_back(item.second, item.first);
    }
    std::sort(ranked.begin(), ranked.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });
    const size_t limit = std::min<size_t>(8, ranked.size());
    for (size_t i = 0; i < limit; ++i) {
      const SkipKey& k = ranked[i].second;
      Log("N3 skip[%zu]: count=%llu fvf=%#x stride=%u topology=%u", i,
          static_cast<unsigned long long>(ranked[i].first), k.fvf, k.stride,
          k.topology);
    }
  }
}

}  // namespace nvk
