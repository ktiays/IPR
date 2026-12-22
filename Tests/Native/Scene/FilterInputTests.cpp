//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Filter input defaults, render copies, and change notifications.

#include "Rendering/SceneCommit.h"
#include "Scene/BlurFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/LuminanceColorMapFilter.h"
#include "Scene/Layer.h"
#include <cmath>
#include <limits>
#include <thread>

#include "Support/TestSupport.h"

namespace {

void testGaussianBlurDefaults() {
    ipr::BlurFilter blur;
    CHECK(blur.radius() == 8);
    CHECK(!blur.inputBounds());
    CHECK(!blur.hardEdges());
    CHECK(!blur.normalizesEdges());
    CHECK(blur.quality() == ipr::BlurQuality::Default);
    CHECK(blur.intermediateBitDepth() == ipr::BlurIntermediateBitDepth::Default);
}

void testGaussianBlurInputsChangeAndCopy() {
    auto blur = std::make_shared<ipr::BlurFilter>();
    unsigned changes = 0;
    blur->setChangeHandler([&] { changes += 1; });
    CHECK(blur->setInputBounds(ipr::Rect(1, 2, 30, 40)));
    CHECK(blur->setHardEdges(true));
    CHECK(blur->setNormalizesEdges(true));
    CHECK(blur->setQuality(ipr::BlurQuality::High));
    CHECK(blur->setIntermediateBitDepth(ipr::BlurIntermediateBitDepth::Medium));
    CHECK(changes == 5);
    // An unchanged value reports no change; a non-finite rectangle is rejected.
    CHECK(!blur->setHardEdges(true));
    CHECK(!blur->setInputBounds(ipr::Rect(0, 0, std::numeric_limits<double>::infinity(), 1)));
    CHECK(changes == 5);
    CHECK(blur->inputBounds() == ipr::Rect(1, 2, 30, 40));

    const auto copy = std::dynamic_pointer_cast<ipr::BlurFilter>(blur->makeCopy());
    CHECK(copy != nullptr);
    CHECK(copy->renderID() == blur->renderID());
    CHECK(copy->inputBounds() == blur->inputBounds());
    CHECK(copy->hardEdges() && copy->normalizesEdges());
    CHECK(copy->quality() == ipr::BlurQuality::High);
    CHECK(copy->intermediateBitDepth() == ipr::BlurIntermediateBitDepth::Medium);

    ipr::BlurFilter target;
    target.copyParameters(*blur);
    CHECK(target.inputBounds() == blur->inputBounds() && target.quality() == ipr::BlurQuality::High);
    CHECK(blur->setInputBounds(std::nullopt));
    CHECK(!blur->inputBounds());
}

void testColorMatrixPremultipliedValues() {
    auto filter = std::make_shared<ipr::ColorMatrixFilter>();
    CHECK(!filter->premultipliedValues());
    unsigned changes = 0;
    filter->setChangeHandler([&] { changes += 1; });
    CHECK(filter->setPremultipliedValues(true));
    CHECK(!filter->setPremultipliedValues(true));
    CHECK(changes == 1);
    const auto copy = std::dynamic_pointer_cast<ipr::ColorMatrixFilter>(filter->makeCopy());
    CHECK(copy && copy->premultipliedValues());
}

void testDisplacementOffset() {
    auto filter = std::make_shared<ipr::DisplacementMapFilter>();
    CHECK(filter->offset() == ipr::Point{});
    unsigned changes = 0;
    filter->setChangeHandler([&] { changes += 1; });
    CHECK(filter->setOffset({0.5, -0.25}));
    CHECK(!filter->setOffset({std::nan(""), 0}));
    CHECK(changes == 1);
    const auto copy = std::dynamic_pointer_cast<ipr::DisplacementMapFilter>(filter->makeCopy());
    CHECK(copy && copy->offset() == ipr::Point({0.5, -0.25}));
}

class ThreadAffineColorMap final : public ipr::ImageSource {
public:
    explicit ThreadAffineColorMap(bool fails = false) : fails_(fails) {}
    ipr::Size pixelSize() const override { return {4, 1}; }
    bool rasterize(size_t width, size_t height, ipr::Size, std::vector<uint8_t> &pixels) const override {
        ++rasterizations;
        if (fails_ || std::this_thread::get_id() != owner_) {
            return false;
        }
        pixels.assign(width * height * 4, 0);
        for (size_t x = 0; x < 4; ++x) {
            const uint8_t value = static_cast<uint8_t>(20 + x * 40);
            pixels[x * 4 + 0] = value;
            pixels[x * 4 + 1] = value;
            pixels[x * 4 + 2] = value;
            pixels[x * 4 + 3] = 255;
        }
        return true;
    }
    bool rasterizesOnOwningThread() const override { return true; }

    mutable size_t rasterizations = 0;

private:
    bool fails_;
    std::thread::id owner_ = std::this_thread::get_id();
};

void testLuminanceColorMapInputsAndCommit() {
    auto filter = std::make_shared<ipr::LuminanceColorMapFilter>();
    CHECK(filter->colorMap() == nullptr);
    CHECK(filter->amount() == 0.0);
    CHECK(filter->overlayOpacity() == 0.0);
    CHECK(filter->addWhite() == 0.0);
    CHECK(!filter->addColor().has_value());
    CHECK(!filter->isIdentity());
    CHECK(!filter->generatesPixelsWithoutInput());
    CHECK(filter->allowsRasterCaching());
    CHECK(filter->allowsDeferredReordering());
    CHECK(filter->evaluatesPerPixel());

    unsigned changes = 0;
    filter->setChangeHandler([&] { changes += 1; });
    auto map = std::make_shared<ThreadAffineColorMap>();
    CHECK(filter->setColorMap(map));
    CHECK(!filter->generatesPixelsWithoutInput());
    CHECK(filter->setAmount(0.5));
    CHECK(filter->generatesPixelsWithoutInput());
    CHECK(filter->setOverlayOpacity(0.4));
    CHECK(filter->setAddWhite(0.3));
    CHECK(filter->setAddColor(ipr::Color{0.2f, 0.4f, 0.6f, 0.5f}));
    CHECK(changes == 5);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    CHECK(!filter->setAmount(nan));
    CHECK(!filter->setOverlayOpacity(inf));
    CHECK(!filter->setAddWhite(-inf));
    CHECK(!filter->setAddColor(ipr::Color{static_cast<float>(nan), 0, 0, 1}));
    CHECK(changes == 5);

    ipr::LuminanceColorMapFilter cloned;
    cloned.copyParameters(*filter);
    CHECK(cloned.colorMap() == map && cloned.amount() == 0.5 && cloned.overlayOpacity() == 0.4 && cloned.addWhite() == 0.3);
    CHECK(cloned.addColor() == (ipr::Color{0.2f, 0.4f, 0.6f, 0.5f}));

    // Off-thread commit resolves owning-thread ImageSource once into an off-thread snapshot.
    auto root = std::make_shared<ipr::Layer>();
    auto layer = std::make_shared<ipr::Layer>();
    layer->setBounds({0, 0, 10, 10});
    layer->setFilters({filter});
    root->addSublayer(layer);

    ipr::rendering::SceneCommitBuilder builder;
    builder.setSharesModelObjects(false);
    ipr::rendering::RenderTree tree;
    tree.apply(*builder.build(root));
    CHECK(map->rasterizations == 1);

    const auto renderRoot = tree.root();
    const auto committed = std::dynamic_pointer_cast<ipr::LuminanceColorMapFilter>(renderRoot->sublayers()[0]->filters()[0]);
    CHECK(committed != nullptr);
    CHECK(committed->colorMap() != nullptr && committed->colorMap() != map);
    std::vector<uint8_t> pixels;
    bool okOffThread = false;
    std::thread renderThread([&] {
        okOffThread = committed->colorMap()->rasterize(4, 1, {4, 1}, pixels);
    });
    renderThread.join();
    CHECK(okOffThread && pixels.size() == 16 && pixels[4] == 60);

    // Unresolvable owning-thread source produces an unavailable filter placeholder rather than leaking the model source.
    CHECK(filter->setColorMap(std::make_shared<ThreadAffineColorMap>(true)));
    tree.apply(*builder.build(root));
    CHECK(!renderRoot->sublayers()[0]->filters().empty());
    CHECK(std::dynamic_pointer_cast<ipr::LuminanceColorMapFilter>(renderRoot->sublayers()[0]->filters()[0]) == nullptr);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"testGaussianBlurDefaults", testGaussianBlurDefaults},
        {"testGaussianBlurInputsChangeAndCopy", testGaussianBlurInputsChangeAndCopy},
        {"testColorMatrixPremultipliedValues", testColorMatrixPremultipliedValues},
        {"testDisplacementOffset", testDisplacementOffset},
        {"testLuminanceColorMapInputsAndCommit", testLuminanceColorMapInputsAndCommit},
    });
}
