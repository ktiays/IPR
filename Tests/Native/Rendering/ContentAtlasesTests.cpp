//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/ContentAtlases.h"
#include "Rendering/SurfaceRegistry.h"
#include "Support/TestSupport.h"
#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace ipr::rendering;
using ipr::Rect;
using ipr::Size;

namespace {

/// A content's facts as the test sets them.
struct Facts {
    Size rasterSize;
    bool rendersRegions = false;
};

/// Records what the atlases ask the backend to execute; every rasterization succeeds unless
/// `rasterizes` is false, and allocations fail beyond `allocationLimit` texels per side.
class RecordingContents final : public ContentBackend {
public:
    std::map<const void *, Facts> facts;
    std::vector<std::string> calls;
    bool rasterizes = true;
    bool overwritesFullSlot = false;
    size_t allocationLimit = 1 << 20;
    SurfaceRegistry registry;

    ContentHandle make(Size rasterSize, bool rendersRegions = false) {
        auto content = std::make_shared<int>(0);
        facts[content.get()] = {rasterSize, rendersRegions};
        return content;
    }

    ContentHandle contentForLayer(const std::shared_ptr<ipr::Layer> &) override { return nullptr; }
    Size preparedSize(const ContentHandle &content, double) override { return facts.at(content.get()).rasterSize; }
    Size preparedRasterSize(const ContentHandle &content, double) override { return facts.at(content.get()).rasterSize; }
    std::optional<ipr::Color> prepareSolidFill(const ContentHandle &) override { return std::nullopt; }
    bool isImageContent(const ContentHandle &) override { return false; }
    bool requiresHighPrecisionTexture(const ContentHandle &) override { return false; }
    bool rendersRegions(const ContentHandle &content) override { return facts.at(content.get()).rendersRegions; }
    ipr::RenderState preparationState(const ContentHandle &) override { return ipr::RenderState::Ready; }
    bool rendersOpaque(const ContentHandle &) override { return false; }
    SurfaceRef standaloneSurface(const ContentHandle &, Size, const ipr::RenderContext &) override { return nullptr; }
    SurfaceRef acquireContentSurface(size_t, size_t, ipr::PixelFormat) override { return nullptr; }
    bool drawEncodedContent(const ContentHandle &, const ipr::rendering::EncodedContentDraw &) override { return false; }
    SurfaceRef allocateContentSurface(AtlasKind, size_t width, size_t height) override {
        calls.push_back("allocate " + std::to_string(width) + "x" + std::to_string(height));
        if (width > allocationLimit || height > allocationLimit) {
            return nullptr;
        }
        SurfaceDescription description;
        description.requestedWidth = description.allocatedWidth = width;
        description.requestedHeight = description.allocatedHeight = height;
        description.lifetime = SurfaceLifetime::persistent;
        return registry.add(description, std::make_shared<int>(0));
    }
    void clearRects(const SurfaceRef &, const std::vector<Rect> &rects) override {
        calls.push_back("clear " + std::to_string(rects.size()));
    }
    bool overwritesFullAtlasSlot(const ContentHandle &) const override { return overwritesFullSlot; }
    void copyContentSurface(const SurfaceRef &, const SurfaceRef &) override { calls.push_back("copy"); }
    bool moveWindowPixels(const SurfaceRef &, const SurfaceRef &, const Rect &, const Rect &, const Rect &) override {
        calls.push_back("move");
        return true;
    }
    void beginAtlasUpdate() override {}
    void endAtlasUpdate() override {
        // The batch's completions run when it is encoded.
        for (auto &completion : pending_) {
            completion(rasterizes);
        }
        pending_.clear();
    }
    void rasterize(const ContentHandle &, const SurfaceRef &, const Rect &targetRect, const std::optional<Rect> &region, std::function<void(bool)> completion) override {
        calls.push_back("rasterize " + std::to_string((int)targetRect.size.width) + "x" + std::to_string((int)targetRect.size.height) +
            (region ? " region" : ""));
        pending_.push_back(std::move(completion));
    }
    void retireSurface(const SurfaceRef &) override { calls.push_back("retire"); }
    void traceAtlasRefresh(const ContentHandle &, const AtlasSlot &, const AtlasSlotRequest &, bool, bool) override {}

    size_t count(const std::string &prefix) const {
        size_t result = 0;
        for (const auto &call : calls) {
            result += call.rfind(prefix, 0) == 0 ? 1 : 0;
        }
        return result;
    }

private:
    std::vector<std::function<void(bool)>> pending_;
};

/// One frame's update with `contents` drawn and admitted.
void update(ContentAtlases &atlases, RecordingContents &backend, const std::vector<ContentHandle> &contents) {
    backend.calls.clear();
    atlases.beginFrameDirty();
    atlases.beginFrame();
    for (const auto &content : contents) {
        atlases.frameContents().push_back(content);
        atlases.atlasContents().insert(content);
    }
    atlases.update(1, 8192, nullptr, backend);
}

const AtlasSlot *sharedSlot(const ContentAtlases &atlases, const ContentHandle &content) {
    const auto &atlas = atlases.atlas(AtlasKind::ColorLow);
    const auto found = atlas.indices.find(content);
    return found == atlas.indices.end() ? nullptr : &atlas.slots[found->second];
}

// A small content takes a shared slot in a new atlas and is rasterized once; the next frame keeps
// it; an invalidation rasterizes it again in place.
void sharedSlotIsKeptUntilInvalidated() {
    ContentAtlases atlases;
    RecordingContents backend;
    const auto content = backend.make({40, 30});
    update(atlases, backend, {content});
    CHECK(backend.count("allocate") == 1);
    CHECK(backend.count("rasterize") == 1);
    const auto *slot = sharedSlot(atlases, content);
    CHECK(slot && slot->valid && slot->contentSize.width == 40);
    update(atlases, backend, {content});
    CHECK(backend.calls.empty());
    atlases.noteDirty(content);
    update(atlases, backend, {content});
    CHECK(backend.count("allocate") == 0 && backend.count("rasterize") == 1);
    CHECK(sharedSlot(atlases, content)->valid);
}

// A content no longer drawn keeps its slot; a failed rasterization leaves the slot invalid and the
// content pending for the next frame.
void undrawnContentKeepsItsSlot() {
    ContentAtlases atlases;
    RecordingContents backend;
    const auto drawn = backend.make({40, 30});
    const auto other = backend.make({20, 20});
    update(atlases, backend, {drawn, other});
    backend.calls.clear();
    atlases.beginFrameDirty();
    atlases.beginFrame();
    atlases.frameContents() = {drawn, other};
    atlases.atlasContents().insert(drawn);
    atlases.update(1, 8192, nullptr, backend);
    CHECK(backend.calls.empty());
    CHECK(sharedSlot(atlases, other) && sharedSlot(atlases, other)->valid);
    backend.rasterizes = false;
    atlases.noteDirty(drawn);
    update(atlases, backend, {drawn});
    CHECK(!sharedSlot(atlases, drawn)->valid);
    backend.rasterizes = true;
    update(atlases, backend, {drawn});
    CHECK(backend.count("rasterize") == 1 && sharedSlot(atlases, drawn)->valid);
}

// Contents that outgrow the atlas move it to a larger one: the old one is copied and retired, and
// only the new content is rasterized.
void atlasGrowsKeepingItsSlots() {
    ContentAtlases atlases;
    RecordingContents backend;
    const auto first = backend.make({600, 600});
    update(atlases, backend, {first});
    const size_t firstSize = atlases.atlas(AtlasKind::ColorLow).surface->description().allocatedWidth;
    const auto second = backend.make({1000, 1000});
    update(atlases, backend, {first, second});
    const auto &atlas = atlases.atlas(AtlasKind::ColorLow);
    CHECK(atlas.surface->description().allocatedWidth > firstSize);
    CHECK(backend.count("copy") == 1 && backend.count("retire") == 1);
    CHECK(backend.count("rasterize") == 1);
    CHECK(sharedSlot(atlases, first)->valid && sharedSlot(atlases, second)->valid);
}

// A content too large for the shared atlas takes a dedicated surface of its slot size; one that
// renders by region takes a window over what its draws read, and a moved window keeps the pixels
// both hold and rasterizes only the bands it adds.
void largeContentsTakeDedicatedSurfaces() {
    ContentAtlases atlases;
    RecordingContents backend;
    const auto whole = backend.make({5000, 100});
    update(atlases, backend, {whole});
    const auto &atlas = atlases.atlas(AtlasKind::ColorLow);
    CHECK(atlas.dedicated.count(whole) == 1 && atlas.dedicated.at(whole).slot.valid);
    CHECK(backend.count("rasterize") == 1);

    const auto regional = backend.make({20000, 200}, true);
    backend.calls.clear();
    atlases.beginFrameDirty();
    atlases.beginFrame();
    atlases.frameContents() = {regional};
    atlases.atlasContents().insert(regional);
    atlases.contentRegions()[regional] = Rect{100, 0, 500, 200};
    atlases.update(1, 8192, nullptr, backend);
    const auto &window = atlas.dedicated.at(regional).window;
    CHECK(window.size.width < 20000 && window.origin.x <= 100 && window.origin.x + window.size.width >= 600);
    CHECK(backend.count("rasterize") == 1);
    CHECK(std::find_if(backend.calls.begin(), backend.calls.end(), [](const std::string &call) {
        return call.find("region") != std::string::npos;
    }) != backend.calls.end());
    // The whole content, not drawn this frame and not admitted, drops its surface.
    CHECK(backend.count("retire") == 1);

    // The draws move beyond the window: it moves, keeping the overlap.
    backend.calls.clear();
    atlases.beginFrameDirty();
    atlases.beginFrame();
    atlases.frameContents() = {regional};
    atlases.atlasContents().insert(regional);
    atlases.contentRegions()[regional] = Rect{window.origin.x + window.size.width - 100, 0, 500, 200};
    atlases.update(1, 8192, nullptr, backend);
    CHECK(backend.count("move") == 1);
    CHECK(backend.count("rasterize") >= 1);
    CHECK(atlas.dedicated.at(regional).slot.valid);
}

// A dedicated surface that cannot be allocated leaves its content undrawn and retried.
void failedDedicatedAllocationRetries() {
    ContentAtlases atlases;
    RecordingContents backend;
    backend.allocationLimit = 4096;
    const auto huge = backend.make({6000, 100});
    update(atlases, backend, {huge});
    CHECK(atlases.atlas(AtlasKind::ColorLow).dedicated.count(huge) == 0);
    CHECK(backend.count("rasterize") == 0);
    backend.allocationLimit = 1 << 20;
    update(atlases, backend, {huge});
    CHECK(atlases.atlas(AtlasKind::ColorLow).dedicated.count(huge) == 1);
}

// Reusing free space in the same atlas skips zero clears when rasterization overwrites the whole slot.
void fullOverwriteSkipsReusedSlotClears() {
    ContentAtlases atlases;
    RecordingContents backend;
    backend.overwritesFullSlot = true;
    const auto first = backend.make({100, 100});
    const auto second = backend.make({100, 100});
    const auto third = backend.make({100, 100});
    const auto fourth = backend.make({100, 100});
    update(atlases, backend, {first, second});
    CHECK(backend.count("allocate") == 1);
    update(atlases, backend, {first, third});
    CHECK(backend.count("allocate") == 0);
    CHECK(backend.count("clear") == 0);
    CHECK(backend.count("rasterize") == 1);

    backend.overwritesFullSlot = false;
    update(atlases, backend, {first, fourth});
    CHECK(backend.count("allocate") == 0);
    CHECK(backend.count("clear") == 1);
    CHECK(backend.count("rasterize") == 1);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"sharedSlotIsKeptUntilInvalidated", sharedSlotIsKeptUntilInvalidated},
        {"undrawnContentKeepsItsSlot", undrawnContentKeepsItsSlot},
        {"atlasGrowsKeepingItsSlots", atlasGrowsKeepingItsSlots},
        {"largeContentsTakeDedicatedSurfaces", largeContentsTakeDedicatedSurfaces},
        {"failedDedicatedAllocationRetries", failedDedicatedAllocationRetries},
        {"fullOverwriteSkipsReusedSlotClears", fullOverwriteSkipsReusedSlotClears},
    });
}
