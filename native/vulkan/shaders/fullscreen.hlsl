#define LT_VULKAN 1
#define BUFFER_COLOR_SPACE 1
#include "../../d3d11/signal.hlsl"

#ifdef LT_VERTEX
float4 main(uint id : SV_VertexID) : SV_Position
{
    float4 clip;
    float2 uv;
    LTVertex(id, clip, uv);
    // A positive VkViewport height maps -1 to the top of the framebuffer.
    clip.y = -clip.y;
    return clip;
}
#else
float4 main(float4 pos : SV_Position) : SV_Target
{
    // LTPixel derives UVs from physical pixel centers.
    float4 result = LTPixel(pos, float2(0, 0));
#ifdef LT_VK_SRGB
    // Grain and chroma operate on the encoded signal. Return linear RGB
    // to the sRGB attachment so hardware encodes it exactly once.
    result.rgb = LTDecode(result.rgb);
#endif
    return result;
}
#endif
