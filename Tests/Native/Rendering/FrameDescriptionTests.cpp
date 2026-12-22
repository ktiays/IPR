//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameDescription.h"
#include "Support/TestSupport.h"

using namespace ipr::rendering;
using ipr::RenderPassReason;

namespace {

SurfaceRef makeSurface(SurfaceRegistry &registry) {
    SurfaceDescription description;
    description.requestedWidth = 16;
    description.requestedHeight = 16;
    description.allocatedWidth = 64;
    description.allocatedHeight = 64;
    description.lifetime = SurfaceLifetime::frame;
    return registry.add(description, std::make_shared<int>(0));
}

int streamA = 0;
int streamB = 0;

// Every kind but a draw is exclusive and complete when recorded; a draw stays open until ended.
void kindsStartCompleteExceptDraws() {
    FrameRecorder recorder;
    const size_t draw = recorder.append(FrameOperationKind::draw, &streamA, RenderPassReason::filter, 7);
    const size_t blit = recorder.append(FrameOperationKind::blit, &streamA, RenderPassReason::final, 0);
    const size_t compute = recorder.append(FrameOperationKind::compute, &streamA, RenderPassReason::final, 0);
    CHECK(!recorder.operation(draw).ended && !recorder.operation(draw).exclusive);
    CHECK(recorder.operation(draw).reason == RenderPassReason::filter && recorder.operation(draw).owner == 7);
    CHECK(recorder.operation(blit).ended && recorder.operation(blit).exclusive);
    CHECK(recorder.operation(compute).ended && recorder.operation(compute).exclusive);
    CHECK(recorder.pendingOperations() == 3);
}

void computeDispatchesJoinTheOpenComputeOperation() {
    FrameRecorder recorder;
    auto [first, opened] = recorder.joinComputeOperation(&streamA, RenderPassReason::backdrop, 0);
    CHECK(opened && first == 0);
    auto [joined, joinedOpened] = recorder.joinComputeOperation(&streamA, RenderPassReason::filter, 0);
    CHECK(!joinedOpened && joined == first);
    CHECK(recorder.operations().size() == 1 && recorder.operation(0).reason == RenderPassReason::backdrop);
    recorder.append(FrameOperationKind::draw, &streamA, RenderPassReason::final, 0);
    CHECK(recorder.joinComputeOperation(&streamA, RenderPassReason::filter, 0).second);
    CHECK(recorder.joinComputeOperation(&streamB, RenderPassReason::filter, 0).second);
    CHECK(!recorder.joinComputeOperation(&streamB, RenderPassReason::filter, 0).second);
    recorder.operation(1).ended = true;
    recorder.markEncoded(recorder.encodableEnd());
    CHECK(recorder.pendingOperations() == 0);
    CHECK(recorder.joinComputeOperation(&streamB, RenderPassReason::filter, 0).second);
}

// A backend encodes up to the first open draw; an operation left open where everything had to be
// encoded fails the frame; discarding starts a new generation that earlier references do not reach.
void encodingStopsAtAnOpenDraw() {
    FrameRecorder recorder;
    recorder.append(FrameOperationKind::blit, &streamA, RenderPassReason::final, 0);
    const size_t draw = recorder.append(FrameOperationKind::draw, &streamA, RenderPassReason::final, 0);
    recorder.append(FrameOperationKind::blit, &streamA, RenderPassReason::final, 0);
    CHECK(recorder.encodableEnd() == 1);
    recorder.markEncoded(recorder.encodableEnd());
    CHECK(recorder.encodedCount() == 1 && recorder.pendingOperations() == 2);
    CHECK(!recorder.requireAllEncoded("test"));
    CHECK(recorder.failed());
    const uint64_t generation = recorder.generation();
    CHECK(recorder.isCurrent(draw, generation));
    recorder.discard();
    CHECK(!recorder.failed() && recorder.operations().empty() && recorder.encodedCount() == 0);
    CHECK(!recorder.isCurrent(draw, generation));
    const size_t next = recorder.append(FrameOperationKind::draw, &streamA, RenderPassReason::final, 0);
    CHECK(recorder.isCurrent(next, recorder.generation()) && !recorder.isCurrent(next, generation));
    recorder.operation(next).ended = true;
    recorder.markEncoded(recorder.encodableEnd());
    CHECK(recorder.requireAllEncoded("test") && !recorder.failed());
}

// Declarations keep their order and repetitions past the inline capacity; null declares nothing.
void surfaceListsKeepEveryDeclaration() {
    SurfaceRegistry registry;
    std::vector<SurfaceRef> surfaces;
    for (int index = 0; index < 10; ++index) {
        surfaces.push_back(makeSurface(registry));
    }
    SurfaceList list;
    list.append(nullptr);
    CHECK(list.empty());
    for (const SurfaceRef &surface : surfaces) {
        list.append(surface);
    }
    list.append(surfaces[0]);
    CHECK(list.size() == 11);
    for (size_t index = 0; index < surfaces.size(); ++index) {
        CHECK(list[index] == surfaces[index]);
    }
    CHECK(list[10] == surfaces[0]);
    CHECK(list.contains(surfaces[9].get()));
    SurfaceRef other = makeSurface(registry);
    CHECK(!list.contains(other.get()));
}

SurfaceRef makeMipmappedSurface(SurfaceRegistry &registry) {
    SurfaceDescription description;
    description.requestedWidth = 32;
    description.requestedHeight = 32;
    description.allocatedWidth = 32;
    description.allocatedHeight = 32;
    description.mipmapLevelCount = 6;
    return registry.add(description, std::make_shared<int>(0));
}

// A copy is valid when both surfaces exist and the region lies inside both allocated extents; mipmaps
// need a surface with more than one level.
void blitStepsValidateTheirRegions() {
    SurfaceRegistry registry;
    SurfaceRef source = makeSurface(registry);
    SurfaceRef destination = makeSurface(registry);
    CHECK(isValidBlitStep(BlitStep::copy(source, 0, 0, 64, 64, destination, 0, 0)));
    CHECK(isValidBlitStep(BlitStep::copy(source, 32, 16, 32, 48, destination, 0, 0)));
    CHECK(!isValidBlitStep(BlitStep::copy(source, 33, 0, 32, 8, destination, 0, 0)));
    CHECK(!isValidBlitStep(BlitStep::copy(source, 0, 0, 8, 8, destination, 0, 57)));
    CHECK(!isValidBlitStep(BlitStep::copy(source, 0, 0, 0, 8, destination, 0, 0)));
    CHECK(!isValidBlitStep(BlitStep::copy(nullptr, 0, 0, 8, 8, destination, 0, 0)));
    CHECK(!isValidBlitStep(BlitStep::copy(source, 0, 0, 8, 8, nullptr, 0, 0)));
    // Offsets near the 32-bit limit do not wrap around.
    CHECK(!isValidBlitStep(BlitStep::copy(source, 0xFFFFFFF0u, 0, 32, 8, destination, 0, 0)));
    CHECK(isValidBlitStep(BlitStep::generateMipmaps(makeMipmappedSurface(registry))));
    CHECK(!isValidBlitStep(BlitStep::generateMipmaps(source)));
}

// A blit operation's reads and writes follow from its steps, in order.
void blitOperationsDeclareWhatTheirStepsTouch() {
    SurfaceRegistry registry;
    SurfaceRef a = makeSurface(registry);
    SurfaceRef b = makeSurface(registry);
    SurfaceRef mip = makeMipmappedSurface(registry);
    FrameRecorder recorder;
    std::vector<BlitStep> steps;
    steps.push_back(BlitStep::copy(a, 0, 0, 8, 8, b, 4, 4));
    steps.push_back(BlitStep::copy(b, 0, 0, 16, 16, mip, 0, 0));
    steps.push_back(BlitStep::generateMipmaps(mip));
    const size_t index = recorder.appendBlit(&streamA, RenderPassReason::clear, 3, std::move(steps));
    const FrameOperation &operation = recorder.operation(index);
    CHECK(operation.kind == FrameOperationKind::blit && operation.ended && operation.exclusive);
    CHECK(operation.owner == 3 && operation.blitSteps.size() == 3);
    CHECK(operation.reads.size() == 3 && operation.reads[0] == a && operation.reads[1] == b && operation.reads[2] == mip);
    CHECK(operation.writes.size() == 3 && operation.writes[0] == b && operation.writes[1] == mip && operation.writes[2] == mip);
}

// A group spans the operations recorded between its start and end; a group started inside another
// is the outer one's; a compute dispatch that joins an operation recorded before the group pulls the
// group's start back to it; a frame's end drops the groups.
void groupsSpanTheirOperations() {
    FrameRecorder recorder;
    recorder.append(FrameOperationKind::draw, &streamA, RenderPassReason::final, 0);
    recorder.operation(0).ended = true;
    int model = 0;
    const size_t group = recorder.beginGroup(OperationGroupKind::filterApplication, &model);
    CHECK(group == 0);
    CHECK(recorder.beginGroup(OperationGroupKind::filterApplication, nullptr) == FrameRecorder::kNoGroup);
    recorder.endGroup(FrameRecorder::kNoGroup);
    recorder.append(FrameOperationKind::blit, &streamA, RenderPassReason::filter, 0);
    recorder.joinComputeOperation(&streamA, RenderPassReason::filter, 0);
    recorder.endGroup(group);
    const OperationGroup &recorded = recorder.description().groups[group];
    CHECK(recorded.model == &model && recorded.firstOperation == 1 && recorded.endOperation == 3);
    CHECK(!recorded.sharesFirstOperation);

    recorder.joinComputeOperation(&streamA, RenderPassReason::backdrop, 0);
    const size_t shared = recorder.beginGroup(OperationGroupKind::contentRasterization, nullptr);
    CHECK(shared == 1);
    recorder.joinComputeOperation(&streamA, RenderPassReason::content, 0);
    recorder.endGroup(shared);
    const OperationGroup &joined = recorder.description().groups[shared];
    CHECK(joined.sharesFirstOperation && joined.firstOperation == 2 && joined.endOperation == 3);

    recorder.discard();
    CHECK(recorder.description().groups.empty());
    CHECK(recorder.beginGroup(OperationGroupKind::filterApplication, nullptr) == 0);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"kindsStartCompleteExceptDraws", kindsStartCompleteExceptDraws},
        {"computeDispatchesJoinTheOpenComputeOperation", computeDispatchesJoinTheOpenComputeOperation},
        {"encodingStopsAtAnOpenDraw", encodingStopsAtAnOpenDraw},
        {"surfaceListsKeepEveryDeclaration", surfaceListsKeepEveryDeclaration},
        {"blitStepsValidateTheirRegions", blitStepsValidateTheirRegions},
        {"blitOperationsDeclareWhatTheirStepsTouch", blitOperationsDeclareWhatTheirStepsTouch},
        {"groupsSpanTheirOperations", groupsSpanTheirOperations},
    });
}
