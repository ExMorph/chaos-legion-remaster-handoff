#version 450

// Minimal fixed-function pixel shader. Covers the texture stage 0 combinations
// observed in the N3 census: MODULATE/SELECTARG1/SELECTARG2 with TEXTURE,
// CURRENT, DIFFUSE and TFACTOR arguments, plus point/linear sampling.

layout(push_constant) uniform Params {
    vec4 inverseExtent;
    vec4 inverseOffset;
    uvec4 ops;   // x=colorOp y=colorArg1 z=colorArg2 w=alphaOp
    uvec4 args;  // x=alphaArg1 y=alphaArg2 z=flags w=unused
} params;

layout(set = 0, binding = 0) uniform sampler2D stage0;

layout(location = 0) in vec4 vColor;
layout(location = 1) in vec2 vTexcoord;

layout(location = 0) out vec4 outColor;

const uint D3DTA_DIFFUSE = 0u;
const uint D3DTA_CURRENT = 1u;
const uint D3DTA_TEXTURE = 2u;
const uint D3DTA_TFACTOR = 3u;
const uint D3DTA_SPECULAR = 4u;
const uint D3DTA_TEMP = 5u;
const uint D3DTA_COMPLEMENT = 0x10u;
const uint D3DTA_ALPHAREPLICATE = 0x20u;

vec4 GetArg(uint arg, vec4 texel, vec4 current, vec4 diffuse) {
    uint index = arg & 0x0fu;
    vec4 value = vec4(1.0);
    if (index == D3DTA_DIFFUSE)
        value = diffuse;
    else if (index == D3DTA_CURRENT)
        value = current;
    else if (index == D3DTA_TEXTURE)
        value = texel;
    else if (index == D3DTA_SPECULAR)
        value = vec4(0.0, 0.0, 0.0, 1.0);
    if ((arg & D3DTA_COMPLEMENT) != 0u)
        value = vec4(1.0) - value;
    if ((arg & D3DTA_ALPHAREPLICATE) != 0u)
        value = vec4(value.a);
    return value;
}

vec3 ColorOp(uint op, vec3 a, vec3 b, float alpha) {
    switch (op) {
        case 2u:  return a;                       // SELECTARG1
        case 3u:  return b;                       // SELECTARG2
        case 4u:  return a * b;                   // MODULATE
        case 5u:  return a * b * 2.0;             // MODULATE2X
        case 6u:  return a * b * 4.0;             // MODULATE4X
        case 7u:  return min(a + b, vec3(1.0));   // ADD
        case 8u:  return clamp(a + b - 0.5, 0.0, 1.0);  // ADDSIGNED
        case 9u:  return clamp(a + b - 0.5, 0.0, 1.0) * 2.0;
        case 10u: return max(a - b, vec3(0.0));   // SUBTRACT
        case 26u: return mix(b, a, alpha);        // LERP
        default:  return vec3(1.0);
    }
}

float AlphaOp(uint op, float a, float b) {
    switch (op) {
        case 2u:  return a;
        case 3u:  return b;
        case 4u:  return a * b;
        case 5u:  return min(a * b * 2.0, 1.0);
        case 6u:  return min(a * b * 4.0, 1.0);
        case 7u:  return min(a + b, 1.0);
        case 10u: return max(a - b, 0.0);
        default:  return 1.0;
    }
}

void main() {
    vec4 texel = texture(stage0, vTexcoord);
    vec4 current = vColor;

    vec4 c1 = GetArg(params.ops.y, texel, current, vColor);
    vec4 c2 = GetArg(params.ops.z, texel, current, vColor);
    current.rgb = ColorOp(params.ops.x, c1.rgb, c2.rgb, c1.a);

    vec4 a1 = GetArg(params.args.x, texel, current, vColor);
    vec4 a2 = GetArg(params.args.y, texel, current, vColor);
    current.a = AlphaOp(params.ops.w, a1.a, a2.a);

    // The alpha-test path is unused in the observed scenario; keep the gate
    // explicit so it can be wired up without changing the shader layout.
    if ((params.args.z & 1u) != 0u && current.a < 0.5)
        discard;

    outColor = current;
}
