//
//  Created by ktiays on 2026/10/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Rendering/BackdropGroup.h"
#include "Scene/GlassBackgroundInputs.h"
#include <unordered_map>

namespace ipr::rendering {

/// A backdrop node's record in the current update.
struct BackdropRecord {
    NodeID node = noNode;
    /// The state the node draws with.
    std::shared_ptr<BackdropState> state;
    /// The record's one-based order among the update's backdrops.
    uint32_t index = 0;
    /// Capture only without compositing the backdrop layer itself.
    bool captureOnly = false;
    /// Whether the backdrop is enabled and accumulates damage bounds.
    bool enabled = false;
    /// An opaque shape drawn later covers the record.
    bool occluded = false;
    float zoom = 0;
    float rate = 0;
    /// The bounds of the damage that reached the record.
    PixelBounds damage;
    /// Whether the prepared group has source damage or requires a fresh capture this update.
    bool recaptures = false;
};

/// The properties of a backdrop node that preparation reads: a `BackdropLayer`'s, or, for an ordinary
/// layer that draws a vibrant colour matrix over its coverage, those of a capture of its own.
struct BackdropMemberProperties {
    /// The capture bounds, or the layer's coverage box for a vibrant color matrix.
    std::optional<Rect> bounds;
    bool enabled = true;
    bool captureOnly = false;
    bool allowsInPlaceFiltering = false;
    bool inverseMeshed = false;
    bool disableFilterCache = false;
    bool tracksLuma = false;
    double zoom = 0;
    double updateRate = 0;
    double lumaUpdateRate = 0.25;
    Rect lumaSubrect;
};

/// The properties of `layer`, a `BackdropLayer`.
BackdropMemberProperties backdropMemberProperties(const BackdropLayer &layer);

/// Build individual capture properties for a vibrant color matrix over a layer's coverage. The layer can filter the destination in place when the target holds its backdrop.
BackdropMemberProperties vibrantMemberProperties(std::optional<Rect> coverage);

/// Per-frame backdrop preparation, invalidation, and group updates.
class BackdropUpdate {
    public:
    BackdropUpdate(BackdropLists &lists, uint32_t seed, double time, PixelBounds bounds, const void *target);

    /// Register a backdrop node in preparation order. A node that does not draw clears its state's capture rectangles.
    void prepareLayer(
        const std::shared_ptr<BackdropState> &state,
        const Layer &layer,
        const BackdropMemberProperties &properties,
        NodeID node,
        const ProjectionMatrix &transform,
        const ProjectionBounds &boundingBox,
        bool drawn
    );

    /// Propagate damage to intersecting backdrop records outside the source's group. Defer members that have yet to reach their capture interval.
    void invalidateBackdrops(
        PixelBounds damage, const BackdropState *source, uint32_t before, NodeID firstAffected = 0
    );

    /// Update group membership, bounds, merged filters, and recapture regions. Capture the whole group when damage or a configuration change invalidates it.
    void addedAllContexts();

    /// Finish the update and collect inactive backdrop states for the update's target.
    void finish();

    const std::vector<BackdropRecord> &records() const {
        return records_;
    }

    uint32_t seed() const {
        return seed_;
    }

    /// The update's time in seconds: a capture records it as its state's last capture.
    double time() const {
        return time_;
    }

    private:
    BackdropRecord *record(NodeID node);

    BackdropLists *lists_;
    uint32_t seed_;
    double time_;
    PixelBounds bounds_;
    const void *target_;
    /// The update's running backdrop count.
    uint32_t backdropCount_ = 0;
    std::vector<BackdropRecord> records_;
    std::unordered_map<const BackdropGroup *, BackdropRegion> damage_;
};

/// Compare the filters at one position in two members' chains when computing their shared prefix. Variable blur and displacement maps match by identity.
bool filtersMerge(const Filter &a, const Filter &b);

/// Whether the filter maps each input texel independently.
bool isOneToOne(const Filter &filter);

/// The maximum displacement of the bleed, shadow, or refraction with aberration.
double glassFilterMaxDisplacement(const GlassBackgroundInputs &inputs);

} // namespace ipr::rendering
