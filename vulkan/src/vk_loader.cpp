#include "vk_loader.h"

#include <windows.h>

#include <cstdio>
#include <cstring>

namespace nvk {

#define VK_FN(name) PFN_vk##name fn##name = nullptr

VK_FN(GetInstanceProcAddr);
VK_FN(CreateInstance);
VK_FN(EnumeratePhysicalDevices);
VK_FN(GetPhysicalDeviceProperties);
VK_FN(GetPhysicalDeviceFormatProperties);
VK_FN(GetPhysicalDeviceMemoryProperties);
VK_FN(GetPhysicalDeviceQueueFamilyProperties);
VK_FN(CreateWin32SurfaceKHR);
VK_FN(GetPhysicalDeviceSurfaceSupportKHR);
VK_FN(GetPhysicalDeviceSurfaceCapabilitiesKHR);
VK_FN(GetPhysicalDeviceSurfaceFormatsKHR);
VK_FN(GetPhysicalDeviceSurfacePresentModesKHR);
VK_FN(CreateDevice);
VK_FN(GetDeviceQueue);
VK_FN(CreateSwapchainKHR);
VK_FN(GetSwapchainImagesKHR);
VK_FN(CreateCommandPool);
VK_FN(AllocateCommandBuffers);
VK_FN(FreeCommandBuffers);
VK_FN(BeginCommandBuffer);
VK_FN(CmdPipelineBarrier);
VK_FN(CmdClearColorImage);
VK_FN(EndCommandBuffer);
VK_FN(CreateSemaphore);
VK_FN(CreateFence);
VK_FN(WaitForFences);
VK_FN(ResetFences);
VK_FN(AcquireNextImageKHR);
VK_FN(QueueSubmit);
VK_FN(QueuePresentKHR);
VK_FN(DeviceWaitIdle);
VK_FN(DestroyFence);
VK_FN(DestroySemaphore);
VK_FN(DestroyCommandPool);
VK_FN(DestroySwapchainKHR);
VK_FN(DestroySurfaceKHR);
VK_FN(DestroyDevice);
VK_FN(DestroyInstance);
VK_FN(CreateImage);
VK_FN(DestroyImage);
VK_FN(GetImageMemoryRequirements);
VK_FN(GetImageSubresourceLayout);
VK_FN(GetBufferMemoryRequirements);
VK_FN(CreateBuffer);
VK_FN(DestroyBuffer);
VK_FN(AllocateMemory);
VK_FN(FreeMemory);
VK_FN(MapMemory);
VK_FN(UnmapMemory);
VK_FN(FlushMappedMemoryRanges);
VK_FN(BindImageMemory);
VK_FN(BindBufferMemory);
VK_FN(CreateImageView);
VK_FN(DestroyImageView);
VK_FN(CreateSampler);
VK_FN(DestroySampler);
VK_FN(CreateRenderPass);
VK_FN(DestroyRenderPass);
VK_FN(CreateFramebuffer);
VK_FN(DestroyFramebuffer);
VK_FN(CreateShaderModule);
VK_FN(DestroyShaderModule);
VK_FN(CreatePipelineLayout);
VK_FN(DestroyPipelineLayout);
VK_FN(CreateDescriptorSetLayout);
VK_FN(DestroyDescriptorSetLayout);
VK_FN(CreateDescriptorPool);
VK_FN(DestroyDescriptorPool);
VK_FN(AllocateDescriptorSets);
VK_FN(UpdateDescriptorSets);
VK_FN(CreateGraphicsPipelines);
VK_FN(DestroyPipeline);
VK_FN(CmdBeginRenderPass);
VK_FN(CmdEndRenderPass);
VK_FN(CmdBindPipeline);
VK_FN(CmdBindVertexBuffers);
VK_FN(CmdBindIndexBuffer);
VK_FN(CmdDraw);
VK_FN(CmdDrawIndexed);
VK_FN(CmdBindDescriptorSets);
VK_FN(CmdPushConstants);
VK_FN(CmdSetViewport);
VK_FN(CmdSetScissor);
VK_FN(CmdClearAttachments);

#undef VK_FN

namespace {

HMODULE g_loader = nullptr;
VkInstance g_instance = VK_NULL_HANDLE;
char g_error[256] = "not initialized";

bool GetGlobal(const char* name, void*& out) {
  out = reinterpret_cast<void*>(GetProcAddress(g_loader, name));
  if (!out) {
    std::snprintf(g_error, sizeof(g_error), "missing global proc: %s", name);
    return false;
  }
  return true;
}

template <typename T>
bool GetInstance(const char* name, T& out) {
  out = reinterpret_cast<T>(fnGetInstanceProcAddr(g_instance, name));
  if (!out) {
    std::snprintf(g_error, sizeof(g_error), "missing proc: %s", name);
    return false;
  }
  return true;
}

}  // namespace

bool VkLoaded() { return g_loader != nullptr && fnCreateInstance != nullptr; }

const char* VkLastError() { return g_error; }

bool VkLoad() {
  if (VkLoaded()) {
    return true;
  }

  g_loader = LoadLibraryA("vulkan-1.dll");
  if (!g_loader) {
    std::snprintf(g_error, sizeof(g_error), "LoadLibrary(vulkan-1.dll) failed: %lu",
                  GetLastError());
    return false;
  }

  void* proc = nullptr;
  if (!GetGlobal("vkGetInstanceProcAddr", proc)) return false;
  fnGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(proc);

  // vkCreateInstance is the only global entry point we need before an
  // instance exists. Everything else is instance-level.
  if (!GetGlobal("vkCreateInstance", proc)) return false;
  fnCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(proc);

  std::snprintf(g_error, sizeof(g_error), "ok");
  return true;
}

bool VkLoadInstance(VkInstance instance) {
  g_instance = instance;

#define LOAD(name) \
  if (!GetInstance("vk" #name, fn##name)) return false

  LOAD(EnumeratePhysicalDevices);
  LOAD(GetPhysicalDeviceProperties);
  LOAD(GetPhysicalDeviceFormatProperties);
  LOAD(GetPhysicalDeviceMemoryProperties);
  LOAD(GetPhysicalDeviceQueueFamilyProperties);
  LOAD(CreateWin32SurfaceKHR);
  LOAD(GetPhysicalDeviceSurfaceSupportKHR);
  LOAD(GetPhysicalDeviceSurfaceCapabilitiesKHR);
  LOAD(GetPhysicalDeviceSurfaceFormatsKHR);
  LOAD(GetPhysicalDeviceSurfacePresentModesKHR);
  LOAD(CreateDevice);
  LOAD(GetDeviceQueue);
  LOAD(CreateSwapchainKHR);
  LOAD(GetSwapchainImagesKHR);
  LOAD(CreateCommandPool);
  LOAD(AllocateCommandBuffers);
  LOAD(FreeCommandBuffers);
  LOAD(BeginCommandBuffer);
  LOAD(CmdPipelineBarrier);
  LOAD(CmdClearColorImage);
  LOAD(EndCommandBuffer);
  LOAD(CreateSemaphore);
  LOAD(CreateFence);
  LOAD(WaitForFences);
  LOAD(ResetFences);
  LOAD(AcquireNextImageKHR);
  LOAD(QueueSubmit);
  LOAD(QueuePresentKHR);
  LOAD(DeviceWaitIdle);
  LOAD(DestroyFence);
  LOAD(DestroySemaphore);
  LOAD(DestroyCommandPool);
  LOAD(DestroySwapchainKHR);
  LOAD(DestroySurfaceKHR);
  LOAD(DestroyDevice);
  LOAD(DestroyInstance);
  LOAD(CreateImage);
  LOAD(DestroyImage);
  LOAD(GetImageMemoryRequirements);
  LOAD(GetImageSubresourceLayout);
  LOAD(GetBufferMemoryRequirements);
  LOAD(CreateBuffer);
  LOAD(DestroyBuffer);
  LOAD(AllocateMemory);
  LOAD(FreeMemory);
  LOAD(MapMemory);
  LOAD(UnmapMemory);
  LOAD(FlushMappedMemoryRanges);
  LOAD(BindImageMemory);
  LOAD(BindBufferMemory);
  LOAD(CreateImageView);
  LOAD(DestroyImageView);
  LOAD(CreateSampler);
  LOAD(DestroySampler);
  LOAD(CreateRenderPass);
  LOAD(DestroyRenderPass);
  LOAD(CreateFramebuffer);
  LOAD(DestroyFramebuffer);
  LOAD(CreateShaderModule);
  LOAD(DestroyShaderModule);
  LOAD(CreatePipelineLayout);
  LOAD(DestroyPipelineLayout);
  LOAD(CreateDescriptorSetLayout);
  LOAD(DestroyDescriptorSetLayout);
  LOAD(CreateDescriptorPool);
  LOAD(DestroyDescriptorPool);
  LOAD(AllocateDescriptorSets);
  LOAD(UpdateDescriptorSets);
  LOAD(CreateGraphicsPipelines);
  LOAD(DestroyPipeline);
  LOAD(CmdBeginRenderPass);
  LOAD(CmdEndRenderPass);
  LOAD(CmdBindPipeline);
  LOAD(CmdBindVertexBuffers);
  LOAD(CmdBindIndexBuffer);
  LOAD(CmdDraw);
  LOAD(CmdDrawIndexed);
  LOAD(CmdBindDescriptorSets);
  LOAD(CmdPushConstants);
  LOAD(CmdSetViewport);
  LOAD(CmdSetScissor);
  LOAD(CmdClearAttachments);

#undef LOAD

  std::snprintf(g_error, sizeof(g_error), "ok");
  return true;
}

}  // namespace nvk
