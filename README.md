# ORGDepthPyramid

A hierarchical depth pyramid (Hi-Z) for OpenRenderGraph hosts. AMD's single-pass downsampler (FidelityFX SPD, MIT) reduces a
host's linear depth texture in place: mip 0 is the host's linear depth, and the pass writes the mips after it in one
dispatch per texture, or two for a texture padded past 4096 texels in a dimension (one SPD dispatch covers 4096x4096). Occlusion culling, wind, screen-space tracing and AO read the coarse mips; everything else keeps reading
mip 0.

- `ORGDepthPyramid::DepthPyramid` (`include/ORGDepthPyramid/DepthPyramid.h`):
  - `depthpyramid::DescribeTexture(width, height, ...)`: the shape a texture must have (R32 float, SRV and UAV on every mip,
    a full mip chain over power-of-two padded dimensions). A host adds its own views and clear colour.
  - `depthpyramid::MakePass(Options)`: one pass reducing every texture the host gives, each once, however many views share it.
  - `depthpyramid::MakeExtension(Options, placements)`: one pass instance per placement, for a host that builds the pyramid
    more than once a frame (after each phase of a two-phase occlusion culler).

The host gives the pass, through `depthpyramid::Options`:

- a module host whose `IModulePipelineService` the pass declares its pipelines through;
- the textures to reduce, per frame (and, while a graph builds, the textures it is built with);
- the reduction: `Farthest` (max, the default) or `Nearest` (min, for depth that grows towards the camera).

Texels past a texture's real size read as 0, the neutral value of a farthest reduction, so the power-of-two padding never
reaches a coarse mip whatever it holds. Readers that address the padded chain scale their UVs by real / padded size.

The pass writes its root constants only from its declared views, so a kept recording stays current until the set of textures
or a texture's shape changes; either redeclares the pass.

## Shaders

The host compiles the shader at run time. `depth_pyramid_stage_module_shaders(<target> <dir>)` stages it into `<dir>`, which the
module registers as its shader root, the `DepthPyramidShaders/` include prefix (`depthpyramid::kShaderPrefix`), when the host
passes `<dir>` as `Options::shaderDirectory`: `DepthPyramid.hlsl`, and the vendored SPD headers under
`FidelityFX/`. The shader includes only those and the module ABI (`ORGModuleServices/Modules/orgModuleAbi.hlsli`).

`DepthPyramidModuleBoundaryAudit` (ctest) fails if any file here includes a host's or another module's header, or names a host
resource.

## Building

As a subdirectory of a host that already has `OpenRenderGraph::OpenRenderGraph` and `ORGModuleServices::ORGModuleServices`, or
on its own:

```powershell
cmake -S . -B build -DORG_MODULE_SERVICES_DIR=<ORGModuleServices> -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake
```

OpenRenderGraph, BasicRHI, BasicTelemetry and tree-sitter-hlsl are looked for beside ORGModuleServices. When they are elsewhere, name them with
`ORG_OPENRENDERGRAPH_DIR`, `ORG_BASICRHI_DIR`, `ORG_BASIC_TELEMETRY_DIR` and `ORG_MODULE_SERVICES_TREE_SITTER_HLSL_DIR`. These variables are the same
for every ORG module, and work in a host's build too. All of them are at `https://github.com/panthuncia/<name>`. Their packages, as vcpkg names them: spdlog,
flecs, boost-container-hash, directxmath, directx-headers, vulkan-headers (also with the Vulkan backend off), tracy, tbb and tree-sitter.

`ORGDEPTHPYRAMID_BUILD_TESTS` builds the tests: on by default on its own, off in a host.
