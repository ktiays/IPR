//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameSchedule.h"
#include "Rendering/FrameDescription.h"

namespace ipr::rendering {

void FrameScheduler::reset() {
    // `clear` keeps every array's capacity, so a frame that schedules as much as the last allocates
    // nothing. Resource states are cleared in place for the same reason.
    schedule_.passes.clear();
    schedule_.transitions.clear();
    schedule_.dependencies.clear();
    schedule_.resources.clear();
    schedule_.segments.clear();
    schedule_.presents = false;
    schedule_.presentation = {};
    frameTarget_.reset();
    presented_.reset();
    scheduled_ = 0;
    if (!indices_.empty()) {
        indices_.clear();
    }
    for (ResourceState &state : states_) {
        state.lastWriter = -1;
        state.readers.clear();
    }
}

void FrameScheduler::setFrameTarget(SurfaceRef target) {
    frameTarget_ = std::move(target);
}

void FrameScheduler::setPresentedSurface(SurfaceRef surface) {
    presented_ = std::move(surface);
}

int64_t FrameScheduler::resourceIndex(const void *identity) const {
    const auto &resources = schedule_.resources;
    if (resources.size() <= kLinearLookupLimit) {
        for (size_t index = 0; index < resources.size(); ++index) {
            if (resources[index].identity == identity) {
                return static_cast<int64_t>(index);
            }
        }
        return -1;
    }
    const auto found = indices_.find(identity);
    return found == indices_.end() ? -1 : static_cast<int64_t>(found->second);
}

uint32_t FrameScheduler::resourceFor(const SurfaceRef &surface, uint32_t operation) {
    const void *identity = surface->resourceIdentity();
    const int64_t existing = resourceIndex(identity);
    if (existing >= 0) {
        return static_cast<uint32_t>(existing);
    }
    // A frame of few resources finds them by a scan; past the limit an index map takes over, filled
    // with the resources seen so far.
    const uint32_t index = static_cast<uint32_t>(schedule_.resources.size());
    if (index == kLinearLookupLimit) {
        for (uint32_t earlier = 0; earlier < index; ++earlier) {
            indices_.emplace(schedule_.resources[earlier].identity, earlier);
        }
    }
    if (index >= kLinearLookupLimit) {
        indices_.emplace(identity, index);
    }
    ScheduledResource &resource = schedule_.resources.emplace_back();
    resource.identity = identity;
    resource.surface = surface;
    resource.firstUse = operation;
    resource.lastUse = operation;
    if (states_.size() < schedule_.resources.size()) {
        states_.emplace_back();
    }
    return index;
}

void FrameScheduler::addAccess(const SurfaceRef &surface, uint32_t operation, ResourceUsage usage, bool reads, bool preservesContents) {
    if (!surface) {
        return;
    }
    const uint32_t resource = resourceFor(surface, operation);
    // One operation may name a resource several times, or through several surfaces: its accesses
    // merge into one usage.
    for (Access &access : accesses_) {
        if (access.resource == resource) {
            access.usage = access.usage | usage;
            access.reads = access.reads || reads;
            access.preservesContents = access.preservesContents || preservesContents;
            return;
        }
    }
    accesses_.push_back({resource, usage, reads, preservesContents});
}

void FrameScheduler::extend(const FrameDescription &description, size_t end) {
    const auto &operations = description.operations;
    if (end > operations.size()) {
        end = operations.size();
    }
    for (size_t index = scheduled_; index < end; ++index) {
        const FrameOperation &operation = operations[index];
        const uint32_t current = static_cast<uint32_t>(index);
        accesses_.clear();
        switch (operation.kind) {
            case FrameOperationKind::draw: {
                const bool loads = operation.load == LoadAction::load;
                addAccess(operation.output, current, ResourceUsage::colorAttachment, loads, loads);
                for (size_t entry = 0; entry < operation.writes.size(); ++entry) {
                    addAccess(operation.writes[entry], current, ResourceUsage::colorAttachment, false, true);
                }
                for (size_t entry = 0; entry < operation.reads.size(); ++entry) {
                    addAccess(operation.reads[entry], current, ResourceUsage::sampled, true, true);
                }
                break;
            }
            case FrameOperationKind::blit:
                if (!operation.blitSteps.empty()) {
                    for (const BlitStep &step : operation.blitSteps) {
                        if (step.kind == BlitStepKind::copy) {
                            addAccess(step.source, current, ResourceUsage::transferSource, true, true);
                            addAccess(step.destination, current, ResourceUsage::transferDestination, false, true);
                        } else {
                            addAccess(step.destination, current, ResourceUsage::mipmapGeneration, true, true);
                        }
                    }
                } else {
                    for (size_t entry = 0; entry < operation.reads.size(); ++entry) {
                        addAccess(operation.reads[entry], current, ResourceUsage::transferSource, true, true);
                    }
                    for (size_t entry = 0; entry < operation.writes.size(); ++entry) {
                        addAccess(operation.writes[entry], current, ResourceUsage::transferDestination, false, true);
                    }
                }
                break;
            case FrameOperationKind::compute:
                for (size_t entry = 0; entry < operation.reads.size(); ++entry) {
                    addAccess(operation.reads[entry], current, ResourceUsage::sampled, true, true);
                }
                for (size_t entry = 0; entry < operation.writes.size(); ++entry) {
                    addAccess(operation.writes[entry], current, ResourceUsage::storageWrite, false, true);
                }
                break;
            case FrameOperationKind::accessRecord:
                break;
        }

        ScheduledPass &pass = schedule_.passes.emplace_back();
        pass.kind = operation.kind;
        pass.firstOperation = current;
        pass.endOperation = current + 1;
        pass.commandStream = operation.commandStream;
        pass.firstTransition = static_cast<uint32_t>(schedule_.transitions.size());
        pass.firstDependency = static_cast<uint32_t>(schedule_.dependencies.size());
        for (const Access &access : accesses_) {
            ScheduledResource &resource = schedule_.resources[access.resource];
            ResourceState &state = states_[access.resource];
            const bool writes = writesResource(access.usage);
            if (access.reads && state.lastWriter >= 0 && state.lastWriter != current) {
                schedule_.dependencies.push_back(
                    {static_cast<uint32_t>(state.lastWriter), current, access.resource, DependencyKind::readAfterWrite}
                );
            }
            if (writes) {
                bool afterRead = false;
                for (const uint32_t reader : state.readers) {
                    if (reader != current) {
                        schedule_.dependencies.push_back({reader, current, access.resource, DependencyKind::writeAfterRead});
                        afterRead = true;
                    }
                }
                if (!afterRead && !access.reads && state.lastWriter >= 0 && state.lastWriter != current) {
                    schedule_.dependencies.push_back(
                        {static_cast<uint32_t>(state.lastWriter), current, access.resource, DependencyKind::writeAfterWrite}
                    );
                }
                state.lastWriter = current;
                state.readers.clear();
            } else {
                state.readers.push_back(current);
            }
            schedule_.transitions.push_back({current, access.resource, resource.usage, access.usage, access.preservesContents});
            resource.lastUse = current;
            resource.usage = access.usage;
        }
        pass.endTransition = static_cast<uint32_t>(schedule_.transitions.size());
        pass.endDependency = static_cast<uint32_t>(schedule_.dependencies.size());
    }
    if (end > scheduled_) {
        scheduled_ = end;
    }
}

void FrameScheduler::finish() {
    schedule_.segments.clear();
    if (frameTarget_) {
        const int64_t target = resourceIndex(frameTarget_->resourceIdentity());
        if (target >= 0) {
            bool drawn = false;
            int32_t separatedBy = -1;
            for (size_t index = 0; index < schedule_.passes.size(); ++index) {
                ScheduledPass &pass = schedule_.passes[index];
                bool drawsTarget = false;
                bool readsTarget = false;
                for (uint32_t entry = pass.firstTransition; entry < pass.endTransition; ++entry) {
                    const ResourceTransition &transition = schedule_.transitions[entry];
                    if (transition.resource != static_cast<uint32_t>(target)) {
                        continue;
                    }
                    if (pass.kind == FrameOperationKind::draw && hasUsage(transition.after, ResourceUsage::colorAttachment)) {
                        drawsTarget = true;
                    } else if (!writesResource(transition.after) || hasUsage(transition.after, ResourceUsage::mipmapGeneration)) {
                        readsTarget = true;
                    }
                }
                if (drawsTarget) {
                    pass.segment = static_cast<int32_t>(schedule_.segments.size());
                    schedule_.segments.push_back({static_cast<uint32_t>(index), drawn ? separatedBy : -1});
                    drawn = true;
                    separatedBy = -1;
                } else if (readsTarget && drawn && separatedBy < 0) {
                    separatedBy = static_cast<int32_t>(pass.firstOperation);
                }
            }
        }
    }
    schedule_.presents = false;
    if (presented_) {
        const uint32_t operation = schedule_.passes.empty() ? 0 : schedule_.passes.back().endOperation;
        const uint32_t resource = resourceFor(presented_, operation);
        ScheduledResource &scheduled = schedule_.resources[resource];
        schedule_.presents = true;
        schedule_.presentation = {operation, resource, scheduled.usage, ResourceUsage::present, true};
        scheduled.usage = ResourceUsage::present;
    }
}

} // namespace ipr::rendering
