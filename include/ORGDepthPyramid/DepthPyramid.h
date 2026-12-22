#pragma once

// A hierarchical depth pyramid (Hi-Z) for OpenRenderGraph hosts: AMD's single-pass downsampler (FidelityFX SPD, MIT) reduces a
// host's linear depth texture in place, writing mips 1..N from mip 0. Culling (occlusion tests), wind, screen-space tracing and
// AO read the pyramid's coarse mips; everything else keeps reading mip 0, the host's linear depth itself.
//
// The module allocates no pyramid of its own. The host's texture has the shape DescribeTexture gives: R32 float, SRV and UAV on
// every mip, padded to powers of two. Texels past the texture's real size (PixelBuffer::GetWidth/GetHeight) read as 0, the
// neutral value of a farthest-depth reduction, so whatever the padding holds never reaches a coarse mip. Readers that address the
// padded chain scale their UVs by real / padded size.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "Render/RenderGraph/RenderGraphExtension.h"
#include "Resources/TextureDescription.h"

namespace org { class PixelBuffer; class RenderPass; struct IHostExecutionData; }
namespace org::modules { class IModuleHost; }

namespace org::depthpyramid {

// The prefix the module's shaders are named and included under: its shader root.
inline constexpr std::string_view kShaderPrefix = "DepthPyramidShaders/";

// What a pyramid level keeps of the four texels below it.
enum class Reduce : uint8_t {
    Farthest, // max: for occlusion culling against positive linear depth (and the padding reads as 0, never the max)
    Nearest,  // min: for a host whose stored value grows towards the camera (reversed depth). The padding then reads as 0,
              // which a nearest reduction keeps: such a host clears or crops its padding itself.
};

// The description of a linear depth texture the pyramid can reduce in place: R32_Float, SRV and UAV, a full mip chain over
// power-of-two padded dimensions. A host adds what else it needs (render target views, a clear colour, a name).
org::TextureDescription DescribeTexture(uint32_t width, uint32_t height, uint32_t arraySize = 1, bool isCubemap = false);

// Mips the pass generates for a texture: its UAV mips past mip 0, at most this many (padded dimensions up to 16384, D3D12's
// largest texture).
inline constexpr uint32_t kMaxGeneratedMips = 14;

struct Options {
    // Required. The host's module services: the pass declares its pipelines through its IModulePipelineService.
    org::modules::IModuleHost* host = nullptr;
    // The folder the host staged the module's shaders in (depth_pyramid_stage_module_shaders), which the module registers as its shader root (kShaderPrefix)
    // with the host's pipeline service. Empty: the host registered the root itself.
    std::filesystem::path shaderDirectory;
    Reduce reduce = Reduce::Farthest;
    // Required. The textures to reduce, for a pass's host data (an update context's), or for null when the pass is declared:
    // then the textures of the graph being built, if one is. Returns false when it has none for that data: an update then
    // reduces nothing, and a declaration keeps the last set. Each texture is reduced once, however many of the host's views
    // share it. A change in the set, or in a texture's shape, redeclares the pass.
    std::function<bool(const org::IHostExecutionData*, std::vector<std::shared_ptr<org::PixelBuffer>>&)> textures;
};

// One pass that reduces every texture the host gives, one dispatch each (two for a texture padded past 4096 texels, more than
// one SPD dispatch covers). The caller places it in its graph.
std::shared_ptr<org::RenderPass> MakePass(Options options);

// Where an extension made by MakeExtension puts one instance of the pass.
struct Placement {
    std::string passName;
    org::ExternalInsertPoint where;
    std::string techniquePath = "Depth::Pyramid";
};

// An extension that places one pass instance (MakePass(options)) at each placement, in order: for a host that builds the
// pyramid more than once a frame (after each raster phase of a two-phase occlusion culler, say).
std::unique_ptr<org::IRenderGraphExtension> MakeExtension(Options options, std::vector<Placement> placements);

} // namespace org::depthpyramid
