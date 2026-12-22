#include <ORGDepthPyramid/DepthPyramid.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

#include <ORGModuleServices/Modules/ModuleHost.h>
#include <ORGModuleServices/Modules/ModulePipelineService.h>
#include <ORGModuleServices/Modules/ModuleRootAbi.h>
#include <ORGModuleServices/Modules/RecordHelpers.h>

#include "Interfaces/IDynamicDeclaredResources.h"
#include "Render/MemoryIntrospectionAPI.h"
#include "Render/PassBuilders.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "RenderPasses/Base/TypedRenderGraphPass.h"
#include "Resources/Buffers/Buffer.h"
#include "Resources/PixelBuffer.h"

#include "DepthPyramidPlan.h"

namespace org::depthpyramid {

org::TextureDescription DescribeTexture(uint32_t width, uint32_t height, uint32_t arraySize, bool isCubemap) {
    org::TextureDescription desc;
    desc.contentLifetime = rhi::ContentLifetime::History; // the next frame culls against it
    org::ImageDimensions dims;
    dims.width = width;
    dims.height = height;
    desc.imageDimensions.push_back(dims);
    desc.format = rhi::Format::R32_Float;
    desc.srvFormat = rhi::Format::R32_Float;
    desc.uavFormat = rhi::Format::R32_Float;
    desc.channels = 1;
    desc.arraySize = arraySize;
    desc.isArray = arraySize > 1;
    desc.isCubemap = isCubemap;
    desc.hasSRV = true;
    desc.hasUAV = true;
    desc.generateMipMaps = true;
    desc.padInternalResolution = true;
    return desc;
}

namespace {

using enum org::modules::abi::MiscUintRootConstant;

// The root constants DepthPyramid.hlsl reads (see its header comment).
constexpr uint32_t kRootCounter = 0, kRootSource = 1, kRootMips = 2, kRootNumWorkGroups = 3, kRootWorkGroupOffsetX = 4,
                   kRootWorkGroupOffsetY = 5, kRootValidWidth = 6, kRootValidHeight = 7, kRootFirstMipUav = 8;

// What a declaration depends on (sizes, mips, slices), not the backing: a new backing of the same shape (a placement at a
// graph's build or attach) rebinds through the frame's bindings and needs no new declaration.
using Shape = std::array<uint32_t, 7>;

uint32_t SliceCount(const org::PixelBuffer& texture) {
    const auto& desc = texture.GetDescription();
    if (desc.isCubemap) return 6u * std::max(1u, desc.arraySize);
    if (desc.isArray) return std::max(1u, desc.arraySize);
    return 1u;
}

bool IsArrayLike(const org::PixelBuffer& texture) {
    const auto& desc = texture.GetDescription();
    return desc.isArray || desc.isCubemap;
}

Shape ShapeOf(const org::PixelBuffer& texture) {
    return { texture.GetInternalWidth(), texture.GetInternalHeight(), texture.GetWidth(), texture.GetHeight(),
        texture.GetNumUAVMipLevels(), SliceCount(texture), (texture.GetDescription().isArray ? 1u : 0u) | (texture.GetDescription().isCubemap ? 2u : 0u) };
}

using TextureSet = std::unordered_map<uint64_t, std::shared_ptr<org::PixelBuffer>>;

// False: the host has no textures for this data.
bool Collect(const Options& options, const org::IHostExecutionData* hostData, TextureSet& set) {
    std::vector<std::shared_ptr<org::PixelBuffer>> textures;
    set.clear();
    if (!options.textures(hostData, textures)) return false;
    for (auto& texture : textures)
        if (texture) set[texture->GetGlobalResourceID()] = std::move(texture);
    return true;
}

bool SameSet(const TextureSet& a, const TextureSet& b) {
    if (a.size() != b.size()) return false;
    for (const auto& [id, texture] : a) {
        const auto other = b.find(id);
        if (other == b.end() || ShapeOf(*texture) != ShapeOf(*other->second)) return false;
    }
    return true;
}

struct TextureBindings {
    org::DeclaredViewToken source, counter;
    std::array<org::DeclaredViewToken, kMaxGeneratedMips> mipUavs{};
    uint32_t mips = 0, slices = 1;
    detail::Plan plan;
    bool arrayLike = false;
};

// The shader's permutations: array textures, and dispatches that continue from a mip an earlier one wrote.
constexpr size_t PipelineIndex(bool arrayLike, bool continues) { return (arrayLike ? 1u : 0u) | (continues ? 2u : 0u); }

struct Bindings {
    // By PipelineIndex; only those some texture uses are declared.
    std::array<org::modules::ModulePipeline, 4> pipelines;
    std::vector<TextureBindings> textures;
};

class PyramidPass final : public org::TypedRenderGraphPass<PyramidPass, org::EmptyPassFrameData, Bindings>,
                          public org::IDynamicDeclaredResources {
public:
    explicit PyramidPass(Options options) : m_options(std::move(options)) {
        if (!m_options.host) throw std::invalid_argument("depthpyramid::MakePass: no module host");
        m_pipelines = m_options.host->GetService<org::modules::IModulePipelineService>();
        if (!m_pipelines) throw std::invalid_argument("depthpyramid::MakePass: the host offers no pipeline service");
        org::modules::RegisterModuleShaderRoot(*m_pipelines, kShaderPrefix, m_options.shaderDirectory, { "depthpyramid::" });
        if (!m_options.textures) throw std::invalid_argument("depthpyramid::MakePass: no texture function");
    }

    Bindings Declare(org::PassBuilder& builder) {
        builder.PreferQueue(org::QueueKind::Compute).AutomaticQueueAssignment();
        // While a graph builds, the textures it is built with, as its first Update will find them.
        if (TextureSet seed; Collect(m_options, nullptr, seed)) m_active = std::move(seed);
        SyncCounters();

        Bindings bindings;
        bindings.textures.reserve(m_active.size());
        for (const auto& [id, texture] : m_active) {
            const bool arrayLike = IsArrayLike(*texture);
            TextureBindings binding;
            binding.arrayLike = arrayLike;
            const uint32_t variant = arrayLike ? static_cast<uint32_t>(org::SRVViewType::Texture2DArray) : UINT32_MAX;
            binding.source = builder.ShaderResource(org::Subresources(texture, org::Mip{ 0, 1 }), org::SrvView{ variant }).View();
            binding.mips = std::min(texture->GetNumUAVMipLevels() - 1u, kMaxGeneratedMips);
            std::vector<org::UavView> views;
            for (uint32_t i = 0; i < binding.mips; ++i) views.push_back({ UINT32_MAX, i + 1u });
            if (binding.mips) {
                auto uavs = builder.UnorderedAccess(org::Subresources(texture, org::FromMip{ 1 }), std::span<const org::UavView>(views));
                for (uint32_t i = 0; i < binding.mips; ++i) binding.mipUavs[i] = uavs.View(i);
            }
            binding.counter = builder.UnorderedAccess(m_counters.at(id)).View();
            binding.slices = SliceCount(*texture);
            binding.plan = detail::PlanReduction(texture->GetInternalWidth(), texture->GetInternalHeight(), texture->GetWidth(),
                texture->GetHeight(), binding.mips);
            // Only the permutations some texture uses; the first is declared for a texture of one mip too.
            for (uint32_t i = 0; i < std::max(1u, binding.plan.count); ++i) {
                auto& pipeline = bindings.pipelines[PipelineIndex(arrayLike, i != 0u)];
                if (!pipeline) pipeline = m_pipelines->DeclarePipeline(PipelineDesc(arrayLike, i != 0u));
            }
            bindings.textures.push_back(binding);
        }
        m_declaredPipelines = bindings.pipelines;
        // Declared for the textures just synced; Update asks again each run. Without this, a preparation with no Update before
        // it (a recording made ahead on the build thread) would declare the pass again for each copy.
        m_changed = false;
        return bindings;
    }

    // Kept recordings: Record uses only its bindings (fixed per declaration; every index it writes is a declared view's) and
    // the pipelines' builds.
    void Revision(std::vector<uint64_t>& out) const {
        for (const auto& pipeline : m_declaredPipelines)
            if (pipeline) org::modules::AppendPipelineRevision(out, pipeline);
    }

    void Update(const org::UpdateExecutionContext& execution) override {
        TextureSet active;
        Collect(m_options, execution.hostData, active);
        m_changed = !SameSet(m_active, active);
        if (m_changed) m_active = std::move(active);
    }

    // It redeclares on a resize or when a texture comes or goes; building that inline beats a frame or two of old dispatch
    // sizes on the new texture.
    bool PreparesOnlyDeclaredWork() const noexcept override { return false; }
    bool DeclaredResourcesChanged() const override { return m_changed; }

    static void Record(const Bindings& bindings, org::PassRecordContext& context) {
        for (const auto& texture : bindings.textures) {
            for (uint32_t step = 0; step < texture.plan.count; ++step) {
                const detail::Dispatch& dispatch = texture.plan.dispatches[step];
                const bool continues = step != 0u;
                // The mip this dispatch reads must be complete.
                if (continues) context.UavBarrier();
                org::modules::record::MiscConstants constants{};
                constants[kRootCounter] = context.Index(texture.counter);
                constants[kRootSource] = context.Index(continues ? texture.mipUavs[dispatch.source - 1u] : texture.source);
                constants[kRootMips] = dispatch.mips;
                constants[kRootNumWorkGroups] = dispatch.groupsX * dispatch.groupsY;
                constants[kRootWorkGroupOffsetX] = 0u;
                constants[kRootWorkGroupOffsetY] = 0u;
                constants[kRootValidWidth] = dispatch.validWidth;
                constants[kRootValidHeight] = dispatch.validHeight;
                // Mips past the last generated one are never written; they repeat it.
                for (uint32_t i = 0; i < detail::kDispatchMips; ++i)
                    constants[kRootFirstMipUav + i] = context.Index(texture.mipUavs[dispatch.source + std::min(i, dispatch.mips - 1u)]);
                org::modules::record::DispatchCompute(context, bindings.pipelines[PipelineIndex(texture.arrayLike, continues)], constants,
                    dispatch.groupsX, dispatch.groupsY, texture.slices);
            }
        }
    }

private:
    org::modules::ComputePipelineDesc PipelineDesc(bool arrayLike, bool continues) const {
        std::vector<org::modules::PipelineShaderDefine> defines;
        if (arrayLike) defines.push_back({ L"DEPTH_PYRAMID_ARRAY", L"1" });
        if (continues) defines.push_back({ L"DEPTH_PYRAMID_CONTINUE", L"1" });
        if (m_options.reduce == Reduce::Nearest) defines.push_back({ L"DEPTH_PYRAMID_REDUCE_NEAREST", L"1" });
        std::string name = "DepthPyramid";
        if (arrayLike) name += "[Array]";
        if (continues) name += "[Continue]";
        if (m_options.reduce == Reduce::Nearest) name += "[Nearest]";
        return org::modules::ComputePipeline(L"DepthPyramidShaders/DepthPyramid.hlsl", L"DepthPyramidCS", std::move(name), std::move(defines));
    }

    // One SPD atomic counter per slice, per texture, kept while its texture's shape is. The shader resets it after each use.
    void SyncCounters() {
        std::erase_if(m_counters, [&](const auto& entry) { return !m_active.contains(entry.first); });
        for (const auto& [id, texture] : m_active) {
            const uint32_t slices = SliceCount(*texture);
            auto& counter = m_counters[id];
            if (counter && counter->GetSize() >= slices * sizeof(uint32_t)) continue;
            // Persistent: each reduction relies on the zeros the one before left.
            counter = org::Buffer::CreateUnmaterializedStructuredBuffer(rhi::ContentLifetime::Persistent, slices, sizeof(uint32_t), true, false, false, rhi::HeapType::DeviceLocal);
            counter->Materialize();
            counter->SetName("Depth pyramid SPD counters");
            org::memory::SetResourceUsageHint(*counter, "Depth resources");
        }
    }

    Options m_options;
    org::modules::IModulePipelineService* m_pipelines = nullptr;
    TextureSet m_active;
    std::unordered_map<uint64_t, std::shared_ptr<org::Buffer>> m_counters;
    std::array<org::modules::ModulePipeline, 4> m_declaredPipelines{};
    bool m_changed = true;
};

class PyramidExtension final : public org::IRenderGraphExtension {
public:
    PyramidExtension(Options options, std::vector<Placement> placements)
        : m_options(std::move(options)), m_placements(std::move(placements)) {}

    void GatherStructuralPasses(org::RenderGraph&, std::vector<org::ExternalPassDesc>& out) override {
        for (const auto& placement : m_placements) {
            out.push_back(org::ExternalPassDesc::Compute(placement.passName, MakePass(m_options))
                .At(placement.where)
                .Technique(placement.techniquePath));
        }
    }

private:
    Options m_options;
    std::vector<Placement> m_placements;
};

} // namespace

std::shared_ptr<org::RenderPass> MakePass(Options options) {
    return std::make_shared<PyramidPass>(std::move(options));
}

std::unique_ptr<org::IRenderGraphExtension> MakeExtension(Options options, std::vector<Placement> placements) {
    return std::make_unique<PyramidExtension>(std::move(options), std::move(placements));
}

} // namespace org::depthpyramid
