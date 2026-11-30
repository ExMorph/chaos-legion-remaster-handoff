#pragma once

#include <native/directx/d3d8.h>

#include "vk_loader.h"

struct IDirect3DDevice8;
namespace nvk {
class VkBackend;
}

// MinGW's MinGW headers do not ship the D3D8 GUID symbols, so define the
// three IIDs we actually compare against locally (values from d3d8_include.h).
static const GUID NVK_IID_IUnknown = {
    0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID NVK_IID_IDirect3D8 = {
    0x1DD9E8DA, 0x1C77, 0x4D40, {0xB0, 0xCF, 0x98, 0xFE, 0xFD, 0xFF, 0x95, 0x12}};
static const GUID NVK_IID_IDirect3DDevice8 = {
    0x7385E5DF, 0x8FE8, 0x41D5, {0x86, 0xB6, 0xD7, 0xB4, 0x85, 0x47, 0xB6, 0xCF}};
static const GUID NVK_IID_IDirect3DSurface8 = {
    0xB96EEBCA, 0xB326, 0x4EA5, {0x88, 0x2F, 0x2F, 0xF5, 0xBA, 0xE0, 0x21, 0xDD}};
static const GUID NVK_IID_IDirect3DResource8 = {
    0x1B36BB7B, 0x09B7, 0x410A, {0xB4, 0x45, 0x7D, 0x14, 0x30, 0xD7, 0xB3, 0x3F}};
static const GUID NVK_IID_IDirect3DBaseTexture8 = {
    0xB4211CFA, 0x51B9, 0x4A9F, {0xAB, 0x78, 0xDB, 0x99, 0xB2, 0xBB, 0x67, 0x8E}};
static const GUID NVK_IID_IDirect3DTexture8 = {
    0xE4CDD575, 0x2866, 0x4F01, {0xB1, 0x2E, 0x7E, 0xEC, 0xE1, 0xEC, 0x93, 0x58}};
static const GUID NVK_IID_IDirect3DCubeTexture8 = {
    0x3EE5B968, 0x2ACA, 0x4C34, {0x8B, 0xB5, 0x7E, 0x0C, 0x3D, 0x19, 0xB7, 0x50}};
static const GUID NVK_IID_IDirect3DVertexBuffer8 = {
    0x8AEEEAC7, 0x05F9, 0x44D4, {0xB5, 0x91, 0x00, 0x0B, 0x0D, 0xF1, 0xCB, 0x95}};
static const GUID NVK_IID_IDirect3DIndexBuffer8 = {
    0x0E689C9A, 0x053D, 0x44A0, {0x9D, 0x92, 0xDB, 0x0E, 0x3D, 0x75, 0x0F, 0x86}};

namespace nvk {

IDirect3DDevice8* CreateNativeD3D8Device(
    IDirect3D8* parent,
    HWND hwnd,
    const D3DPRESENT_PARAMETERS& params);

// N2 stopgap: a minimal surface used by GetBackBuffer and render-target
// creation so the game can pass device initialization. It owns a plain
// system-memory buffer and does not participate in Vulkan rendering yet.
IDirect3DSurface8* CreateStubSurface(IDirect3DDevice8* device, UINT width,
                                     UINT height, D3DFORMAT format);

// N2 resources: backed by host-visible Vulkan images/buffers when a backend is
// available, with the old CPU-only stubs as a fallback.
IDirect3DTexture8* CreateTexture8(VkBackend* backend, IDirect3DDevice8* device,
                                  UINT width, UINT height, UINT levels,
                                  DWORD usage, D3DFORMAT format, D3DPOOL pool);
IDirect3DCubeTexture8* CreateCubeTexture8(VkBackend* backend,
                                          IDirect3DDevice8* device,
                                          UINT edgeLength, UINT levels,
                                          DWORD usage, D3DFORMAT format,
                                          D3DPOOL pool);
IDirect3DVertexBuffer8* CreateVertexBuffer8(VkBackend* backend,
                                            IDirect3DDevice8* device,
                                            UINT length, DWORD usage,
                                            DWORD fvf, D3DPOOL pool);
IDirect3DIndexBuffer8* CreateIndexBuffer8(VkBackend* backend,
                                          IDirect3DDevice8* device,
                                          UINT length, DWORD usage,
                                          D3DFORMAT format, D3DPOOL pool);

// N3: Vulkan resources behind a D3D8 texture interface (level 0, face 0).
VkImageView NvkTextureView(IDirect3DBaseTexture8* texture);
VkImage NvkTextureImage(IDirect3DBaseTexture8* texture);
VkBuffer NvkVertexBuffer(IDirect3DVertexBuffer8* buffer);
VkBuffer NvkIndexBuffer(IDirect3DIndexBuffer8* buffer);
VkIndexType NvkIndexTypeFor(IDirect3DIndexBuffer8* buffer);

}  // namespace nvk
