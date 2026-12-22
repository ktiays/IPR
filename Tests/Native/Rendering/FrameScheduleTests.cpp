//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameDescription.h"
#include "Rendering/FrameSchedule.h"
#include "Support/TestSupport.h"
#include <memory>

using namespace ipr::rendering;
using ipr::RenderPassReason;

namespace {

int stream = 0;

/// A surface of the frame whose native object is `object`: two surfaces made with one object alias, as
/// the pool's reissued textures do.
SurfaceRef makeSurface(SurfaceRegistry &registry, std::shared_ptr<void> object, uint32_t mipLevels = 1) {
    SurfaceDescription description;
    description.requestedWidth = 64;
    description.requestedHeight = 64;
    description.allocatedWidth = 64;
    description.allocatedHeight = 64;
    description.mipmapLevelCount = mipLevels;
    description.lifetime = SurfaceLifetime::frame;
    return registry.add(description, std::move(object));
}

SurfaceRef makeSurface(SurfaceRegistry &registry) {
    return makeSurface(registry, std::make_shared<int>(0));
}

/// A draw into `output` that reads `inputs`, loading or clearing its output, ended.
size_t draw(FrameRecorder &recorder, const SurfaceRef &output, std::initializer_list<SurfaceRef> inputs, bool loads = false) {
    const size_t index = recorder.append(FrameOperationKind::draw, &stream, RenderPassReason::final, 0);
    FrameOperation &operation = recorder.operation(index);
    operation.output = output;
    operation.load = loads ? LoadAction::load : LoadAction::clear;
    for (const SurfaceRef &input : inputs) {
        operation.reads.append(input);
    }
    operation.ended = true;
    return index;
}

const ResourceTransition *transitionOf(const FrameSchedule &schedule, uint32_t operation, uint32_t resource) {
    for (const ResourceTransition &transition : schedule.transitions) {
        if (transition.operation == operation && transition.resource == resource) {
            return &transition;
        }
    }
    return nullptr;
}

bool hasDependency(const FrameSchedule &schedule, uint32_t from, uint32_t to, DependencyKind kind) {
    for (const OperationDependency &dependency : schedule.dependencies) {
        if (dependency.from == from && dependency.to == to && dependency.kind == kind) {
            return true;
        }
    }
    return false;
}

// Two surfaces of one pooled texture are one resource: a read through the second depends on the write
// through the first, and the resource's first and last use span both.
void aliasesThroughThePoolShareOneResource() {
    SurfaceRegistry registry;
    FrameRecorder recorder;
    auto texture = std::make_shared<int>(0);
    const SurfaceRef first = makeSurface(registry, texture);
    const SurfaceRef reissued = makeSurface(registry, texture);
    const SurfaceRef target = makeSurface(registry);
    CHECK(first->id() != reissued->id() && first->resourceIdentity() == reissued->resourceIdentity());
    draw(recorder, first, {});
    draw(recorder, target, {reissued});
    recorder.scheduleEncodable();
    const FrameSchedule &schedule = recorder.schedule();
    CHECK(schedule.resources.size() == 2);
    CHECK(schedule.passes.size() == 2 && schedule.passes[1].firstOperation == 1 && schedule.passes[1].endOperation == 2);
    CHECK(hasDependency(schedule, 0, 1, DependencyKind::readAfterWrite));
    const int64_t pooled = recorder.scheduler().resourceIndex(first->resourceIdentity());
    CHECK(pooled == 0 && schedule.resources[0].firstUse == 0 && schedule.resources[0].lastUse == 1);
    const ResourceTransition *read = transitionOf(schedule, 1, 0);
    CHECK(read && read->before == ResourceUsage::colorAttachment && read->after == ResourceUsage::sampled);
}

// A draw's output that is cleared does not need its contents; a loaded one does and depends on the last
// writer. Writing what was read waits for the readers; writing what was written waits for the writer.
void readAndWriteHazardsBecomeEdges() {
    SurfaceRegistry registry;
    FrameRecorder recorder;
    const SurfaceRef a = makeSurface(registry);
    const SurfaceRef b = makeSurface(registry);
    draw(recorder, a, {});            // 0 writes a (clears)
    draw(recorder, b, {a});           // 1 reads a, writes b
    draw(recorder, a, {}, false);     // 2 writes a again after 1 read it
    draw(recorder, b, {}, true);      // 3 loads b: reads and writes what 1 wrote
    draw(recorder, b, {}, false);     // 4 clears b: writes what 3 wrote
    recorder.scheduleEncodable();
    const FrameSchedule &schedule = recorder.schedule();
    CHECK(hasDependency(schedule, 0, 1, DependencyKind::readAfterWrite));
    CHECK(hasDependency(schedule, 1, 2, DependencyKind::writeAfterRead));
    CHECK(!hasDependency(schedule, 0, 2, DependencyKind::writeAfterWrite));
    CHECK(hasDependency(schedule, 1, 3, DependencyKind::readAfterWrite));
    CHECK(hasDependency(schedule, 3, 4, DependencyKind::writeAfterWrite));
    const uint32_t bResource = static_cast<uint32_t>(recorder.scheduler().resourceIndex(b->resourceIdentity()));
    CHECK(transitionOf(schedule, 1, bResource)->preservesContents == false);
    CHECK(transitionOf(schedule, 3, bResource)->preservesContents == true);
    CHECK(transitionOf(schedule, 4, bResource)->before == ResourceUsage::colorAttachment);
}

// Joined compute dispatches are one operation and one pass; their writes are storage writes and their
// reads sampled. Copies are transfers, and mipmap generation both reads and writes its surface.
void computeJoinsAndTransfersHaveTheirUsages() {
    SurfaceRegistry registry;
    FrameRecorder recorder;
    const SurfaceRef source = makeSurface(registry);
    const SurfaceRef level = makeSurface(registry);
    const SurfaceRef chain = makeSurface(registry, std::make_shared<int>(0), 4);
    const size_t compute = recorder.joinComputeOperation(&stream, RenderPassReason::filter, 0).first;
    recorder.operation(compute).reads.append(source);
    recorder.operation(compute).writes.append(level);
    CHECK(recorder.joinComputeOperation(&stream, RenderPassReason::filter, 0).first == compute);
    recorder.operation(compute).reads.append(level);
    std::vector<BlitStep> steps;
    steps.push_back(BlitStep::copy(level, 0, 0, 16, 16, chain, 0, 0));
    steps.push_back(BlitStep::generateMipmaps(chain));
    recorder.appendBlit(&stream, RenderPassReason::filter, 0, std::move(steps));
    recorder.scheduleEncodable();
    const FrameSchedule &schedule = recorder.schedule();
    CHECK(schedule.passes.size() == 2 && schedule.passes[0].kind == FrameOperationKind::compute);
    const auto resource = [&](const SurfaceRef &surface) {
        return static_cast<uint32_t>(recorder.scheduler().resourceIndex(surface->resourceIdentity()));
    };
    CHECK(transitionOf(schedule, 0, resource(source))->after == ResourceUsage::sampled);
    CHECK(transitionOf(schedule, 0, resource(level))->after == (ResourceUsage::sampled | ResourceUsage::storageWrite));
    CHECK(transitionOf(schedule, 1, resource(level))->after == ResourceUsage::transferSource);
    CHECK(transitionOf(schedule, 1, resource(chain))->after == (ResourceUsage::transferDestination | ResourceUsage::mipmapGeneration));
    CHECK(hasDependency(schedule, 0, 1, DependencyKind::readAfterWrite));
    CHECK(schedule.passes[1].endDependency > schedule.passes[1].firstDependency);
}

// Each render pass on the frame target is a segment; a capture that reads the target separates the next
// one. The presented surface ends in `present`.
void segmentsAndPresentation() {
    SurfaceRegistry registry;
    FrameRecorder recorder;
    const SurfaceRef target = makeSurface(registry);
    const SurfaceRef buffer = makeSurface(registry);
    const SurfaceRef drawable = makeSurface(registry);
    draw(recorder, target, {});                      // 0: segment 0
    std::vector<BlitStep> capture;
    capture.push_back(BlitStep::copy(target, 0, 0, 32, 32, buffer, 0, 0));
    recorder.appendBlit(&stream, RenderPassReason::backdrop, 0, std::move(capture)); // 1: reads the target
    draw(recorder, target, {buffer}, true);          // 2: segment 1, separated by 1
    std::vector<BlitStep> copy;
    copy.push_back(BlitStep::copy(target, 0, 0, 64, 64, drawable, 0, 0));
    recorder.appendBlit(&stream, RenderPassReason::copy, 0, std::move(copy));        // 3: the final copy
    recorder.setFrameTarget(target);
    recorder.setPresentedSurface(drawable);
    recorder.scheduleEncodable();
    recorder.finishSchedule();
    const FrameSchedule &schedule = recorder.schedule();
    CHECK(schedule.segments.size() == 2);
    CHECK(schedule.segments[0].pass == 0 && schedule.segments[0].separatedBy == -1);
    CHECK(schedule.segments[1].pass == 2 && schedule.segments[1].separatedBy == 1);
    CHECK(schedule.passes[0].segment == 0 && schedule.passes[1].segment == -1 && schedule.passes[2].segment == 1);
    CHECK(schedule.presents && schedule.presentation.before == ResourceUsage::transferDestination);
    CHECK(schedule.presentation.after == ResourceUsage::present);
    CHECK(schedule.resources[schedule.presentation.resource].identity == drawable->resourceIdentity());
    const uint32_t targetResource = static_cast<uint32_t>(recorder.scheduler().resourceIndex(target->resourceIdentity()));
    CHECK(schedule.resources[targetResource].lastUse == 3);
}

// Scheduling in pieces (work encoded before external code runs) gives the same schedule as at once, and
// an open draw stops the schedule where encoding stops.
void schedulingInPiecesMatchesAtOnce() {
    SurfaceRegistry registry;
    const SurfaceRef a = makeSurface(registry);
    const SurfaceRef b = makeSurface(registry);
    const SurfaceRef c = makeSurface(registry);
    const auto record = [&](FrameRecorder &recorder, bool pieces) {
        draw(recorder, a, {});
        draw(recorder, b, {a});
        if (pieces) {
            recorder.scheduleEncodable();
            recorder.markEncoded(recorder.scheduler().scheduledOperations());
        }
        const size_t open = recorder.append(FrameOperationKind::draw, &stream, RenderPassReason::final, 0);
        recorder.operation(open).output = c;
        recorder.operation(open).reads.append(b);
        if (pieces) {
            CHECK(recorder.scheduleEncodable().second == 2);
        }
        recorder.operation(open).ended = true;
        draw(recorder, a, {c}, true);
        recorder.scheduleEncodable();
    };
    FrameRecorder whole;
    FrameRecorder pieces;
    record(whole, false);
    record(pieces, true);
    const FrameSchedule &one = whole.schedule();
    const FrameSchedule &two = pieces.schedule();
    CHECK(one.passes.size() == 4 && two.passes.size() == 4);
    CHECK(one.transitions.size() == two.transitions.size() && one.dependencies.size() == two.dependencies.size());
    for (size_t index = 0; index < one.transitions.size() && index < two.transitions.size(); ++index) {
        CHECK(one.transitions[index].operation == two.transitions[index].operation);
        CHECK(one.transitions[index].after == two.transitions[index].after);
        CHECK(one.transitions[index].before == two.transitions[index].before);
    }
    // A new frame starts empty and keeps its storage.
    whole.discard();
    CHECK(whole.schedule().passes.empty() && whole.schedule().resources.empty());
}

// Past the scan limit resources are found through the index map, those seen before it included.
void manyResourcesKeepTheirIdentity() {
    SurfaceRegistry registry;
    FrameRecorder recorder;
    std::vector<SurfaceRef> surfaces;
    for (int index = 0; index < 40; ++index) {
        surfaces.push_back(makeSurface(registry));
        draw(recorder, surfaces.back(), {});
    }
    draw(recorder, makeSurface(registry), {surfaces[3], surfaces[39]});
    recorder.scheduleEncodable();
    const FrameSchedule &schedule = recorder.schedule();
    CHECK(schedule.resources.size() == 41);
    CHECK(recorder.scheduler().resourceIndex(surfaces[3]->resourceIdentity()) == 3);
    CHECK(recorder.scheduler().resourceIndex(surfaces[39]->resourceIdentity()) == 39);
    CHECK(hasDependency(schedule, 3, 40, DependencyKind::readAfterWrite));
    CHECK(hasDependency(schedule, 39, 40, DependencyKind::readAfterWrite));
    CHECK(schedule.resources[3].lastUse == 40);
}

// Attribution scopes nest: an unattributed reason keeps the current one, a null layer the current
// layer, and each scope restores what it replaced (`AttributionScope`).
void attributionNests() {
    FrameRecorder recorder;
    recorder.setAttributionBase({RenderPassReason::final, nullptr});
    {
        const AttributionScope outer(&recorder, RenderPassReason::backdrop, nullptr);
        CHECK(recorder.attribution().reason == RenderPassReason::backdrop);
        {
            const AttributionScope inner(&recorder, RenderPassReason::unattributed, nullptr);
            CHECK(recorder.attribution().reason == RenderPassReason::backdrop && recorder.attributionDepth() == 2);
        }
    }
    CHECK(recorder.attribution().reason == RenderPassReason::final && recorder.attributionDepth() == 0);
    const AttributionScope none(nullptr, RenderPassReason::filter, nullptr);
    CHECK(recorder.attribution().reason == RenderPassReason::final);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"aliasesThroughThePoolShareOneResource", aliasesThroughThePoolShareOneResource},
        {"readAndWriteHazardsBecomeEdges", readAndWriteHazardsBecomeEdges},
        {"computeJoinsAndTransfersHaveTheirUsages", computeJoinsAndTransfersHaveTheirUsages},
        {"segmentsAndPresentation", segmentsAndPresentation},
        {"schedulingInPiecesMatchesAtOnce", schedulingInPiecesMatchesAtOnce},
        {"manyResourcesKeepTheirIdentity", manyResourcesKeepTheirIdentity},
        {"attributionNests", attributionNests},
    });
}
