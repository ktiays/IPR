//
//  Created by ktiays on 2026/10/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Rendering/ContextMapping.h"
#include "Rendering/Projection.h"
#include "Rendering/SceneComposition.h"
#include "Rendering/SurfaceCache.h"
#include "Rendering/SurfaceRegistry.h"
#include "Scene/BackdropLayer.h"
#include "Scene/Color.h"
#include "Scene/Filter.h"
#include <array>
#include <cfloat>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ipr::rendering {

class BackdropGroup;

/// A pixel region represented as a list of rectangles.
using BackdropRegion = std::vector<PixelBounds>;

/// The member's corners in the capturing layer, ordered top left, top right, bottom right, bottom left.
using BackdropItemCorners = std::array<std::array<float, 2>, 4>;

/// Geometry of a backdrop group capture before copying source pixels.
struct BackdropCaptureGeometry {
    /// The capturing member: the group's item of the first member drawn.
    size_t capturingItem = 0;
    /// The union of the members' rects in the capturing member's layer, each member's the float bounding box of
    /// its corners mapped there.
    Rect groupRect;
    /// Each item's corners in the capturing member's layer, in the group's item order.
    std::vector<BackdropItemCorners> corners;
    /// Transform from the capturing layer to frame pixels.
    ProjectionMatrix bufferTransform{};
    /// The buffer's scale: the group's scale clamped to [0.01, 1].
    float scale = 1;
    std::array<float, 2> displacementExtent{0, 0};
    /// The group's largest glass displacement times the destination's x scale: the buffer surface's extension.
    float displacement = 0;
    /// Whether the capture's edges are bounded: the first Gaussian blur among the edge filters has
    /// bounds and the merged filters admit them. The capture replicates its edges beyond the valid
    /// region, or clears them with `edgesNormalized`.
    bool edgesBounded = false;
    /// Whether that blur normalizes its edges: with bounded edges the buffer rect is outset
    /// by one texel, a cleared ring around the valid region.
    bool edgesNormalized = false;
    /// The buffer rect is outset by one texel (bounded and normalized edges); the valid region is the rect
    /// inset by one.
    bool outset() const { return edgesBounded && edgesNormalized; }
    /// The capture rect in the update's pixels: the group rect through the buffer transform, within
    /// the clip, before rounding and scaling.
    Rect deviceRect;
    Rect unscaledRect;
    /// The buffer rect in buffer texels: the device rect rounded and scaled, as its exterior, outset by one
    /// texel when `outset()`.
    PixelBounds bufferRect;
    /// The valid region in buffer texels: the buffer rect, inset by one texel when `outset()`.
    PixelBounds validRect() const {
        return outset() ? PixelBounds{bufferRect.x + 1, bufferRect.y + 1, bufferRect.width - 2, bufferRect.height - 2} : bufferRect;
    }
    /// Padding in texels beyond the capture rectangle's far edges, sized for the scaled displacement.
    int32_t padding = 16;
};

/// The backdrop group's shared blur mip chain.
struct BackdropChain {
    /// The mipmapped surface, owned by the buffer, and a view of the levels in use.
    SurfaceRef texture;
    SurfaceRef sampled;
    /// Output texel `b` lies at the chain's level-0 texel `(b + origin) * scale`.
    std::array<float, 2> origin{};
    /// The level-0 size in texels.
    std::array<float, 2> size{};
    /// One half when the chain has no base level.
    float scale = 1;
};

/// The group's retained capture surface, filter output, and blur mip chain.
class BackdropBuffer {
    public:
    virtual ~BackdropBuffer() = default;

    struct MemberInput {
        PixelBounds texels;
        Rect atlasRect;
        Rect frame;
        Point filterOrigin;
        ProjectionMatrix layerToBuffer;
        ContextMapping targetMapping;
        double scale;
        std::array<float, 3> tint;
        double opacity;

        bool operator==(const MemberInput &) const = default;
    };
    struct MemberRaster {
        MemberInput input;
        uint64_t version;
    };
    /// Observations only. The renderer's budgeted raster cache owns the filtered surfaces.
    std::unordered_map<uint64_t, MemberRaster> memberRasters;

    /// Identity of the destination this buffer was captured from.
    const void *target = nullptr;
    /// The capture texture is rounded up to 64 texels per side. Texel (0, 0) maps to the capture rectangle's origin.
    SurfaceRef surface;
    /// The output's extent in buffer texels on the device grid scaled by `scale`: the buffer rect, the exterior
    /// of the capture rect times the scale in double. Texel (0, 0) of `output` holds its origin.
    PixelBounds rect;
    float scale = 1;
    /// The filtered output: the surface itself without an enabled merged filter, otherwise the merged filters'
    /// result over the same texels, owned by the buffer.
    SurfaceRef output;
    /// The output's scale: the capture's, times the final scale when the merged filters' first node reduced it.
    float outputScale = 1;
    /// The output's extent: `rect`, or the reduced first node's scaled destination bounds. Texel (0, 0) of
    /// `output` holds its origin.
    PixelBounds outputRect;
    /// The surface's size, each side of the extent rounded up to 64 texels; the pool may hand out a larger
    /// texture, whose extra texels are not the surface's.
    Size surfaceSize{};
    /// The update's pixels of an output texel: the buffer transform's inverse, from the capturing member's
    /// destination to its layer, then that layer's transform to the update's pixels. Members drawn in other
    /// destinations draw up through it.
    ProjectionMatrix updateFromTexel{};
    /// The chain built from the output for the group's glass.
    std::optional<BackdropChain> chain;
    /// The source coverage and sampling grid of a capture in frame coordinates. An empty coverage
    /// requires a fresh capture when the group next changes.
    BackdropRegion captureRegion;
    uint64_t capturingLayerID = 0;
    NodeID capturingNode = noNode;
    Size sourceTextureSize{};
    uint64_t sourceFormat = 0;
    bool computeCopy = false;
    /// The update and frame of the last capture.
    uint32_t capturedSeed = 0;
    uint64_t capturedFrame = 0;
    /// The group's capture geometry of the last capture.
    BackdropCaptureGeometry geometry;
    uint32_t captureCount = 0;
    /// The surfaces were taken out of the frame's pool and outlive it: a member of the group is
    /// throttled (`updateRate`) and draws from them until it is due again.
    bool persistent = false;
};

/// Portal identities that scope the replayed backdrop state, ordered outermost first.
using BackdropSourceKey = std::vector<uint64_t>;

/// Retained state shared by a backdrop layer and the nodes that draw it in the same replay scope.
struct BackdropState {
    /// A replay's sub-state of the state a render layer holds.
    struct SubState {
        BackdropSourceKey key;
        /// The update that last used the sub-state; `collect` releases the others.
        uint32_t seed = 0;
        std::shared_ptr<BackdropState> state;
    };

    /// The render layer's identity.
    uint64_t layerID = 0;
    struct FilterDraw {
        std::weak_ptr<const Layer> layer;
        uint64_t revision = 0;
        bool oneToOne = true;
        bool blurFill = false;
        float minimumBlurRadius = FLT_MAX;
        float maximumBlurRadius = 0;
        float maximumDisplacement = 0;
    };
    FilterDraw filterDraw;
    float scale = 1;
    BackdropGroupNamespace groupNamespace = BackdropGroupNamespace::owningContext;
    /// A replay's key; empty for the render layer's own state.
    BackdropSourceKey source;
    bool isSubState = false;
    std::shared_ptr<BackdropGroup> group;
    /// The node's device rect: the exterior of its device bounding box.
    PixelBounds deviceRect;
    PixelBounds rootBounds;
    /// The device rect is empty: set by preparation from that rect. `collect` keeps alive the groups of states
    /// that are not empty.
    bool empty = false;
    /// The update in which the state is due for recapture: its `updateRate` has passed since its last capture.
    uint32_t dueSeed = 0;
    /// Damage reached the state before it was due.
    bool pending = false;
    /// The time of the state's last capture, in seconds.
    double lastCaptureTime = 0;
    /// Whether luminance was measured for this state, and the time and subrect of that measurement.
    bool hasMeasuredLuma = false;
    double lastLumaTime = 0;
    Rect lastLumaSubrect;
    std::vector<SubState> subStates;
};

/// Members sharing one capture across frames.
class BackdropGroup {
    public:
    /// One member of the group in the update that registered it.
    struct Item {
        /// The member's state, the item's key.
        const BackdropState *state = nullptr;
        /// The node that drew the member; cleared at the end of the update.
        NodeID node = noNode;
        /// The node's place in preparation order (item sort key).
        uint32_t order = 0;
        ProjectionMatrix transform{};
        Rect rect;
        /// Input bounds of the last Gaussian blur in the merged prefix (zero rect when unbounded).
        Rect inputBounds;
        /// The member's visible capture region, in the update's pixels.
        PixelBounds deviceRegion;
        /// The layer's background colour.
        Color backgroundColor;
        /// The member filters in place.
        bool inPlace = false;
        /// The member lies inside the master; cleared at the end of the update.
        bool contained = false;
        /// The update that registered the item.
        uint32_t seed = 0;
    };

    BackdropGroup(std::optional<std::string> name, BackdropGroupNamespace groupNamespace, float scale)
        : name_(std::move(name)), groupNamespace_(groupNamespace), scale_(scale) {}

    const std::optional<std::string> &name() const {
        return name_;
    }

    BackdropGroupNamespace groupNamespace() const {
        return groupNamespace_;
    }

    float scale() const {
        return scale_;
    }

    /// The update that registered the group's first member; zero outside an update.
    uint32_t updateSeed = 0;
    /// The update whose finalize ran over the group; zero once its items are released.
    uint32_t finalizeSeed = 0;
    /// The last `collect` that found a visible member.
    uint32_t collectSeed = 0;
    /// The members registered in the last update.
    std::vector<Item> items;
    /// The group rect, in the master's layer coordinates.
    Rect groupRect;
    /// Recapture the whole visible region on the next frame.
    bool needsRecapture = false;
    /// The group filters the destination in place.
    bool filtersInPlace = false;
    /// The union of the members' visible capture regions in this update.
    BackdropRegion visibleRegion;
    /// Composite at the original draw position when an overlapping foreground edit leaves the capture valid.
    bool keepsCaptureInDrawOrder = false;
    /// The shared raw capture precedes every change to its source pixels in this update.
    bool retainsSharedInput = false;
    /// The region to capture again.
    BackdropRegion recaptureRegion;
    /// The common prefix of the members' filter lists; none when the prefix is empty or merging was dropped.
    std::vector<std::shared_ptr<Filter>> mergedFilters;
    /// The merged filters' count at the last finalize.
    uint32_t mergedFilterCount = 0;
    /// The members' glass blur radii, smallest and largest, in points.
    float minimumBlurRadius = FLT_MAX;
    float maximumBlurRadius = 0;
    float maximumDisplacement = 0;
    bool drawsBlurFill = false;
    /// At least one group member measures luminance.
    bool tracksLuma = false;
    std::unique_ptr<BackdropBuffer> buffer;

    private:
    std::optional<std::string> name_;
    BackdropGroupNamespace groupNamespace_;
    float scale_;
};

/// Backdrop states and groups owned by a renderer.
class BackdropLists {
    public:
    /// Reuse the layer's backdrop state while its capture properties match. Unnamed groups stay individual.
    std::shared_ptr<BackdropState> commitLayer(const std::shared_ptr<const BackdropLayer> &layer);

    /// A layer with a vibrant color matrix over its own coverage keeps an individual capture group.
    std::shared_ptr<BackdropState> commitVibrantLayer(const std::shared_ptr<const Layer> &layer);

    /// Use the layer's own state for direct draws and a scoped substate for a replay.
    std::shared_ptr<BackdropState> update(
        const std::shared_ptr<BackdropState> &state,
        const BackdropSourceKey &source,
        bool privateGroup,
        uint32_t seed
    );

    /// Find or create a backdrop group.
    std::shared_ptr<BackdropGroup>
    retainGroup(const std::optional<std::string> &name, BackdropGroupNamespace groupNamespace, float scale);

    /// Share a live group by namespace, name, and capture scale. Unnamed groups are always individual.
    std::shared_ptr<BackdropGroup> retainGroupCommon(
        const std::optional<std::string> &name,
        BackdropGroupNamespace groupNamespace,
        float scale,
        bool search
    );

    /// Release per-frame references after the backdrop update finishes.
    void finishUpdate(
        const std::vector<std::shared_ptr<BackdropState>> &records, uint32_t seed, const void *target
    );

    /// Collect unused replay states and discard inactive groups' buffers for the current target.
    void collect(uint32_t seed, const void *target);

    /// The live states and groups.
    size_t stateCount() const;

    size_t groupCount() const;

    /// The live groups of the list; a replay's private group is not among them.
    std::vector<std::shared_ptr<BackdropGroup>> groups() const;

    private:
    /// The state a render layer holds and the properties it was committed with.
    struct RenderLayerState {
        std::weak_ptr<const Layer> layer;
        uint64_t revision = 0;
        std::shared_ptr<BackdropState> state;
    };

    std::shared_ptr<BackdropState>
    makeState(uint64_t layerID, float scale, BackdropGroupNamespace groupNamespace);

    std::unordered_map<uint64_t, RenderLayerState> renderLayers_;
    std::vector<std::weak_ptr<BackdropState>> states_;
    std::vector<std::weak_ptr<BackdropGroup>> groups_;
};

} // namespace ipr::rendering
