//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SurfaceRegistry.h"
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ipr::rendering {

struct FrameDescription;
enum class FrameOperationKind : uint8_t;

/// How an operation uses a resource. A backend that tracks resource state (Vulkan image layouts and access masks, WebGPU
/// usages) turns a change of usage into its barrier or transition; Metal tracks hazards itself and
/// ignores them.
enum class ResourceUsage : uint16_t {
    /// Not used yet this frame: in whatever state the backend left it.
    none = 0,
    /// Read by a shader through a sampler or a texture read (a draw's inputs, a kernel's inputs).
    sampled = 1 << 0,
    /// A render pass's colour attachment.
    colorAttachment = 1 << 1,
    /// Written by a compute kernel.
    storageWrite = 1 << 2,
    /// Read or written by a copy.
    transferSource = 1 << 3,
    transferDestination = 1 << 4,
    /// Every mipmap level written from level 0.
    mipmapGeneration = 1 << 5,
    /// Handed to presentation after the frame.
    present = 1 << 6,
};

constexpr ResourceUsage operator|(ResourceUsage a, ResourceUsage b) {
    return static_cast<ResourceUsage>(static_cast<uint16_t>(a) | static_cast<uint16_t>(b));
}

constexpr ResourceUsage operator&(ResourceUsage a, ResourceUsage b) {
    return static_cast<ResourceUsage>(static_cast<uint16_t>(a) & static_cast<uint16_t>(b));
}

constexpr bool hasUsage(ResourceUsage usage, ResourceUsage flags) {
    return (static_cast<uint16_t>(usage) & static_cast<uint16_t>(flags)) != 0;
}

/// Whether `usage` writes the resource.
constexpr bool writesResource(ResourceUsage usage) {
    return hasUsage(
        usage,
        ResourceUsage::colorAttachment | ResourceUsage::storageWrite | ResourceUsage::transferDestination |
            ResourceUsage::mipmapGeneration
    );
}

/// One resource's change of usage at an operation. `before` is the resource's usage at its previous
/// operation this frame, or `none` at its first.
struct ResourceTransition {
    uint32_t operation = 0;
    /// The resource in `FrameSchedule::resources`.
    uint32_t resource = 0;
    ResourceUsage before = ResourceUsage::none;
    ResourceUsage after = ResourceUsage::none;
    /// Whether the operation needs the resource's previous contents: false for a draw output the
    /// pass clears or does not load, whose previous contents a backend may discard.
    bool preservesContents = true;
};

enum class DependencyKind : uint8_t {
    /// `to` reads what `from` wrote.
    readAfterWrite,
    /// `to` writes what `from` read.
    writeAfterRead,
    /// `to` writes what `from` wrote.
    writeAfterWrite,
};

/// An ordering edge between two operations through one resource.
struct OperationDependency {
    uint32_t from = 0;
    uint32_t to = 0;
    uint32_t resource = 0;
    DependencyKind kind = DependencyKind::readAfterWrite;
};

/// One native resource the frame uses, however many surfaces stand for it.
struct ScheduledResource {
    /// `Surface::resourceIdentity`.
    const void *identity = nullptr;
    /// The first surface seen for it.
    SurfaceRef surface;
    /// The first and last operations that use it this frame: after `lastUse` the backend may reuse
    /// its memory, subject to what the frame hands on (persistent surfaces, the presented surface).
    uint32_t firstUse = 0;
    uint32_t lastUse = 0;
    /// Its usage at `lastUse` (or `present` once the frame is finished, for the presented surface).
    ResourceUsage usage = ResourceUsage::none;
};

/// One encoder of the frame (or one access-record event), in encode order: the
/// operations `firstOperation` up to `endOperation`, all of `kind` and one command stream. A backend
/// opens one encoder per pass. Recording already joins consecutive compute dispatches into one
/// operation (`FrameRecorder::joinComputeOperation`), so today every pass holds one operation; a
/// future schedule may join several.
struct ScheduledPass {
    FrameOperationKind kind{};
    uint32_t firstOperation = 0;
    uint32_t endOperation = 0;
    const void *commandStream = nullptr;
    /// The pass's transitions and the dependencies whose `to` is in it, as ranges of the schedule's
    /// arrays.
    uint32_t firstTransition = 0;
    uint32_t endTransition = 0;
    uint32_t firstDependency = 0;
    uint32_t endDependency = 0;
    /// The frame-target segment the pass draws, or -1.
    int32_t segment = -1;
};

/// One render pass on the frame target. Consecutive segments are separated by work that reads the
/// target (a backdrop capture): the target is stored at the end of one segment and loaded by the next.
struct FrameTargetSegment {
    uint32_t pass = 0;
    /// The first operation since the previous segment that read the target, or -1 (the first segment,
    /// or a segment split for another reason).
    int32_t separatedBy = -1;
};

/// What a backend receives after a frame is built, beside the description: its passes in encode order,
/// the transitions and dependencies per pass, the resources with their first and last use, the
/// frame-target segments and the presentation. The schedule preserves the recorded operation order.
struct FrameSchedule {
    std::vector<ScheduledPass> passes;
    std::vector<ResourceTransition> transitions;
    std::vector<OperationDependency> dependencies;
    std::vector<ScheduledResource> resources;
    /// Set by `FrameScheduler::finish`.
    std::vector<FrameTargetSegment> segments;
    /// The presented surface's last transition (to `present`), when the frame presents one.
    bool presents = false;
    ResourceTransition presentation;
};

/// Derives a frame's schedule from its description. The renderer's recorder keeps one and extends it
/// as operations become encodable, so work encoded early (before external code runs) is scheduled with
/// the same result as a whole frame at once. Storage keeps its capacity across frames.
class FrameScheduler {
public:
    /// Starts a frame.
    void reset();

    /// The frame's target and the surface it presents (the drawable), known once the frame decides
    /// them. Either may be null.
    void setFrameTarget(SurfaceRef target);
    void setPresentedSurface(SurfaceRef surface);

    /// Schedules `description`'s operations from the first not yet scheduled up to `end`.
    void extend(const FrameDescription &description, size_t end);

    /// Ends the frame: derives the frame-target segments and the presentation.
    void finish();

    const FrameSchedule &schedule() const { return schedule_; }

    /// Operations scheduled so far.
    size_t scheduledOperations() const { return scheduled_; }

    /// The resource of `identity` (`Surface::resourceIdentity`), or -1 if the frame has not used it.
    int64_t resourceIndex(const void *identity) const;

private:
    struct Access {
        uint32_t resource = 0;
        ResourceUsage usage = ResourceUsage::none;
        bool reads = false;
        bool preservesContents = true;
    };

    struct ResourceState {
        int64_t lastWriter = -1;
        std::vector<uint32_t> readers;
    };

    uint32_t resourceFor(const SurfaceRef &surface, uint32_t operation);
    void addAccess(const SurfaceRef &surface, uint32_t operation, ResourceUsage usage, bool reads, bool preservesContents);

    /// Resources found by a scan before the index map is used.
    static constexpr size_t kLinearLookupLimit = 16;

    FrameSchedule schedule_;
    SurfaceRef frameTarget_;
    SurfaceRef presented_;
    size_t scheduled_ = 0;
    std::unordered_map<const void *, uint32_t> indices_;
    std::vector<ResourceState> states_;
    std::vector<Access> accesses_;
};

} // namespace ipr::rendering
