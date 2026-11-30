#version 450

// Minimal fixed-function vertex shader for the only FVF used by Chaos Legion's
// UI/sprite path: D3DFVF_XYZRHW | DIFFUSE | SPECULAR | TEX1 (0x1c4).
// D3D8 POSITION_T vertices arrive in viewport pixel coordinates.

layout(push_constant) uniform Params {
    vec4 inverseExtent;
    vec4 inverseOffset;
    uvec4 ops;   // x=colorOp y=colorArg1 z=colorArg2 w=alphaOp
    uvec4 args;  // x=alphaArg1 y=alphaArg2 z=flags w=unused
} params;

layout(location = 0) in vec4 inPosition;   // R32G32B32A32_SFLOAT
layout(location = 1) in vec4 inDiffuse;    // B8G8R8A8_UNORM
layout(location = 2) in vec4 inSpecular;   // B8G8R8A8_UNORM
layout(location = 3) in vec2 inTexcoord;   // R32G32_SFLOAT

layout(location = 0) out vec4 vColor;
layout(location = 1) out vec2 vTexcoord;

void main() {
    vec4 p = fma(inPosition, params.inverseExtent, params.inverseOffset);
    float rhw = p.w == 0.0 ? 1.0 : 1.0 / p.w;
    p.xyz *= rhw;
    p.w = rhw;
    gl_Position = p;

    // D3DCOLOR is ARGB in a DWORD, i.e. BGRA in little-endian memory.
    // The B8G8R8A8 vertex attribute therefore arrives as (B,G,R,A).
    vColor = inDiffuse.bgra;
    vTexcoord = inTexcoord;
}
