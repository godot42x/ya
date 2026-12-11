#pragma once

#include "Core/Math/Math.h"
#include "Render3D/Material/Material.h"
#include "Scene2D/SpriteDrawOrder.h"
#include "Render3D/Common/RenderFeatures.h"
#include "Render3D/Common/RenderViewSceneResources.h"
#include "Render3D/Shadow/Common/DirectionalShadowMath.h"
#include "Resource/Mesh.h"
#include "RHI/Core/Texture.h"
#include "RHI/RenderDefines.h"
#include "Common.Limits.slang.h"

#include <glm/glm.hpp>
#include <array>
#include <memory>
#include <iterator>
#include <numeric>
#include <span>
#include <vector>

#include "Render3D/SceneRenderData.h"

namespace ya
{



/// Read-only view over extracted scene candidates.
///
/// The view wraps an existing immutable candidate vector instead of introducing
/// another ownership or shader-facing representation: the Scene owns the
/// storage, only the camera-dependent order belongs to the View.
template <typename Candidate>
class CandidateOrderView
{
  public:
    using value_type     = Candidate;
    class const_iterator
    {
      public:
        using difference_type   = std::ptrdiff_t;
        using value_type        = const Candidate;
        using pointer           = const Candidate*;
        using reference         = const Candidate&;
        using iterator_concept  = std::forward_iterator_tag;
        using iterator_category = std::forward_iterator_tag;

        const_iterator() = default;
        const_iterator(std::span<const Candidate> candidates,
                       std::span<const uint32_t>  order,
                       size_t                     position,
                       bool                       indexed)
            : _candidates(candidates), _order(order), _position(position), _indexed(indexed)
        {}

        reference operator*() const { return _candidates[_indexed ? _order[_position] : _position]; }
        pointer   operator->() const { return &operator*(); }
        const_iterator& operator++()
        {
            ++_position;
            return *this;
        }
        const_iterator operator++(int)
        {
            auto copy = *this;
            ++(*this);
            return copy;
        }
        friend bool operator==(const const_iterator& lhs, const const_iterator& rhs)
        {
            return lhs._position == rhs._position && lhs._candidates.data() == rhs._candidates.data() &&
                   lhs._order.data() == rhs._order.data() && lhs._indexed == rhs._indexed;
        }
        friend bool operator!=(const const_iterator& lhs, const const_iterator& rhs) { return !(lhs == rhs); }

      private:
        std::span<const Candidate> _candidates{};
        std::span<const uint32_t>  _order{};
        size_t                     _position = 0;
        bool                       _indexed  = false;
    };

    CandidateOrderView() = default;

    explicit CandidateOrderView(std::span<const value_type> candidates)
        : _candidates(candidates)
    {}

    CandidateOrderView(std::span<const value_type> candidates, std::span<const uint32_t> order)
        : _candidates(candidates), _order(order), _indexed(true)
    {}

    [[nodiscard]] size_t size() const { return _indexed ? _order.size() : _candidates.size(); }
    [[nodiscard]] bool   empty() const { return size() == 0; }
    [[nodiscard]] const value_type* data() const { return _indexed ? nullptr : _candidates.data(); }

    [[nodiscard]] const value_type& operator[](size_t index) const
    {
        return _candidates[_indexed ? _order[index] : index];
    }

    [[nodiscard]] const_iterator begin() const { return const_iterator{_candidates, _order, 0, _indexed}; }
    [[nodiscard]] const_iterator end() const { return const_iterator{_candidates, _order, size(), _indexed}; }

    [[nodiscard]] CandidateOrderView subview(size_t offset, size_t count) const
    {
        if (!_indexed) {
            return CandidateOrderView{_candidates.subspan(offset, count)};
        }
        return CandidateOrderView{_candidates, _order.subspan(offset, count)};
    }

  private:
    std::span<const value_type> _candidates{};
    std::span<const uint32_t>   _order{};
    bool                        _indexed = false;
};

/// Mesh draw candidates ordered by the View.
using DrawCandidateView = CandidateOrderView<RenderDrawItem>;

/// World sprite candidates ordered by the View.
using WorldSpriteView = CandidateOrderView<WorldSpriteCandidate>;

/// Backend-neutral draw grouping metadata.
///
/// This is intentionally not an indirect command mirror. The graph/draw
/// consumer still owns command encoding, while the packet describes the
/// candidate range and the bindings that make the range homogeneous.
struct DrawPacket
{
    DrawCandidateView candidates{};
    Mesh*             mesh            = nullptr;
    Material*         material        = nullptr;
    uint32_t          materialIndex   = 0;
    uint32_t          firstInstance   = 0;
    uint32_t          instanceCount   = 0;
    float             sortKey         = 0.0f;
    bool              bSkinned        = false;

    [[nodiscard]] bool isValid() const
    {
        return mesh != nullptr && !candidates.empty() && instanceCount > 0;
    }
};

/// Group an already deterministic candidate range into contiguous packets.
///
/// The extractor currently sorts opaque candidates by material and mesh. This
/// helper preserves that order and only groups adjacent candidates with the
/// same binding identity; it never reorders or owns the candidate snapshot.
[[nodiscard]] inline std::vector<DrawPacket> buildDrawPackets(DrawCandidateView candidates,
                                                               bool               bSkinned)
{
    std::vector<DrawPacket> packets;
    if (candidates.empty()) {
        return packets;
    }

    size_t groupBegin = 0;
    while (groupBegin < candidates.size()) {
        const auto& first = candidates[groupBegin];
        size_t      groupEnd = groupBegin + 1;
        while (groupEnd < candidates.size()) {
            const auto& current = candidates[groupEnd];
            if (current.mesh != first.mesh ||
                current.material != first.material ||
                current.materialIndex != first.materialIndex) {
                break;
            }
            ++groupEnd;
        }

        const auto group = candidates.subview(groupBegin, groupEnd - groupBegin);
        packets.push_back(DrawPacket{
            .candidates    = group,
            .mesh          = first.mesh,
            .material      = first.material,
            .materialIndex = first.materialIndex,
            .firstInstance = static_cast<uint32_t>(groupBegin),
            .instanceCount = static_cast<uint32_t>(groupEnd - groupBegin),
            .sortKey       = first.sortKey,
            .bSkinned      = bSkinned,
        });
        groupBegin = groupEnd;
    }

    return packets;
}


/// View-owned ordering over immutable scene candidates. The source vector is
/// borrowed from SceneSnapshot; only the camera-dependent order is owned
/// by the view.
template <typename Candidate>
struct ViewCandidateBucket
{
    const std::vector<Candidate>* source = nullptr;
    std::vector<uint32_t>          order;

    void clear()
    {
        source = nullptr;
        order.clear();
    }

    [[nodiscard]] CandidateOrderView<Candidate> view() const
    {
        if (!source) {
            return {};
        }
        return CandidateOrderView<Candidate>{std::span<const Candidate>(*source), std::span<const uint32_t>(order)};
    }

    [[nodiscard]] size_t size() const { return source ? order.size() : 0; }
    [[nodiscard]] bool   empty() const { return size() == 0; }
    [[nodiscard]] const Candidate& operator[](size_t index) const { return view()[index]; }
    [[nodiscard]] auto begin() const { return view().begin(); }
    [[nodiscard]] auto end() const { return view().end(); }
    [[nodiscard]] operator CandidateOrderView<Candidate>() const { return view(); }
};

/// Mesh draw candidates ordered by the View.
///
/// One order array, two ranges: [0, opaqueCount) is drawn by the opaque
/// consumers in batch order, [opaqueCount, end) holds blend surfaces in
/// transparent-pass order. The extractor sets the split; consumers read only
/// the range they own, so batching and back-to-front sorting never fight over
/// one list.
struct ViewDrawBucket : ViewCandidateBucket<RenderDrawItem>
{
    size_t opaqueCount = 0;

    void clear()
    {
        ViewCandidateBucket<RenderDrawItem>::clear();
        opaqueCount = 0;
    }

    [[nodiscard]] CandidateOrderView<RenderDrawItem> opaqueView() const
    {
        return view().subview(0, opaqueCount);
    }

    [[nodiscard]] CandidateOrderView<RenderDrawItem> transparentView() const
    {
        const auto all = view();
        return all.subview(opaqueCount, all.size() - opaqueCount);
    }
};

/// World sprite candidates ordered by the View.
using ViewSpriteBucket = ViewCandidateBucket<WorldSpriteCandidate>;

struct ViewShadingDrawBuckets
{
    ViewDrawBucket pbrDrawItems;
    ViewDrawBucket phongDrawItems;
    ViewDrawBucket unlitDrawItems;
    ViewDrawBucket simpleDrawItems;
    ViewDrawBucket fallbackDrawItems;

    void clear()
    {
        pbrDrawItems.clear();
        phongDrawItems.clear();
        unlitDrawItems.clear();
        simpleDrawItems.clear();
        fallbackDrawItems.clear();
    }

    [[nodiscard]] size_t totalDrawCount() const
    {
        return pbrDrawItems.size() + phongDrawItems.size() + unlitDrawItems.size() +
               simpleDrawItems.size() + fallbackDrawItems.size();
    }
};

struct ViewMeshClassDrawBuckets
{
    ViewShadingDrawBuckets staticMeshes;
    ViewShadingDrawBuckets skinnedMeshes;

    void clear()
    {
        staticMeshes.clear();
        skinnedMeshes.clear();
    }

    [[nodiscard]] size_t totalDrawCount() const
    {
        return staticMeshes.totalDrawCount() + skinnedMeshes.totalDrawCount();
    }
};

/// What every stage needs to know about the camera, and nothing else.
///
/// A stage that only projects or reconstructs positions has no business holding
/// the View's draw buckets, so the recording context carries this instead of a
/// pointer to the whole ViewRenderData. It is filled from the View once per
/// view, and deliberately copies: it is ~200 bytes, against a ViewRenderData
/// that also owns the light instance array.
struct ViewCameraData
{
    glm::mat4 view           = glm::mat4(1.0f);
    glm::mat4 projection     = glm::mat4(1.0f);
    glm::mat4 viewProjection = glm::mat4(1.0f);
    glm::vec3 cameraPos      = glm::vec3(0.0f);
    /// Vertical FOV in radians. Orthographic projections do not encode this.
    float     fovYRadians    = FMath::CameraDefaults::FovYRadians;
    /// The projection kind the camera declared. Passed through, never recovered from `projection`.
    bool      bOrthographic  = false;
    Extent2D  viewExtent     = {};
};

/// The geometry half of the View: what to draw, in camera order.
///
/// A pointer, not a copy: the buckets own their ordering indices and must not be
/// duplicated per stage. The pointer borrows the View, which outlives recording --
/// the same contract frameData carried before this was split out.
struct ViewGeometryData
{
    const ViewMeshClassDrawBuckets* drawBuckets = nullptr;

    [[nodiscard]] bool valid() const { return drawBuckets != nullptr; }
};

/// All data a render pipeline needs for ONE camera view in one frame.
/// One `ViewRenderData` per View per tick: the per-View draw ordering and
/// shading buckets, the camera data, and a shared reference to the Scene
/// snapshot. It is not the whole frame -- the tick/flight facts are
/// `FramePacket`, and the arrangement is `RenderPlan`.
///
/// This header also declares the Scene-extracted types that the snapshot shares
/// between Views; splitting them into their own header is queued as R4b in
/// .agents/plan/render-naming-boundary/plan.md.
/// The immutable Scene snapshot is shared by all views of the same scene;
/// camera-dependent draw ordering remains in the per-view buckets below.
struct ViewRenderData
{
    std::shared_ptr<const SceneSnapshot>                        sceneSnapshot;
    ViewMeshClassDrawBuckets                                    drawBuckets;
    /// This View's authored sprites: an order over the shared candidates. The
    /// sprite pass reads it, so recording never walks the Scene's ECS again.
    ViewSpriteBucket                                            worldSprites;
    /// This View's directional shadow cascades. Direction, colour and
    /// intensity stay in the Scene snapshot; only the camera-dependent fit
    /// lives here.
    DirectionalShadowMath::CascadeData                          directionalCascades{};
    /// numLightInstances == lightInstances.size(): kept as a field because
    /// the shadow budget math and the forward path read the count alongside
    /// the per-flight pool's clear().
    uint32_t                                                   numLightInstances = 0;
    std::vector<SceneLightInstanceData>                        lightInstances;
    /// Which of `lightInstances` this View's shadow budget renders, decided
    /// once while the View is prepared (see `selectShadowedPointLights`).
    PointShadowSelection                                       shadowedPointLights{};
    /// The spots this View renders into 2D slices, one slice per entry. Their
    /// own budget: a spot slice never takes a cube slot.
    SpotShadowSelection                                        shadowedSpots{};
    /// One spot view-projection per slice, in `shadowedSpots` order.
    std::array<glm::mat4, MAX_SPOT_LIGHT_SHADOWS>              spotShadowMatrices{};

    glm::mat4    view           = glm::mat4(1.0f);
    glm::mat4    projection     = glm::mat4(1.0f);
    glm::mat4    viewProjection = glm::mat4(1.0f);
    glm::vec3    cameraPos      = glm::vec3(0.0f);
    float        fovYRadians    = FMath::CameraDefaults::FovYRadians;
    bool         bOrthographic  = false;
    Extent2D     viewExtent = {};
    entt::entity viewOwner      = entt::null;
    /// Features this view draws (see RenderFeatures.h); the extraction bucket
    /// binding filters against it.
    FRenderFeatureMask viewFeatures = toMask(ERenderFeature::Game);

    /// GPU bindings keyed on this View's Scene, resolved before graph build.
    /// Passes read them from here so recording never asks an owner which Scene
    /// is current (see RenderViewSceneResources.h).
    RenderViewSceneResources sceneResources{};

    // Frame-level constants (tick, delta, clock) are NOT here: they are the
    // frame packet's facts, carried once per frame (`FramePacket`) and surfaced
    // to stages through `RenderStageContext` -- one answer, not a per-view copy.

    // ═══════════════════════════════════════════════════════════════
    // Helpers
    // ═══════════════════════════════════════════════════════════════
    void clear()
    {
        sceneSnapshot.reset();
        drawBuckets.clear();
        worldSprites.clear();
        directionalCascades = {};
        numLightInstances = 0;
        lightInstances.clear();
        shadowedPointLights = PointShadowSelection{};
        shadowedSpots       = SpotShadowSelection{};
        spotShadowMatrices  = {};
        sceneResources.clear();
    }

    [[nodiscard]] size_t totalDrawCount() const
    {
        return drawBuckets.totalDrawCount();
    }
};

/// Fill the camera packet from a View's prepared data.
/// The recording context carries this so stages need not reach into the View.
[[nodiscard]] inline ViewCameraData makeViewCameraData(const ViewRenderData& view, Extent2D viewExtent)
{
    return ViewCameraData{
        .view           = view.view,
        .projection     = view.projection,
        .viewProjection = view.viewProjection,
        .cameraPos      = view.cameraPos,
        .fovYRadians    = view.fovYRadians,
        .bOrthographic  = view.bOrthographic,
        .viewExtent     = viewExtent,
    };
}

} // namespace ya
