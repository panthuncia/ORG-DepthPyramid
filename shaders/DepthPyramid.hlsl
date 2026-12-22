// The depth pyramid: AMD's single-pass downsampler (FidelityFX SPD) over a linear depth texture, in place. One work group
// per 64x64 texels, Z over the texture's slices. One dispatch per texture up to 4096 padded texels; past that a second one
// continues from the sixth mip (src/DepthPyramidPlan.h).
//
// Root constants (src/DepthPyramid.cpp):
//   UintRootConstant0       the SPD atomic counters, one uint per slice (globallycoherent; the shader resets them)
//   UintRootConstant1       the source: mip 0 of the texture (SRV), or the mip a dispatch continues from (UAV)
//   UintRootConstant2       the mips to generate
//   UintRootConstant3       the work groups per slice
//   UintRootConstant4/5     the work group offset (0, 0)
//   UintRootConstant6/7     the source's real size: texels past it read as 0
//   UintRootConstant8..19   the UAVs of the 12 mips after the source (past the last generated mip, repeats of it)
// Defines: DEPTH_PYRAMID_ARRAY (array and cubemap textures), DEPTH_PYRAMID_CONTINUE (the source is a mip an earlier dispatch
// wrote), DEPTH_PYRAMID_REDUCE_NEAREST (min instead of max).
#include "ORGModuleServices/Modules/orgModuleAbi.hlsli"

#define A_GPU
#define A_HLSL

#include "DepthPyramidShaders/FidelityFX/ffx_a.h"

groupshared AU1 spdCounter;

groupshared AF1 spdIntermediateR[16][16];
groupshared AF1 spdIntermediateG[16][16];
groupshared AF1 spdIntermediateB[16][16];
groupshared AF1 spdIntermediateA[16][16];

uint DepthPyramidMipUav(uint generatedMip)
{
    switch (generatedMip)
    {
    case 0: return UintRootConstant8;
    case 1: return UintRootConstant9;
    case 2: return UintRootConstant10;
    case 3: return UintRootConstant11;
    case 4: return UintRootConstant12;
    case 5: return UintRootConstant13;
    case 6: return UintRootConstant14;
    case 7: return UintRootConstant15;
    case 8: return UintRootConstant16;
    case 9: return UintRootConstant17;
    case 10: return UintRootConstant18;
    default: return UintRootConstant19;
    }
}

AF4 SpdLoadSourceImage(ASU2 p, AU1 slice)
{
    if (any(p >= uint2(UintRootConstant6, UintRootConstant7)))
    {
        // The texture is padded to power-of-two dimensions. Padding must read as the neutral value of a farthest-depth
        // reduction; otherwise whatever it holds (a host's clear value) poisons every coarse mip.
        return AF4(0.0f, 0.0f, 0.0f, 0.0f);
    }
#if defined(DEPTH_PYRAMID_ARRAY) && defined(DEPTH_PYRAMID_CONTINUE)
    RWTexture2DArray<float> source = ResourceDescriptorHeap[UintRootConstant1];
    const float value = source[uint3(p, slice)];
#elif defined(DEPTH_PYRAMID_CONTINUE)
    RWTexture2D<float> source = ResourceDescriptorHeap[UintRootConstant1];
    const float value = source[p];
#elif defined(DEPTH_PYRAMID_ARRAY)
    Texture2DArray<float> source = ResourceDescriptorHeap[UintRootConstant1];
    const float value = source.Load(int4((int)p.x, (int)p.y, (int)slice, 0));
#else
    Texture2D<float> source = ResourceDescriptorHeap[UintRootConstant1];
    const float value = source.Load(int3((int)p.x, (int)p.y, 0));
#endif
    return AF4(value, value, value, value);
}

// SPD reads the sixth mip it writes back (generated mip 5) for the levels the last work group makes.
AF4 SpdLoad(ASU2 p, AU1 slice)
{
#if defined(DEPTH_PYRAMID_ARRAY)
    globallycoherent RWTexture2DArray<float> mip6 = ResourceDescriptorHeap[UintRootConstant13];
    return mip6[uint3(p, slice)].rrrr;
#else
    globallycoherent RWTexture2D<float> mip6 = ResourceDescriptorHeap[UintRootConstant13];
    return mip6[p].rrrr;
#endif
}

void SpdStore(ASU2 p, AF4 value, AU1 generatedMip, AU1 slice)
{
    if (generatedMip == 5)
    {
#if defined(DEPTH_PYRAMID_ARRAY)
        globallycoherent RWTexture2DArray<float> mip6 = ResourceDescriptorHeap[UintRootConstant13];
        mip6[uint3(p, slice)] = value.r;
#else
        globallycoherent RWTexture2D<float> mip6 = ResourceDescriptorHeap[UintRootConstant13];
        mip6[p] = value.r;
#endif
        return;
    }
#if defined(DEPTH_PYRAMID_ARRAY)
    RWTexture2DArray<float> destination = ResourceDescriptorHeap[NonUniformResourceIndex(DepthPyramidMipUav(generatedMip))];
    destination[uint3(p, slice)] = value.r;
#else
    RWTexture2D<float> destination = ResourceDescriptorHeap[NonUniformResourceIndex(DepthPyramidMipUav(generatedMip))];
    destination[p] = value.r;
#endif
}

AF4 SpdReduce4(AF4 v0, AF4 v1, AF4 v2, AF4 v3)
{
#if defined(DEPTH_PYRAMID_REDUCE_NEAREST)
    const float m = min(min(v0.x, v1.x), min(v2.x, v3.x));
#else
    const float m = max(max(v0.x, v1.x), max(v2.x, v3.x));
#endif
    return AF4(m, m, m, m);
}

void SpdIncreaseAtomicCounter(AU1 slice)
{
    globallycoherent RWStructuredBuffer<uint> counters = ResourceDescriptorHeap[UintRootConstant0];
    InterlockedAdd(counters[slice], 1, spdCounter);
}
AU1 SpdGetAtomicCounter()
{
    return spdCounter;
}
void SpdResetAtomicCounter(AU1 slice)
{
    globallycoherent RWStructuredBuffer<uint> counters = ResourceDescriptorHeap[UintRootConstant0];
    counters[slice] = 0;
}
AF4 SpdLoadIntermediate(AU1 x, AU1 y)
{
    return AF4(spdIntermediateR[x][y], spdIntermediateG[x][y], spdIntermediateB[x][y], spdIntermediateA[x][y]);
}
void SpdStoreIntermediate(AU1 x, AU1 y, AF4 value)
{
    spdIntermediateR[x][y] = value.x;
    spdIntermediateG[x][y] = value.y;
    spdIntermediateB[x][y] = value.z;
    spdIntermediateA[x][y] = value.w;
}

#include "DepthPyramidShaders/FidelityFX/ffx_spd.h"

[numthreads(256, 1, 1)]
void DepthPyramidCS(uint3 workGroupId : SV_GroupID, uint localThreadIndex : SV_GroupIndex)
{
    SpdDownsample(
        AU2(workGroupId.xy),
        AU1(localThreadIndex),
        AU1(UintRootConstant2),
        AU1(UintRootConstant3),
        AU1(workGroupId.z),
        AU2(UintRootConstant4, UintRootConstant5));
}
