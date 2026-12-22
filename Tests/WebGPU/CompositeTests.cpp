//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Support/WebGPUTestSupport.h"
#include "Rendering/Shadow/ShadowDraw.h"
#include "WebGPU/Composite.h"
#include "WebGPU/CornerMask.h"
#include "WebGPU/Filters/FilterPipelines.h"
#include "WebGPU/Projection.h"
#include "WebGPU/TexturePool.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>

using namespace ipr;
using namespace ipr::webgpu;
using iprtest::requireNoDeviceErrors;
using iprtest::sharedDevice;

namespace {

/// Pool, surfaces, encoder, composite pipelines and uploads: what a renderer draws composites with.
struct Fixture {
    Device &device = sharedDevice();
    TexturePool pool{device.device(), device.capabilities()};
    SurfaceTable surfaces;
    FrameEncoder encoder{device, surfaces};
    CompositePipelines pipelines{device.device()};
    UploadArena uploads{device.device(), WGPUBufferUsage_Vertex | WGPUBufferUsage_Index | WGPUBufferUsage_Storage};
    std::vector<rendering::CompositeBatch> batches;

    rendering::SurfaceRef acquire(size_t width, size_t height) {
        return surfaces.checkOut(pool.acquireTexture(width, height, {PixelFormat::BGRA8Unorm, TextureUsage::RenderTarget}), width, height);
    }

    /// Draws `batches` as one run into `target`, cleared to transparent first. A group surface's run gives
    /// the destination's extent and the destination pixel at the surface's texel (0, 0).
    void drawRun(
        const rendering::SurfaceRef &target,
        Size destination = {64, 64},
        Point origin = {0, 0},
        uint32_t scissorWidth = 64,
        uint32_t scissorHeight = 64
    ) {
        rendering::CompositeRun run;
        run.batchCount = batches.size();
        run.renderScale = 1;
        run.targetPixelSize = destination;
        run.surfaceOriginX = origin.x;
        run.surfaceOriginY = origin.y;
        run.scissorWidth = scissorWidth;
        run.scissorHeight = scissorHeight;
        PreparedCompositeRun prepared = prepareCompositeRun(
            run,
            batches,
            texture(target)->format(),
            device.device(),
            pipelines,
            uploads,
            device.capabilities().minStorageBufferOffsetAlignment
        );
        CHECK_EQUAL(prepared.unsupportedBatches, 0u);
        const size_t operation = encoder.beginDraw({target, rendering::LoadAction::clear, rendering::StoreAction::store, {}});
        encoder.addCompositeRun(operation, run, prepared.reads, std::move(prepared.draw));
        encoder.endDraw(operation);
        submit();
    }

    void submit() {
        CHECK(encoder.encodeAll("at the test frame's end"));
        encoder.finishFrame();
        CommandBufferHandle commands = encoder.finishCommands();
        // The draws' instances and clips reach the GPU before the commands that read them.
        uploads.flush(device.queue());
        WGPUCommandBuffer buffer = commands.get();
        wgpuQueueSubmit(device.queue(), 1, &buffer);
        encoder.discard();
        uploads.reset();
    }
};

std::shared_ptr<rendering::RenderContent> solidEntry(Rect frame, std::array<double, 4> premultiplied, double opacity) {
    auto content = std::make_shared<rendering::RenderContent>();
    content->frame = frame;
    content->solidColor = premultiplied;
    content->opacity = opacity;
    return content;
}

rendering::CompositeBatch solidBatch(rendering::CompositeVariant variant, std::vector<std::shared_ptr<rendering::RenderContent>> entries) {
    rendering::CompositeBatch batch;
    batch.key.solid = true;
    batch.key.variant = variant;
    for (auto &entry : entries) {
        batch.items.push_back({entry, {}});
    }
    return batch;
}

bool near(const uint8_t *texel, std::array<int, 4> bgra, int tolerance = 1) {
    for (size_t channel = 0; channel < 4; ++channel) {
        if (std::abs(static_cast<int>(texel[channel]) - bgra[channel]) > tolerance) {
            return false;
        }
    }
    return true;
}

void testPipelinesCompileForEveryVariant() {
    Fixture fixture;
    const uint64_t errors = fixture.device.errorCount();
    CHECK(fixture.pipelines.prepare(WGPUTextureFormat_BGRA8Unorm));
    CHECK(fixture.pipelines.prepare(WGPUTextureFormat_RGBA16Float));
    // Every other module the renderer assembles: shadows, color-matrix composites, projection, corner
    // masks and the filter passes.
    for (const WGPUTextureFormat format : {WGPUTextureFormat_BGRA8Unorm, WGPUTextureFormat_RGBA16Float}) {
        for (const bool mesh : {false, true}) {
            CHECK(fixture.pipelines.shadowPipeline(format, CompositingMode::SourceOver, mesh) != nullptr);
        }
        CHECK(fixture.pipelines.colorMatrixPipeline(format, CompositingMode::SourceOver) != nullptr);
    }
    ProjectionPipelines projections(fixture.device.device());
    CHECK(projections.pipeline(WGPUTextureFormat_BGRA8Unorm) != nullptr);
    CornerMaskPipelines cornerMasks(fixture.device.device());
    CHECK(cornerMasks.hasPipelines(WGPUTextureFormat_BGRA8Unorm));
    FilterPipelines filters(fixture.device.device());
    for (uint32_t kind = 0; kind < 6; ++kind) {
        CHECK(filters.hasPipeline(static_cast<FilterPipelines::Kind>(kind), WGPUTextureFormat_BGRA8Unorm));
    }
    CHECK(iprtest::waitForSubmittedWork(fixture.device));
    requireNoDeviceErrors(errors);
}

void testSolidFillsBlendSourceOver() {
    Fixture fixture;
    const uint64_t errors = fixture.device.errorCount();
    const rendering::SurfaceRef target = fixture.acquire(64, 64);
    fixture.batches.push_back(solidBatch(
        rendering::CompositeVariant::Plain,
        {
            solidEntry(Rect(0, 0, 32, 32), {1, 0, 0, 1}, 1),
            // Half opacity over the red one and over nothing.
            solidEntry(Rect(16, 16, 32, 32), {0, 0, 1, 1}, 0.5),
        }
    ));
    fixture.drawRun(target);
    const auto contents = iprtest::readTexture(fixture.device, *texture(target));
    CHECK(contents.has_value());
    CHECK(near(contents->texel(8, 8), {0, 0, 255, 255}));
    CHECK(near(contents->texel(40, 40), {128, 0, 0, 128}));
    CHECK(near(contents->texel(24, 24), {128, 0, 128, 255}));
    CHECK(near(contents->texel(56, 8), {0, 0, 0, 0}));
    requireNoDeviceErrors(errors);
}

/// A group surface draws in its destination's pixel space (Metal's `RenderContext::placeOnGroupSurface`): an
/// entry lands at its destination texels less the surface's origin, at the origin (0, 0) too, where only the
/// destination's extent differs from the surface's (such as a backdrop accumulator held from the destination's
/// corner), and when a pooled texture is larger than the run's scissor.
void testGroupSurfaceDrawsInTheDestinationSpace() {
    for (const Point origin : {Point{0, 0}, Point{16, 32}}) {
        for (const size_t allocated : {size_t{64}, size_t{128}}) {
            Fixture fixture;
            const uint64_t errors = fixture.device.errorCount();
            const rendering::SurfaceRef target = fixture.acquire(allocated, allocated);
            // Destination rectangle (24..56, 40..56) of a 128 x 128 destination, drawn into a 64 x 64 scissor.
            fixture.batches.push_back(solidBatch(rendering::CompositeVariant::Plain, {solidEntry(Rect(24, 40, 32, 16), {1, 0, 0, 1}, 1)}));
            fixture.drawRun(target, {128, 128}, origin, 64, 64);
            const auto contents = iprtest::readTexture(fixture.device, *texture(target));
            CHECK(contents.has_value());
            const uint32_t left = static_cast<uint32_t>(24 - origin.x);
            const uint32_t top = static_cast<uint32_t>(40 - origin.y);
            CHECK(near(contents->texel(left + 2, top + 2), {0, 0, 255, 255}));
            CHECK(near(contents->texel(left + 28, top + 14), {0, 0, 255, 255}));
            CHECK(near(contents->texel(left - 2, top + 8), {0, 0, 0, 0}));
            CHECK(near(contents->texel(left + 8, top - 2), {0, 0, 0, 0}));
            CHECK(near(contents->texel(left + 8, top + 18), {0, 0, 0, 0}));
            if (allocated > 64) {
                CHECK(near(contents->texel(72, 72), {0, 0, 0, 0}));
            }
            requireNoDeviceErrors(errors);
        }
    }

    // A zero-area scissor encodes a no-op draw without touching `setViewport` or `setScissorRect`.
    Fixture emptyScissor;
    const uint64_t errors = emptyScissor.device.errorCount();
    const rendering::SurfaceRef target = emptyScissor.acquire(64, 64);
    emptyScissor.batches.push_back(solidBatch(rendering::CompositeVariant::Plain, {solidEntry(Rect(0, 0, 64, 64), {1, 0, 0, 1}, 1)}));
    emptyScissor.drawRun(target, {128, 128}, {16, 32}, 0, 64);
    const auto cleared = iprtest::readTexture(emptyScissor.device, *texture(target));
    CHECK(cleared.has_value());
    CHECK(near(cleared->texel(8, 8), {0, 0, 0, 0}));
    requireNoDeviceErrors(errors);
}

void testGroupSurfacePlacesShadowMesh() {
    Fixture fixture;
    const uint64_t errors = fixture.device.errorCount();
    const rendering::SurfaceRef target = fixture.acquire(64, 64);

    auto makeShadowMeshBatch = [](Rect layerBounds) {
        const rendering::ShadowGeometry geometry = rendering::shadowGeometry(
            layerBounds,
            {4, 4, 4, 4},
            CornerCurve::Circular,
            2.0f,
            {8.0, 0.0},
            true,
            true
        );
        CHECK(geometry.kind == rendering::ShadowGeometryKind::RoundedAnalytic);
        rendering::ShadowMesh mesh = rendering::shadowAnalyticMesh(geometry, false);
        CHECK(!mesh.indices.empty());
        double minX = INFINITY;
        double minY = INFINITY;
        double maxX = -INFINITY;
        double maxY = -INFINITY;
        for (const rendering::ShadowVertex &vertex : mesh.vertices) {
            minX = std::min<double>(minX, vertex.x);
            minY = std::min<double>(minY, vertex.y);
            maxX = std::max<double>(maxX, vertex.x);
            maxY = std::max<double>(maxY, vertex.y);
        }
        const Rect meshBounds{minX, minY, maxX - minX, maxY - minY};

        auto shadow = std::make_shared<rendering::ShadowDraw>();
        shadow->kind = rendering::ShadowDrawKind::rounded;
        shadow->punchout = true;
        shadow->sourceKind = geometry.sourceKind;
        shadow->coefficients = geometry.coefficients;
        shadow->sourceParameters = geometry.sourceParameters;
        shadow->color = {1, 0, 0, 1};
        shadow->meshFrame = meshBounds;
        shadow->vertices = std::move(mesh.vertices);
        shadow->indices = std::move(mesh.indices);

        auto entry = std::make_shared<rendering::RenderContent>();
        entry->frame = meshBounds;
        entry->atlasRect = Rect(0, 0, 1, 1);
        entry->sampleRect = Rect(0, 0, 1, 1);
        entry->opacity = 1;
        entry->shadowDraw = shadow;

        rendering::CompositeBatch batch;
        batch.key.shadowDraw = shadow;
        batch.items.push_back({entry, {}});
        return batch;
    };

    // One punchout shadow mesh intersecting the group surface at (16, 32), and one wholly outside it
    // (clamped to an empty mesh scissor and skipped without validation error).
    fixture.batches.push_back(makeShadowMeshBatch(Rect(24, 40, 32, 32)));
    fixture.batches.push_back(makeShadowMeshBatch(Rect(96, 104, 32, 32)));
    fixture.drawRun(target, {128, 128}, {16, 32});
    const auto contents = iprtest::readTexture(fixture.device, *texture(target));
    CHECK(contents.has_value());
    // Layer (24..56, 40..72) is punched out at surface texel (24, 24); the +8px X shadow halo at
    // destination (59, 56) lands on surface texel (43, 24).
    CHECK(near(contents->texel(24, 24), {0, 0, 0, 0}));
    const auto halo = contents->texel(43, 24);
    CHECK(halo[2] > 200 && halo[3] == halo[2]);
    CHECK(near(contents->texel(4, 24), {0, 0, 0, 0}));
    requireNoDeviceErrors(errors);
}

void testCircularClipRoundsCorners() {
    Fixture fixture;
    const uint64_t errors = fixture.device.errorCount();
    const rendering::SurfaceRef target = fixture.acquire(64, 64);
    auto entry = solidEntry(Rect(16, 16, 32, 32), {1, 1, 1, 1}, 1);
    rendering::RoundedClip clip;
    clip.center = {16, 16};
    clip.halfSize = {16, 16};
    clip.radii = {8, 8, 8, 8};
    clip.curve = CornerCurve::Circular;
    entry->roundedClips.push_back(clip);
    fixture.batches.push_back(solidBatch(rendering::CompositeVariant::CircularClip, {entry}));
    // The instance evaluates the clip (Core's batcher sets the mask; `compositeVariant`).
    fixture.batches.back().items.front().instance.clips = 1;
    fixture.drawRun(target);
    const auto contents = iprtest::readTexture(fixture.device, *texture(target));
    CHECK(contents.has_value());
    // The quad's corner texels lie outside the 8-point corner arcs; its center and edge midpoints do not.
    CHECK(near(contents->texel(16, 16), {0, 0, 0, 0}));
    CHECK(near(contents->texel(47, 47), {0, 0, 0, 0}));
    CHECK(near(contents->texel(32, 32), {255, 255, 255, 255}));
    CHECK(near(contents->texel(16, 32), {255, 255, 255, 255}));
    // On the arc, partial coverage.
    const uint8_t alpha = contents->texel(18, 18)[3];
    CHECK(alpha > 0 && alpha < 255);
    requireNoDeviceErrors(errors);
}

void testTexturedBatchSamplesItsSurface() {
    Fixture fixture;
    const uint64_t errors = fixture.device.errorCount();
    // A 64 x 64 source cleared to green.
    const rendering::SurfaceRef source = fixture.acquire(64, 64);
    fixture.encoder.endDraw(
        fixture.encoder.beginDraw({source, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 1, 0, 1}})
    );
    fixture.submit();

    const rendering::SurfaceRef target = fixture.acquire(64, 64);
    auto entry = std::make_shared<rendering::RenderContent>();
    entry->frame = Rect(0, 0, 32, 64);
    entry->opacity = 1;
    entry->surface = source;
    entry->atlasRect = Rect(0, 0, 0.5, 1);
    entry->sampleRect = Rect(0, 0, 0.5, 1);
    rendering::CompositeBatch batch;
    batch.key.texture = source->backendObject();
    batch.key.variant = rendering::CompositeVariant::Plain;
    batch.items.push_back({entry, {}});
    fixture.batches.push_back(batch);
    fixture.drawRun(target);
    // The run declares the surface it samples.
    const auto contents = iprtest::readTexture(fixture.device, *texture(target));
    CHECK(contents.has_value());
    CHECK(near(contents->texel(10, 30), {0, 255, 0, 255}));
    CHECK(near(contents->texel(50, 30), {0, 0, 0, 0}));
    requireNoDeviceErrors(errors);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"PipelinesCompileForEveryVariant", testPipelinesCompileForEveryVariant},
        {"SolidFillsBlendSourceOver", testSolidFillsBlendSourceOver},
        {"CircularClipRoundsCorners", testCircularClipRoundsCorners},
        {"GroupSurfaceDrawsInTheDestinationSpace", testGroupSurfaceDrawsInTheDestinationSpace},
        {"GroupSurfacePlacesShadowMesh", testGroupSurfacePlacesShadowMesh},
        {"TexturedBatchSamplesItsSurface", testTexturedBatchSamplesItsSurface},
    });
}
