//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Support/WebGPUTestSupport.h"
#include "Path/Path.h"
#include "Scene/AlphaSmoothThresholdFilter.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/BackdropLayer.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include "Scene/BlurFilter.h"
#include "Scene/ChromaticAberrationFilter.h"
#include "Scene/LuminanceColorMapFilter.h"
#include "Scene/LuminanceCurveMapFilter.h"
#include "Scene/MeshTransform.h"
#include "Scene/OpacityPairFilter.h"
#include "Scene/PortalLayer.h"
#include "Scene/ColorBrightnessFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/ImageContent.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/VariableBlurFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/GradientLayer.h"
#include "Scene/SDFLayer.h"
#include "Scene/SDFEffect.h"
#include "Scene/ShapeLayer.h"
#include "Rendering/GradientDraw.h"
#include "Rendering/HalfPrecision.h"
#include "WebGPU/LayerRenderer.h"
#include <array>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <algorithm>
#include <memory>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

using namespace ipr;
using namespace ipr::webgpu;
using iprtest::requireNoDeviceErrors;
using iprtest::sharedDevice;

namespace {

/// A renderer drawing into a BGRA8 texture at scale 1 (64 × 64 by default).
struct Fixture {
    std::shared_ptr<Device> device{&sharedDevice(), [](Device *) {}};
    std::shared_ptr<TextureOutput> output;
    webgpu::LayerRenderer renderer{device};
    std::shared_ptr<Layer> root;

    explicit Fixture(uint32_t width = 64, uint32_t height = 64)
        : output(std::make_shared<TextureOutput>(*device, width, height)),
          root(layer(Rect(0, 0, width, height))) {
        renderer.setRenderScale(1);
        renderer.setLayer(root);
        renderer.setOutput(output);
    }

    static std::shared_ptr<Layer> layer(Rect frame, std::optional<Color> background = std::nullopt) {
        auto result = std::make_shared<Layer>();
        result->setFrame(frame);
        if (background) {
            result->setBackgroundColor(*background);
        }
        return result;
    }

    /// Renders a frame and reads the output back.
    TextureContents render() {
        CHECK(renderer.renderIfNeeded());
        auto contents = iprtest::readTexture(*device, *output->texture());
        iprtest::require(contents.has_value(), "the output could not be read back");
        return std::move(*contents);
    }
};

bool near(const TextureContents &contents, uint32_t x, uint32_t y, std::array<int, 4> bgra, int tolerance = 2) {
    const uint8_t *texel = contents.texel(x, y);
    for (size_t channel = 0; channel < 4; ++channel) {
        if (std::abs(static_cast<int>(texel[channel]) - bgra[channel]) > tolerance) {
            std::fprintf(stderr, "texel (%u, %u) is %d %d %d %d (BGRA), expected %d %d %d %d\n", x, y, texel[0], texel[1], texel[2],
                texel[3], bgra[0], bgra[1], bgra[2], bgra[3]);
            return false;
        }
    }
    return true;
}

void testEmptyRootClearsTheOutput() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    // A first frame paints the output, so the empty frame's clear is visible.
    fixture.root->setBackgroundColor({1, 0, 0, 1});
    fixture.render();
    fixture.root->setBackgroundColor({0, 0, 0, 0});
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 0, 0, {0, 0, 0, 0}));
    CHECK(near(contents, 63, 63, {0, 0, 0, 0}));
    CHECK_EQUAL(fixture.renderer.submittedFrameCount(), 2u);
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testSolidLayersCompositeInOrder() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    fixture.root->addSublayer(Fixture::layer(Rect(8, 8, 24, 24), Color{1, 0, 0, 1}));
    auto blue = Fixture::layer(Rect(16, 16, 24, 24), Color{0, 0, 1, 1});
    blue->setOpacity(0.5);
    fixture.root->addSublayer(blue);
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 2, 2, {255, 255, 255, 255}));
    CHECK(near(contents, 10, 10, {0, 0, 255, 255}));
    // Half blue over red, and over white.
    CHECK(near(contents, 20, 20, {128, 0, 128, 255}));
    CHECK(near(contents, 36, 36, {255, 128, 128, 255}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

void testRoundedBackgroundIsClipped() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    auto rounded = Fixture::layer(Rect(16, 16, 32, 32), Color{0, 1, 0, 1});
    rounded->setCornerRadius(8);
    fixture.root->addSublayer(rounded);
    const TextureContents contents = fixture.render();
    // The corner texel lies outside the arc and shows the root; the middle is the layer's color.
    CHECK(near(contents, 16, 16, {255, 255, 255, 255}));
    CHECK(near(contents, 32, 32, {0, 255, 0, 255}));
    CHECK(near(contents, 16, 32, {0, 255, 0, 255}));
    requireNoDeviceErrors(errors);
}

void testGroupOpacityDrawsOffscreen() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    // A translucent parent of two overlapping opaque layers: the group is drawn offscreen and
    // composited once, so the overlap is no darker than either layer.
    auto group = Fixture::layer(Rect(0, 0, 64, 64));
    group->setOpacity(0.5);
    group->addSublayer(Fixture::layer(Rect(0, 0, 32, 32), Color{1, 0, 0, 1}));
    group->addSublayer(Fixture::layer(Rect(16, 0, 32, 32), Color{1, 0, 0, 1}));
    fixture.root->addSublayer(group);
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 8, 8, {0, 0, 128, 128}));
    CHECK(near(contents, 24, 8, {0, 0, 128, 128}));
    CHECK(near(contents, 8, 48, {0, 0, 0, 0}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

/// A filter no registry knows: an external filter, which WebGPU does not run yet.
class ExternalFilter final : public Filter {
public:
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<ExternalFilter>(*this); }
};

void testUnsupportedFeaturesFailVisibly() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 1});
    layer->setFilters({std::make_shared<ExternalFilter>()});
    fixture.root->addSublayer(layer);
    {
        // The report is expected; keep it out of the test's output.
        ScopedDiagnosticSink sink([](const Diagnostic &) {});
        fixture.render();
    }
    CHECK(fixture.renderer.unsupportedFeatures().count("external filters") == 1);
    // The frame is still submitted, and WebGPU saw no misuse.
    CHECK_EQUAL(fixture.renderer.submittedFrameCount(), 1u);
    requireNoDeviceErrors(errors);
}

void testPathShadowSamplesCoreMask() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    // Core reduces and blurs the mask (`blurredPathShadowMask`); the backend stores and samples it.
    auto shadowed = Fixture::layer(Rect(8, 16, 32, 32), Color{0, 0, 1, 1});
    shadowed->setShadowOpacity(1);
    shadowed->setShadowRadius(2);
    shadowed->setShadowOffset({20, 0});
    shadowed->setShadowPath(Path::ellipse(Rect(0, 0, 32, 32)).data());
    fixture.root->addSublayer(shadowed);
    const TextureContents contents = fixture.render();
    // The layer over its shadow; the shadow's ellipse (centre (44, 32), radius 16) beside it, its edge,
    // and nothing beyond.
    CHECK(near(contents, 20, 32, {255, 0, 0, 255}));
    CHECK(contents.texel(54, 32)[3] > 200);
    const uint8_t edge = contents.texel(60, 32)[3];
    CHECK(edge > 30 && edge < 225);
    CHECK(near(contents, 60, 4, {0, 0, 0, 0}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

std::shared_ptr<Layer> shadowedLayer(Rect frame, double cornerRadius) {
    auto layer = Fixture::layer(frame, Color{0, 0, 1, 1});
    layer->setCornerRadius(cornerRadius);
    layer->setShadowOpacity(1);
    layer->setShadowRadius(2);
    layer->setShadowOffset({8, 8});
    layer->setShadowPathIsBounds(true);
    return layer;
}

void testRectangleShadowIsDrawn() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->addSublayer(shadowedLayer(Rect(8, 8, 32, 32), 0));
    const TextureContents contents = fixture.render();
    // The layer over its shadow, the shadow beside it (4 pixels inside its blurred edge), its edge, and
    // nothing beyond.
    CHECK(near(contents, 20, 20, {255, 0, 0, 255}));
    CHECK(contents.texel(44, 44)[3] > 200);
    const uint8_t edge = contents.texel(48, 30)[3];
    CHECK(edge > 30 && edge < 225);
    CHECK(near(contents, 60, 60, {0, 0, 0, 0}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testRoundedShadowFollowsCorners() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    // A 6-point corner keeps the analytic form: twice the reach (2.8σ plus the continuous corner's 1.53 ×
    // 6) fits the 32-point bounds (`shadowGeometry`).
    fixture.root->addSublayer(shadowedLayer(Rect(8, 8, 32, 32), 6));
    const TextureContents contents = fixture.render();
    CHECK(contents.texel(44, 30)[3] > 200);
    // The shadow's lower-right corner is rounded: its corner pixel is nearly clear.
    CHECK(contents.texel(47, 47)[3] < 60);
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testPunchoutShadowLeavesTheLayerArea() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    // No background: only the shadow draws, punched out where the layer is.
    auto layer = Fixture::layer(Rect(16, 16, 32, 32));
    layer->setCornerRadius(4);
    layer->setShadowOpacity(1);
    layer->setShadowRadius(2);
    layer->setShadowPathIsBounds(true);
    layer->setPunchoutShadow(true);
    // The default shadow offset is (0, -3); zeroing it centers the blur halo on the edge.
    layer->setShadowOffset({0, 0});
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    // Punched out over the layer; outside it, the blur falls off from about half at the edge.
    CHECK(near(contents, 32, 32, {0, 0, 0, 0}));
    const uint8_t halo = contents.texel(32, 48)[3];
    CHECK(halo > 60 && halo < 160);
    CHECK(contents.texel(32, 51)[3] > 5);
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testRotatedLayerIsProjected() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto rotated = Fixture::layer(Rect(16, 16, 32, 32), Color{0, 0, 1, 1});
    rotated->setTransform(Transform3D::rotation(M_PI / 4, 0, 0, 1));
    fixture.root->addSublayer(rotated);
    const TextureContents contents = fixture.render();
    // A diamond about (32, 32) reaching 22.6 points along each axis: it covers a pixel above the
    // unrotated square and leaves the square's old corner empty.
    CHECK(near(contents, 32, 32, {255, 0, 0, 255}));
    CHECK(near(contents, 32, 12, {255, 0, 0, 255}));
    CHECK(near(contents, 17, 17, {0, 0, 0, 0}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

/// A `size` × `size` image of four premultiplied quadrants: red, green, blue and half-transparent white.
class QuadrantImage final : public ImageSource {
public:
    explicit QuadrantImage(double size) : size_(size) {}
    Size pixelSize() const override { return {size_, size_}; }
    bool rasterize(size_t width, size_t height, Size contentSize, std::vector<uint8_t> &pixels) const override {
        pixels.resize(width * height * 4);
        for (size_t y = 0; y < height; ++y) {
            for (size_t x = 0; x < width; ++x) {
                const bool right = x >= contentSize.width / 2;
                const bool bottom = y >= contentSize.height / 2;
                // BGRA, premultiplied.
                const std::array<uint8_t, 4> color = !bottom ? (right ? std::array<uint8_t, 4>{0, 255, 0, 255} : std::array<uint8_t, 4>{0, 0, 255, 255})
                                                             : (right ? std::array<uint8_t, 4>{128, 128, 128, 128} : std::array<uint8_t, 4>{255, 0, 0, 255});
                std::copy(color.begin(), color.end(), pixels.begin() + (y * width + x) * 4);
            }
        }
        return true;
    }

private:
    double size_;
};

void testImageContentDrawsFromTheAtlas() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto image = Fixture::layer(Rect(16, 16, 32, 32));
    image->setContent(std::make_shared<ImageContent>(std::make_shared<QuadrantImage>(32)));
    fixture.root->addSublayer(image);
    TextureContents contents = fixture.render();
    // The quadrants, each sampled away from the edges between them.
    CHECK(near(contents, 22, 22, {0, 0, 255, 255}));
    CHECK(near(contents, 42, 22, {0, 255, 0, 255}));
    CHECK(near(contents, 22, 42, {255, 0, 0, 255}));
    CHECK(near(contents, 42, 42, {128, 128, 128, 128}));
    CHECK(near(contents, 8, 8, {0, 0, 0, 0}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    // A second frame draws the image from its slot again, without rasterizing it.
    image->setPosition({40, 40});
    contents = fixture.render();
    CHECK(near(contents, 30, 30, {0, 0, 255, 255}));
    CHECK(near(contents, 50, 50, {128, 128, 128, 128}));
    requireNoDeviceErrors(errors);
}

std::shared_ptr<ShapeLayer> shape(Rect frame, const Path &path) {
    auto layer = std::make_shared<ShapeLayer>();
    layer->setFrame(frame);
    layer->setPath(path.data());
    return layer;
}

void testFilledPathIsRasterized() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto circle = shape(Rect(16, 16, 32, 32), Path::ellipse(Rect(0, 0, 32, 32)));
    circle->setFillColor({1, 0, 0, 1});
    fixture.root->addSublayer(circle);
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 32, 32, {0, 0, 255, 255}));
    CHECK(near(contents, 32, 18, {0, 0, 255, 255}));
    // The bounds' corner lies outside the circle.
    CHECK(near(contents, 17, 17, {0, 0, 0, 0}));
    // The pixel at the circle's 45° point, (32 - 16/√2, 32 - 16/√2) = (20.69, 20.69), is about half
    // covered: its center lies 0.26 points outside the edge.
    const uint8_t alpha = contents.texel(20, 20)[3];
    CHECK(alpha > 40 && alpha < 160);
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testStrokeIsDrawnOverFill() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto square = shape(Rect(16, 16, 32, 32), Path::rectangle(Rect(4, 4, 24, 24)));
    square->setFillColor({1, 0, 0, 1});
    square->setStrokeColor({0, 0, 1, 1});
    path::StrokeStyle style;
    style.width = 4;
    square->setStroke(style);
    fixture.root->addSublayer(square);
    const TextureContents contents = fixture.render();
    // The fill inside, the 4-point stroke centered on the square's edge, nothing outside it.
    CHECK(near(contents, 32, 32, {0, 0, 255, 255}));
    CHECK(near(contents, 20, 32, {255, 0, 0, 255}));
    CHECK(near(contents, 23, 32, {0, 0, 255, 255}));
    CHECK(near(contents, 17, 32, {0, 0, 0, 0}));
    requireNoDeviceErrors(errors);
}

void testTranslucentPathUsesTheHighPrecisionAtlas() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto circle = shape(Rect(16, 16, 32, 32), Path::ellipse(Rect(0, 0, 32, 32)));
    circle->setFillColor({0, 1, 0, 0.5f});
    fixture.root->addSublayer(circle);
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 32, 32, {0, 128, 0, 128}));
    CHECK(near(contents, 17, 17, {0, 0, 0, 0}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testCornerMaskClipsSublayers() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    // A rounded container clipping a sublayer that overflows it.
    auto container = Fixture::layer(Rect(8, 8, 48, 48));
    container->setCornerRadius(12);
    container->setClipToBounds(true);
    container->addSublayer(Fixture::layer(Rect(-8, -8, 64, 64), Color{1, 0, 0, 1}));
    container->addSublayer(Fixture::layer(Rect(24, 24, 16, 16), Color{0, 0, 1, 1}));
    fixture.root->addSublayer(container);
    const TextureContents contents = fixture.render();
    // The container's corner pixels show the root (outside the 12-point arcs); inside it the
    // sublayers show, the blue one at (32, 32) over the red; the overflow outside it is clipped.
    CHECK(near(contents, 8, 8, {255, 255, 255, 255}));
    CHECK(near(contents, 55, 55, {255, 255, 255, 255}));
    CHECK(near(contents, 40, 40, {255, 0, 0, 255}));
    CHECK(near(contents, 30, 30, {0, 0, 255, 255}));
    CHECK(near(contents, 12, 32, {0, 0, 255, 255}));
    CHECK(near(contents, 4, 32, {255, 255, 255, 255}));
    CHECK(near(contents, 32, 60, {255, 255, 255, 255}));
    // Only one child crosses the curved corners (the inner blue square lies strictly inside),
    // so WebGPU clips per entry in-pass without a corner-mask save/restore split.
    CHECK_EQUAL(fixture.renderer.cornerMaskCount(), 0u);
    CHECK(fixture.renderer.unsupportedFeatures().empty());

    // When a second child also crosses the curved corner boundary, the packed corner-mask path runs.
    container->addSublayer(Fixture::layer(Rect(24, 24, 32, 32), Color{0, 1, 0, 1}));
    const TextureContents masked = fixture.render();
    CHECK(near(masked, 8, 8, {255, 255, 255, 255}));
    CHECK(near(masked, 55, 55, {255, 255, 255, 255}));
    CHECK(near(masked, 40, 40, {0, 255, 0, 255}));
    CHECK(near(masked, 30, 30, {0, 0, 255, 255}));
    CHECK(near(masked, 32, 60, {255, 255, 255, 255}));
    CHECK_GREATER(fixture.renderer.cornerMaskCount(), 0u);
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

std::shared_ptr<ColorMatrixFilter> swapRedAndBlue() {
    auto filter = std::make_shared<ColorMatrixFilter>();
    ColorMatrix matrix;
    matrix.m11 = 0;
    matrix.m13 = 1;
    matrix.m31 = 1;
    matrix.m33 = 0;
    filter->setColorMatrix(matrix);
    return filter;
}

void testColorMatrixFilterMapsColors() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 1});
    layer->setFilters({swapRedAndBlue()});
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 32, 32, {255, 0, 0, 255}));
    CHECK(near(contents, 8, 8, {0, 0, 0, 0}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testColorMatrixFilterOnAGroup() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto group = Fixture::layer(Rect(8, 8, 48, 48));
    group->addSublayer(Fixture::layer(Rect(0, 0, 24, 48), Color{1, 0, 0, 1}));
    group->addSublayer(Fixture::layer(Rect(24, 0, 24, 48), Color{0, 1, 0, 1}));
    group->setFilters({swapRedAndBlue()});
    fixture.root->addSublayer(group);
    const TextureContents contents = fixture.render();
    // Red becomes blue; green stays green.
    CHECK(near(contents, 16, 32, {255, 0, 0, 255}));
    CHECK(near(contents, 48, 32, {0, 255, 0, 255}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testAlphaThresholdPaintsAboveTheThreshold() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 0.6f});
    auto threshold = std::make_shared<AlphaThresholdFilter>();
    threshold->setAmount(0.5);
    threshold->setColor({0, 1, 0, 1});
    layer->setFilters({threshold});
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 32, 32, {0, 255, 0, 255}));
    CHECK(near(contents, 8, 8, {0, 0, 0, 0}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testBrightnessBrightens() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{0.4f, 0.4f, 0.4f, 1});
    auto brightness = std::make_shared<ColorBrightnessFilter>();
    brightness->setAmount(0.2);
    layer->setFilters({brightness});
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    // 0.4 + 0.2 = 0.6 on each channel: 153.
    CHECK(near(contents, 32, 32, {153, 153, 153, 255}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testOpacityPairCompensates() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 0.5f});
    auto pair = std::make_shared<OpacityPairFilter>();
    pair->setAmount(0.5);
    layer->setFilters({pair});
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    // (0.5, 0, 0, 0.5) × (1 − 0.5) / (1 − 0.5 × 0.5) = a third of full red at a third alpha.
    CHECK(near(contents, 32, 32, {0, 0, 85, 85}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testSmoothThresholdGain() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 0.5f});
    auto threshold = std::make_shared<AlphaSmoothThresholdFilter>();
    threshold->setStart(0.25);
    threshold->setEnd(0.75);
    threshold->setAmount(0.5);
    threshold->setColor({0, 0, 1, 1});
    layer->setFilters({threshold});
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    // Alpha 0.5 lies halfway through [0.25, 0.75]; the gain at an amount of one half is linear: half blue.
    CHECK(near(contents, 32, 32, {128, 0, 0, 128}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testLuminanceCurveMapAndSaturation() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 1});
    auto saturate = std::make_shared<ColorMatrixFilter>();
    saturate->setColorMatrix(ColorMatrix::saturation(0.0f));
    auto curve = std::make_shared<LuminanceCurveMapFilter>(std::array<double, 4>{0.6, 0.6, 0.6, 0.6}, 0.5);
    layer->setFilters({saturate, curve});
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    // Red desaturated to luma 0.2126, then mixed halfway toward constant curve 0.6 -> 0.4063 (104).
    CHECK(near(contents, 32, 32, {104, 104, 104, 255}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testBackdropLuminanceCurveColorMatrix() {
    // Keep a zero-amount curve in the reference chain. It passes its input surface through and
    // separates the two operations without changing capture geometry or blending.
    struct PassThroughCurve final : LuminanceCurveMapFilter {
        bool isIdentity() const override { return false; }
    };

    const auto render = [](bool separate, float alpha, double curveAmount, bool blurs = false) {
        Fixture fixture(83, 65);
        fixture.root->setBackgroundColor({0.1f, 0.25f, 0.7f, alpha});
        for (int stripe = 0; stripe < 17; ++stripe) {
            const float value = stripe / 16.0f;
            fixture.root->addSublayer(
                Fixture::layer({stripe * 5.0, 0, 5, 65}, Color{value, 1 - value, 0.32f, alpha})
            );
        }
        auto curve = std::make_shared<LuminanceCurveMapFilter>(
            std::array<double, 4>{0.06, 0.94, 0.3, 0.85}, curveAmount
        );
        auto matrix = std::make_shared<ColorMatrixFilter>();
        matrix->setColorMatrix(ColorMatrix::saturation(1.6f));
        auto backdrop = std::make_shared<BackdropLayer>();
        backdrop->setFrame({2, 3, 77, 59});
        backdrop->setScale(1);
        backdrop->setAllowsInPlaceFiltering(false);
        std::vector<std::shared_ptr<Filter>> filters{curve};
        if (separate) {
            filters.push_back(std::make_shared<PassThroughCurve>());
        }
        filters.push_back(matrix);
        if (blurs) {
            auto blur = std::make_shared<BlurFilter>();
            blur->setRadius(12);
            blur->setNormalizesEdges(true);
            filters.push_back(blur);
        }
        backdrop->setFilters(std::move(filters));
        fixture.root->addSublayer(backdrop);
        return fixture.render().bytes;
    };
    const auto withinTolerance = [](const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, int tolerance) {
        if (a.size() != b.size()) {
            return false;
        }
        int maxDiff = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            maxDiff = std::max(maxDiff, std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])));
        }
        if (maxDiff > tolerance) {
            std::fprintf(stderr, "max channel diff %d exceeds tolerance %d\n", maxDiff, tolerance);
            return false;
        }
        return true;
    };
    const auto errors = sharedDevice().errorCount();
    for (float alpha : {0.5f, 1.0f}) {
        for (double amount : {0.0, 0.65}) {
            // The fused shader keeps full float precision between stages, while the separated path
            // quantizes through an intermediate UNORM8 texture before applying the 1.6x saturation
            // matrix (and, when blurred, edge normalization at alpha = 0.5).
            CHECK(withinTolerance(render(false, alpha, amount), render(true, alpha, amount), 1));
            CHECK(withinTolerance(render(false, alpha, amount, true), render(true, alpha, amount, true), 2));
        }
    }
    requireNoDeviceErrors(errors);
}

class InverseLumaMapImage final : public ImageSource {
public:
    Size pixelSize() const override { return {256, 1}; }

    bool rasterize(size_t width, size_t height, Size, std::vector<uint8_t> &pixels) const override {
        pixels.assign(width * height * 4, 0);
        for (size_t y = 0; y < height; ++y) {
            for (size_t x = 0; x < width; ++x) {
                const size_t clamped = std::min<size_t>(x, 255);
                const uint8_t v = static_cast<uint8_t>(std::lround((1.0 - static_cast<double>(clamped) / 255.0) * 80.0));
                uint8_t *p = pixels.data() + (y * width + x) * 4;
                p[0] = v;
                p[1] = v;
                p[2] = v;
                p[3] = 255;
            }
        }
        return true;
    }
};

void testLuminanceColorMapBackdrop() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->addSublayer(Fixture::layer(Rect(0, 0, 32, 64), Color{0.9f, 0.9f, 0.9f, 1.0f}));
    fixture.root->addSublayer(Fixture::layer(Rect(32, 0, 32, 64), Color{0.1f, 0.1f, 0.1f, 1.0f}));

    auto backdrop = std::make_shared<BackdropLayer>();
    backdrop->setFrame(Rect(8, 16, 48, 32));
    auto filter = std::make_shared<LuminanceColorMapFilter>();
    filter->setColorMap(std::make_shared<InverseLumaMapImage>());
    filter->setAmount(1.0);
    filter->setAddWhite(0.71 * 0.5);
    backdrop->setFilters({filter});
    fixture.root->addSublayer(backdrop);

    const TextureContents contents = fixture.render();
    // Light half (luma ~ 0.9, map ~ 8/255, +0.355 -> ~98): darker than the 230 backdrop.
    const uint8_t *light = contents.texel(16, 32);
    CHECK(light[0] < 110 && light[1] < 110 && light[2] < 110 && light[3] == 255);
    // Dark half (luma ~ 0.1, map ~ 72/255, +0.355 -> ~162): lighter than the 26 backdrop.
    const uint8_t *dark = contents.texel(48, 32);
    CHECK(dark[0] > 150 && dark[1] > 150 && dark[2] > 150 && dark[3] == 255);
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testContrastMapsStraightColor() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{0.25f, 0.5f, 0.75f, 1});
    auto contrast = std::make_shared<ColorMatrixFilter>();
    contrast->setColorMatrix(ColorMatrix::contrast(2.0f));
    layer->setFilters({contrast});
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    // 2 × c + (0.5 − 0.5 × 2): 0.25 → 0, 0.5 → 0.5, 0.75 → 1.
    CHECK(near(contents, 32, 32, {255, 128, 0, 255}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testDestinationInClearsTheRestOfItsClip() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->addSublayer(Fixture::layer(Rect(0, 0, 64, 64), Color{1, 0, 0, 1}));
    auto mask = Fixture::layer(Rect(16, 16, 32, 32), Color{0, 0, 0, 0.5f});
    mask->setCompositingMode(CompositingMode::DestinationIn);
    fixture.root->addSublayer(mask);
    const TextureContents contents = fixture.render();
    // Inside, the destination times the mask's alpha; outside, the rest of the root is cleared.
    CHECK(near(contents, 32, 32, {0, 0, 128, 128}));
    CHECK(near(contents, 4, 4, {0, 0, 0, 0}));
    CHECK(near(contents, 60, 32, {0, 0, 0, 0}));
    CHECK(near(contents, 32, 60, {0, 0, 0, 0}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testDestinationInClearsItsGroupOnly() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    auto group = Fixture::layer(Rect(8, 8, 48, 48));
    group->setIsolatesCompositing(true);
    group->addSublayer(Fixture::layer(Rect(0, 0, 48, 48), Color{1, 0, 0, 1}));
    auto mask = Fixture::layer(Rect(16, 16, 16, 16), Color{0, 0, 0, 1});
    mask->setCompositingMode(CompositingMode::DestinationIn);
    group->addSublayer(mask);
    fixture.root->addSublayer(group);
    const TextureContents contents = fixture.render();
    // The group keeps its content under the mask and is cleared elsewhere, so the root shows around it.
    CHECK(near(contents, 32, 32, {0, 0, 255, 255}));
    CHECK(near(contents, 12, 12, {255, 255, 255, 255}));
    CHECK(near(contents, 50, 50, {255, 255, 255, 255}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testMultiplyMultipliesEveryChannel() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->addSublayer(Fixture::layer(Rect(0, 0, 64, 64), Color{1, 0.5f, 0.25f, 1}));
    auto tint = Fixture::layer(Rect(16, 16, 32, 32), Color{0.5f, 0.5f, 1, 1});
    tint->setCompositingMode(CompositingMode::Multiply);
    fixture.root->addSublayer(tint);
    const TextureContents contents = fixture.render();
    // (1, 0.5, 0.25, 1) × (0.5, 0.5, 1, 1); the rest of the root is cleared.
    CHECK(near(contents, 32, 32, {64, 64, 128, 255}));
    CHECK(near(contents, 4, 4, {0, 0, 0, 0}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void checkChromaticAberration(bool extendsEdges) {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 1, 1, 1});
    auto aberration = std::make_shared<ChromaticAberrationFilter>();
    aberration->setRedOffset({-4, 0});
    aberration->setBlueOffset({4, 0});
    aberration->setExtendsEdges(extendsEdges);
    layer->setFilters({aberration});
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    CHECK(near(contents, 32, 32, {255, 255, 255, 255}));
    if (extendsEdges) {
        // Every read is clamped to the layer: white over the grown domain.
        CHECK(near(contents, 13, 32, {255, 255, 255, 255}));
        CHECK(near(contents, 50, 32, {255, 255, 255, 255}));
    } else {
        // Left of the layer only red reads inside it (a third of the alpha); right of it only blue.
        CHECK(near(contents, 13, 32, {0, 0, 85, 85}));
        CHECK(near(contents, 50, 32, {85, 0, 0, 85}));
    }
    CHECK(near(contents, 8, 32, {0, 0, 0, 0}));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testChromaticAberrationMovesChannels() {
    checkChromaticAberration(false);
}

void testChromaticAberrationExtendsEdges() {
    checkChromaticAberration(true);
}

/// The Gaussian coverage of a texel centre `x` against a step at `edge` (the layer covering x > edge) for
/// standard deviation `sigma`.
double stepCoverage(double x, double edge, double sigma) {
    return 0.5 * std::erfc(-(x - edge) / (sigma * std::sqrt(2.0)));
}

/// The Gaussian coverage of texel centre `x` by the interval [lo, hi].
double intervalCoverage(double x, double lo, double hi, double sigma) {
    return stepCoverage(x, lo, sigma) - stepCoverage(x, hi, sigma);
}

/// A red square with a Gaussian blur of `radius`, rendered, with the texels compared against the analytic
/// Gaussian of the square. The multi-pass blur approximates the analytic Gaussian within a few 8-bit levels.
void checkBlurredSquare(double radius, int tolerance) {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 1});
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(radius);
    layer->setFilters({blur});
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    int worst = 0;
    for (uint32_t y = 0; y < 64; y += 3) {
        for (uint32_t x = 0; x < 64; x += 3) {
            const double coverage = intervalCoverage(x + 0.5, 16, 48, radius) * intervalCoverage(y + 0.5, 16, 48, radius);
            const int expected = static_cast<int>(std::lround(coverage * 255));
            const uint8_t *texel = contents.texel(x, y);
            worst = std::max({worst, std::abs(texel[2] - expected), std::abs(texel[3] - expected)});
            CHECK(texel[0] == 0 && texel[1] == 0);
        }
    }
    if (worst > tolerance) {
        std::fprintf(stderr, "the blur of radius %g is %d levels from the Gaussian (tolerance %d)\n", radius, worst, tolerance);
    }
    CHECK(worst <= tolerance);
    // Symmetric about the square's centre.
    CHECK(std::abs(contents.texel(14, 32)[3] - contents.texel(49, 32)[3]) <= 1);
    CHECK(std::abs(contents.texel(32, 14)[3] - contents.texel(32, 49)[3]) <= 1);
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

void testNarrowBlurMatchesTheGaussian() {
    checkBlurredSquare(2, 4);
}

void testDownsampledBlurMatchesTheGaussian() {
    checkBlurredSquare(10, 8);
}

void testNormalizedBlurKeepsTheInteriorOpaque() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{0, 0, 1, 1});
    layer->addSublayer(Fixture::layer(Rect(0, 0, 16, 32), Color{1, 0, 0, 1}));
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(4);
    blur->setNormalizesEdges(true);
    layer->setFilters({blur});
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    // Bounded by the layer and divided by its coverage: opaque up to its edges, the root outside.
    CHECK(near(contents, 17, 17, {0, 0, 255, 255}, 3));
    CHECK(near(contents, 46, 46, {255, 0, 0, 255}, 3));
    CHECK(near(contents, 8, 8, {255, 255, 255, 255}));
    // The two halves blend across their seam.
    const uint8_t *seam = contents.texel(32, 32);
    CHECK(seam[0] > 64 && seam[0] < 192 && seam[2] > 64 && seam[2] < 192 && seam[3] == 255);
    requireNoDeviceErrors(errors);
}

/// A white root whose left half is red, the scene the backdrop tests capture.
std::shared_ptr<Layer> backdropScene(Fixture &fixture) {
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    fixture.root->addSublayer(Fixture::layer(Rect(0, 0, 32, 64), Color{1, 0, 0, 1}));
    return fixture.root;
}

void testBackdropCaptureFiltersWhatIsBehind() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    backdropScene(fixture);
    auto backdrop = std::make_shared<BackdropLayer>();
    backdrop->setFrame(Rect(16, 16, 32, 32));
    backdrop->setFilters({swapRedAndBlue()});
    fixture.root->addSublayer(backdrop);
    const TextureContents contents = fixture.render();
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    // Red behind the backdrop becomes blue; white stays white; outside it nothing changes.
    CHECK(near(contents, 20, 32, {255, 0, 0, 255}));
    CHECK(near(contents, 40, 32, {255, 255, 255, 255}));
    CHECK(near(contents, 8, 32, {0, 0, 255, 255}));
    CHECK(near(contents, 20, 8, {0, 0, 255, 255}));
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

/// A layer's mask (`Layer::mask`): the layer's result times the mask's
/// alpha, or one minus it when inverted; the mask is drawn
/// as a sublayer in the layer's space, its own opacity applying, and its colour is not used.
void testMaskMultipliesByItsAlpha() {
    for (const bool inverts : {false, true}) {
        Fixture fixture;
        const uint64_t errors = fixture.device->errorCount();
        fixture.root->setBackgroundColor({1, 1, 1, 1});
        auto layer = Fixture::layer(Rect(8, 8, 48, 48), Color{1, 0, 0, 1});
        layer->addSublayer(Fixture::layer(Rect(24, 0, 24, 48), Color{0, 0, 1, 1}));
        auto mask = Fixture::layer(Rect(8, 8, 32, 32));
        mask->addSublayer(Fixture::layer(Rect(0, 0, 32, 16), Color{0, 1, 0, 1}));
        auto half = Fixture::layer(Rect(0, 16, 32, 16), Color{0, 1, 0, 1});
        half->setOpacity(0.5);
        mask->addSublayer(half);
        layer->setMask(mask);
        layer->setInvertsMask(inverts);
        fixture.root->addSublayer(layer);
        const TextureContents contents = fixture.render();
        CHECK(fixture.renderer.unsupportedFeatures().empty());
        // In root pixels the mask covers (16, 16)–(48, 48): opaque above y 32, half below.
        const std::array<int, 4> red{0, 0, 255, 255};
        const std::array<int, 4> blue{255, 0, 0, 255};
        const std::array<int, 4> white{255, 255, 255, 255};
        CHECK(near(contents, 20, 20, inverts ? white : red));
        CHECK(near(contents, 44, 20, inverts ? white : blue));
        CHECK(near(contents, 20, 40, {128, 128, 255, 255}));
        CHECK(near(contents, 44, 40, {255, 128, 128, 255}));
        CHECK(near(contents, 12, 12, inverts ? red : white));
        CHECK(near(contents, 52, 52, inverts ? blue : white));
        CHECK(near(contents, 2, 2, white));
        CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
        requireNoDeviceErrors(errors);
    }
}

void testMaskedBackdropMultipliesItsDrawUp() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    backdropScene(fixture);
    auto backdrop = std::make_shared<BackdropLayer>();
    backdrop->setFrame(Rect(16, 16, 32, 32));
    backdrop->setFilters({swapRedAndBlue()});
    auto mask = Fixture::layer(Rect(0, 0, 32, 16), Color{0, 0, 0, 1});
    auto half = Fixture::layer(Rect(0, 16, 32, 16), Color{0, 0, 0, 0.5f});
    auto root = Fixture::layer(Rect(0, 0, 32, 32));
    root->addSublayer(mask);
    root->addSublayer(half);
    backdrop->setMask(root);
    fixture.root->addSublayer(backdrop);
    const TextureContents contents = fixture.render();
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    // Red behind the backdrop becomes blue where the mask is opaque, half blue over red where it is half.
    CHECK(near(contents, 20, 20, {255, 0, 0, 255}));
    CHECK(near(contents, 20, 40, {128, 0, 128, 255}));
    CHECK(near(contents, 40, 40, {255, 255, 255, 255}));
    CHECK(near(contents, 8, 32, {0, 0, 255, 255}));
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

void testBackdropBlurSoftensTheEdge() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    backdropScene(fixture);
    auto backdrop = std::make_shared<BackdropLayer>();
    backdrop->setFrame(Rect(8, 8, 48, 48));
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(4);
    backdrop->setFilters({blur});
    fixture.root->addSublayer(backdrop);
    const TextureContents contents = fixture.render();
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    // Far from the edge the colours are kept; across it red and white mix; outside the backdrop the edge
    // stays sharp.
    CHECK(near(contents, 12, 32, {0, 0, 255, 255}, 3));
    CHECK(near(contents, 50, 32, {255, 255, 255, 255}, 3));
    const uint8_t *mixed = contents.texel(32, 32);
    CHECK(mixed[0] > 64 && mixed[0] < 192 && mixed[2] == 255 && mixed[3] == 255);
    CHECK(near(contents, 31, 2, {0, 0, 255, 255}));
    CHECK(near(contents, 32, 2, {255, 255, 255, 255}));
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

void testVariableBlurFollowsItsMask() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    // White with red stripes four pixels wide every eight; the mask, a source sublayer, covers the left half.
    auto layer = Fixture::layer(Rect(8, 8, 48, 48), Color{1, 1, 1, 1});
    for (int x = 0; x < 48; x += 8) {
        layer->addSublayer(Fixture::layer(Rect(x, 0, 4, 48), Color{1, 0, 0, 1}));
    }
    auto blur = std::make_shared<VariableBlurFilter>();
    blur->setRadius(4);
    auto mask = Fixture::layer(Rect(0, 0, 24, 48), Color{0, 0, 0, 1});
    mask->setCompositesInParent(false);
    layer->addSublayer(mask);
    blur->setMask(mask);
    layer->setFilters({blur});
    fixture.root->addSublayer(layer);
    const TextureContents contents = fixture.render();
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    // Under the mask the stripes blur towards their mean (transparent beyond the layer so the
    // left edge fades); beyond it they stay sharp.
    const uint8_t *blurred = contents.texel(28, 32);
    CHECK(blurred[0] > 80 && blurred[0] < 176 && blurred[2] >= 245 && blurred[3] >= 245);
    CHECK(contents.texel(10, 32)[3] < contents.texel(18, 32)[3]);
    CHECK(near(contents, 41, 32, {0, 0, 255, 255}));
    CHECK(near(contents, 45, 32, {255, 255, 255, 255}));
    CHECK(near(contents, 4, 4, {0, 0, 0, 0}));
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

/// The glass scenes: the backdrop scene with a blue band, and a rounded rectangle's field as the shape, kept
/// out of composition (a source), so the glass reads its inline element.
std::shared_ptr<SDFLayer> glassScene(Fixture &fixture) {
    backdropScene(fixture);
    fixture.root->addSublayer(Fixture::layer(Rect(0, 40, 64, 6), Color{0, 0, 1, 1}));
    auto shape = std::make_shared<SDFLayer>();
    shape->setFrame(Rect(0, 0, 64, 64));
    shape->setEffect(SDFOutputEffect{});
    shape->setCompositesInParent(false);
    auto element = std::make_shared<SDFElementLayer>();
    element->setFrame(Rect(12, 12, 40, 40));
    element->setCornerRadius(8);
    element->setCornerCurve(CornerCurve::Circular);
    shape->addSublayer(element);
    fixture.root->addSublayer(shape);
    return shape;
}

void testGlassBackgroundDrawsInsideItsShape() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto glass = std::make_shared<GlassBackgroundFilter>();
    glass->setShape(glassScene(fixture));
    fixture.root->setFilters({glass});
    const TextureContents contents = fixture.render();
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    // The glass covers its shape: opaque inside it, transparent well outside it.
    CHECK(contents.texel(32, 32)[3] == 255);
    CHECK(near(contents, 2, 2, {0, 0, 0, 0}));
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

void testGlassForegroundDrawsInsideItsShape() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto glass = std::make_shared<GlassForegroundFilter>();
    glass->setShape(glassScene(fixture));
    fixture.root->setFilters({glass});
    const TextureContents contents = fixture.render();
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

void testImageShadowBlursTheLayersAlpha() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto circle = shape(Rect(12, 8, 32, 32), Path::ellipse(Rect(0, 0, 32, 32)));
    circle->setFillColor({1, 0, 0, 1});
    circle->setShadowOpacity(1);
    circle->setShadowColor(Color{0, 0, 1, 1});
    circle->setShadowRadius(2);
    circle->setShadowOffset({8, 12});
    fixture.root->addSublayer(circle);
    const TextureContents contents = fixture.render();
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    // The circle over its shadow; the shadow beyond the circle, below and to the right; nothing far away.
    CHECK(near(contents, 28, 24, {0, 0, 255, 255}));
    const uint8_t *shadow = contents.texel(44, 44);
    CHECK(shadow[1] == 0 && shadow[2] == 0 && shadow[3] > 230 && shadow[0] == shadow[3]);
    const uint8_t *edge = contents.texel(36, 52);
    CHECK(edge[1] == 0 && edge[2] == 0 && edge[3] > 20 && edge[3] < 235);
    CHECK(near(contents, 4, 60, {0, 0, 0, 0}));
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

std::shared_ptr<SDFElementLayer> sdfElement(Rect frame, double radius) {
    auto element = std::make_shared<SDFElementLayer>();
    element->setFrame(frame);
    element->setCornerRadius(radius);
    element->setCornerCurve(CornerCurve::Circular);
    return element;
}

/// The SDF scenes: a dark grey root and an SDF layer whose elements and effect `kind` selects. 0: one element
/// (inlined, its effect composited in the destination); 1: two united elements; 2: a subtraction; 3: the glass
/// displacement; 4: the key-fill highlight; 5: its diffuse form; 6: a blurred field.
TextureContents renderSDFScene(Fixture &fixture, int kind) {
    fixture.root->setBackgroundColor({0.2, 0.2, 0.2, 1});
    auto field = std::make_shared<SDFLayer>();
    field->setFrame(Rect(0, 0, 64, 64));
    if (kind == 0) {
        field->addSublayer(sdfElement(Rect(12, 12, 40, 40), 8));
    } else {
        field->addSublayer(sdfElement(Rect(4, 4, 32, 32), 8));
        auto second = kind == 2 ? sdfElement(Rect(16, 16, 12, 12), 6) : sdfElement(Rect(26, 26, 32, 32), 6);
        if (kind == 2) {
            second->setOperation(SDFElementOperation::Subtraction);
        }
        field->addSublayer(second);
        field->setSmoothness(8);
    }
    if (kind == 3) {
        field->setEffect(SDFGlassDisplacementEffect{});
    } else if (kind == 4 || kind == 5) {
        SDFKeyFillHighlightEffect effect;
        if (kind == 5) {
            effect.diffuseHeightScale = 1;
            effect.diffuseAmountScale = 1;
            effect.diffuseSpreadScale = 1;
        }
        field->setEffect(effect);
    } else if (kind == 6) {
        field->setGaussianRadius(3);
    }
    fixture.root->addSublayer(field);
    return fixture.render();
}

void checkSDFScene(int kind) {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    const TextureContents contents = renderSDFScene(fixture, kind);
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    // The effect draws over the root inside its elements.
    const uint8_t *inside = contents.texel(20, 20);
    CHECK(inside[0] != 51 || inside[1] != 51 || inside[2] != 51);
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

void testSDFInlineElementEffect() {
    checkSDFScene(0);
}

void testSDFUnitedField() {
    checkSDFScene(1);
}

void testSDFSubtraction() {
    checkSDFScene(2);
}

void testSDFGlassDisplacement() {
    checkSDFScene(3);
}

void testSDFKeyFillHighlight() {
    checkSDFScene(4);
}

void testSDFDiffuseKeyFillHighlight() {
    checkSDFScene(5);
}

void testSDFBlurredField() {
    checkSDFScene(6);
}

} // namespace

/// An ordinary layer drawing light bar-item vibrancy (gain 0.3125, offset -0.25) over a white
/// sublayer, backdrop-aware.
std::shared_ptr<Layer> vibrantTitle(Rect frame, double opacity) {
    auto title = Fixture::layer(frame);
    auto filter = std::make_shared<VibrantColorMatrixFilter>();
    ColorMatrix matrix;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.3125f;
    matrix.m15 = matrix.m25 = matrix.m35 = -0.25f;
    filter->setColorMatrix(matrix);
    filter->setBackdropAware(true);
    title->setFilters({filter});
    title->setOpacity(opacity);
    title->addSublayer(Fixture::layer(Rect(0, 0, frame.size.width, frame.size.height), Color{1, 1, 1, 1}));
    return title;
}

// The vibrant matrix maps the backdrop under its layer's coverage: 252 maps to 15, and the layer's opacity
// mixes linearly, in the frame target and inside a surface alike.
void testVibrantMatrixMapsTheBackdropUnderItsCoverage() {
    const float grey = 252.0f / 255;
    for (const bool nested : {false, true}) {
        Fixture fixture;
        const uint64_t errors = fixture.device->errorCount();
        fixture.root->setBackgroundColor({grey, grey, grey, 1});
        auto title = vibrantTitle(Rect(8, 8, 48, 48), 0.2);
        if (nested) {
            auto group = Fixture::layer(Rect(0, 0, 64, 64));
            group->setFilters({swapRedAndBlue()});
            group->addSublayer(title);
            fixture.root->addSublayer(group);
        } else {
            fixture.root->addSublayer(title);
        }
        const TextureContents contents = fixture.render();
        CHECK(fixture.renderer.unsupportedFeatures().empty());
        const int level = 205;
        CHECK(near(contents, 32, 32, {level, level, level, 255}));
        CHECK(near(contents, 4, 4, {252, 252, 252, 255}));
        requireNoDeviceErrors(errors);
    }
}

/// A symbol-sized vibrant coverage layer (`allowsEdgeAntialiasing`, fractional vertical placement)
/// replayed through a scaled portal platter (`drawDeferredProjection`) preserves its outer texels on
/// all four sides without clipping a texel at each edge.
void testProjectedPortalVibrantCoveragePreservesEdges() {
    class WhiteRectImage final : public ImageSource {
    public:
        WhiteRectImage(double width, double height) : size_{width, height} {}
        Size pixelSize() const override { return size_; }
        bool rasterize(size_t width, size_t height, Size, std::vector<uint8_t> &pixels) const override {
            pixels.assign(width * height * 4, 255);
            return true;
        }

    private:
        Size size_;
    };

    const float grey = 252.0f / 255;
    Fixture fixture(192, 192);
    const uint64_t errors = fixture.device->errorCount();
    fixture.renderer.setRenderScale(2);
    fixture.root->setFrame(Rect(0, 0, 96, 96));
    fixture.root->setBackgroundColor({grey, grey, grey, 1});

    auto source = Fixture::layer(Rect(30, 30, 36, 36));
    auto glyph = Fixture::layer(Rect(8, 15.833333, 20, 4.5));
    glyph->setAllowsEdgeAntialiasing(true);
    auto content = std::make_shared<ImageContent>(std::make_shared<WhiteRectImage>(40, 9));
    content->setScale(2);
    glyph->setContent(content);
    auto filter = std::make_shared<VibrantColorMatrixFilter>();
    ColorMatrix matrix;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.3125f;
    matrix.m15 = matrix.m25 = matrix.m35 = -0.25f;
    filter->setColorMatrix(matrix);
    filter->setBackdropAware(true);
    glyph->setFilters({filter});
    source->addSublayer(glyph);
    fixture.root->addSublayer(source);

    auto platter = Fixture::layer(Rect(30, 30, 36, 36));
    platter->setTransform(Transform3D::scale(41.0 / 37.0, 41.0 / 37.0));
    auto portal = std::make_shared<PortalLayer>();
    portal->setFrame(Rect(0, 0, 36, 36));
    portal->setSourceLayer(source);
    portal->setHidesSourceLayer(true);
    platter->addSublayer(portal);
    fixture.root->addSublayer(platter);

    const TextureContents contents = fixture.render();
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    CHECK(near(contents, 74, 96, {15, 15, 15, 255}, 3));
    CHECK(near(contents, 117, 96, {15, 15, 15, 255}, 3));
    CHECK(contents.texel(96, 91)[0] < 120);
    CHECK(contents.texel(96, 100)[0] < 80);
    CHECK(near(contents, 72, 96, {252, 252, 252, 255}));
    CHECK(near(contents, 119, 96, {252, 252, 252, 255}));
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

/// Bounded backdrop accumulators inside an offscreen group draw onto smaller group surfaces at (0, 0) (a
/// scroll edge's normalized variable blur) and at non-zero origins (a vibrant layer over siblings), keeping
/// every pass's viewport and scissor inside its attachment.
void testBoundedBackdropAccumulatorsDrawInBounds() {
    {
        Fixture fixture(128, 128);
        const uint64_t errors = fixture.device->errorCount();
        fixture.root->setBackgroundColor({1, 1, 1, 1});
        auto container = Fixture::layer(Rect(0, 0, 128, 128));
        container->setOpacity(0.9);
        container->addSublayer(Fixture::layer(Rect(0, 0, 128, 32), Color{1, 0, 0, 1}));
        container->addSublayer(Fixture::layer(Rect(0, 32, 128, 96), Color{0, 0, 1, 1}));

        auto edgeBackdrop = std::make_shared<BackdropLayer>();
        edgeBackdrop->setFrame(Rect(0, 0, 128, 32));
        auto mask = Fixture::layer(Rect(0, 0, 128, 32), Color{0, 0, 0, 1});
        mask->setCompositesInParent(false);
        edgeBackdrop->addSublayer(mask);
        auto variableBlur = std::make_shared<VariableBlurFilter>();
        variableBlur->setRadius(4);
        variableBlur->setNormalizesEdges(true);
        variableBlur->setMask(mask);
        edgeBackdrop->setFilters({variableBlur});
        container->addSublayer(edgeBackdrop);
        fixture.root->addSublayer(container);

        const TextureContents contents = fixture.render();
        CHECK(fixture.renderer.unsupportedFeatures().empty());
        const uint8_t *top = contents.texel(64, 10);
        CHECK(top[2] > 200 && top[0] < 60 && top[3] == 255);
        CHECK(near(contents, 64, 96, {255, 26, 26, 255}, 3));
        CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
        requireNoDeviceErrors(errors);
    }
    {
        const float grey = 252.0f / 255;
        Fixture fixture(128, 128);
        const uint64_t errors = fixture.device->errorCount();
        fixture.root->setBackgroundColor({1, 1, 1, 1});
        auto group = Fixture::layer(Rect(0, 0, 128, 128));
        group->setFilters({swapRedAndBlue()});
        group->addSublayer(Fixture::layer(Rect(16, 56, 64, 64), Color{grey, grey, grey, 1}));
        group->addSublayer(vibrantTitle(Rect(24, 64, 48, 48), 0.2));
        fixture.root->addSublayer(group);

        const TextureContents contents = fixture.render();
        CHECK(fixture.renderer.unsupportedFeatures().empty());
        CHECK(near(contents, 48, 88, {205, 205, 205, 255}));
        CHECK(near(contents, 20, 60, {252, 252, 252, 255}));
        CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
        requireNoDeviceErrors(errors);
    }
}

void testBackdropInAMaskedCornerUnderProjection() {
    Fixture fixture(128, 128);
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});

    auto rotated = Fixture::layer(Rect(0, 0, 128, 128));
    const double angle = 0.2;
    rotated->setTransform(Transform3D::rotation(angle, 0, 0, 1));

    auto container = Fixture::layer(Rect(28, 20, 64, 48));
    container->setCornerRadius(14);
    container->setCornerCurve(CornerCurve::Continuous);
    container->setClipToBounds(true);
    container->addSublayer(Fixture::layer(Rect(-4, -4, 24, 24), Color{0.9f, 0.2f, 0.2f, 1}));

    auto backdrop = std::make_shared<BackdropLayer>();
    backdrop->setFrame(Rect(-6, -6, 30, 26));
    auto halving = std::make_shared<ColorMatrixFilter>();
    ColorMatrix matrix;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.5f;
    halving->setColorMatrix(matrix);
    backdrop->setFilters({halving});
    container->addSublayer(backdrop);
    rotated->addSublayer(container);
    fixture.root->addSublayer(rotated);

    const TextureContents contents = fixture.render();
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    CHECK_GREATER_EQUAL(fixture.renderer.cornerMaskCount(), 1u);
    const uint32_t sampleX = static_cast<uint32_t>(std::lround(64 + (38 - 64) * std::cos(angle) - (30 - 64) * std::sin(angle)));
    const uint32_t sampleY = static_cast<uint32_t>(std::lround(64 + (38 - 64) * std::sin(angle) + (30 - 64) * std::cos(angle)));
    const uint8_t *halved = contents.texel(sampleX, sampleY);
    CHECK(halved[2] > 90 && halved[2] < 140 && halved[3] == 255);
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

/// A meshed layer at (8, 8, 48, 48): a grey background and four sublayers (red, green, blue, and yellow reaching
/// past the bounds) under a 2 x 2 warp and a rotation (`warp`), or a 4 x 4 bulge under a perspective (`depth`).
void checkMeshScene(bool depth) {
    constexpr double pi = 3.14159265358979;
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    auto meshed = Fixture::layer(Rect(8, 8, 48, 48), Color{0.8, 0.8, 0.8, 1});
    meshed->addSublayer(Fixture::layer(Rect(0, 0, 24, 24), Color{1, 0, 0, 1}));
    meshed->addSublayer(Fixture::layer(Rect(24, 0, 24, 24), Color{0, 1, 0, 1}));
    meshed->addSublayer(Fixture::layer(Rect(0, 24, 24, 24), Color{0, 0, 1, 1}));
    meshed->addSublayer(Fixture::layer(Rect(30, 30, 30, 30), Color{1, 1, 0, 1}));
    const int columns = depth ? 4 : 2;
    std::vector<MeshVertex> vertices;
    for (int row = 0; row <= columns; ++row) {
        for (int column = 0; column <= columns; ++column) {
            const double u = (double)column / columns;
            const double v = (double)row / columns;
            double x = u;
            double y = v;
            double z = 0;
            if (depth) {
                z = 0.6 * std::sin(pi * u) * std::sin(pi * v);
            } else {
                x = u + 0.18 * std::sin(pi * v) * (u - 0.5) * 2 * (1 - std::fabs(u - 0.5)) + 0.07 * v * v;
                y = v + 0.12 * std::sin(pi * u) * std::sin(pi * v) + 0.05 * u * (1 - v);
            }
            vertices.push_back({{(float)u, (float)v}, {(float)x, (float)y, (float)z}});
        }
    }
    std::vector<MeshFace> faces;
    for (int row = 0; row < columns; ++row) {
        for (int column = 0; column < columns; ++column) {
            const uint32_t a = (uint32_t)(row * (columns + 1) + column);
            faces.push_back({{a, a + 1, a + 1 + (uint32_t)columns + 1, a + (uint32_t)columns + 1}, {0, 0, 0, 0}});
        }
    }
    meshed->setMeshTransform(MeshTransform::create(
        std::move(vertices), faces, depth ? MeshDepthNormalization::Width : MeshDepthNormalization::None
    ));
    const double angle = depth ? 0.35 : 0.3;
    if (depth) {
        Transform3D perspective;
        perspective.m34 = -1.0 / 150;
        meshed->setTransform(perspective.rotated(angle, 0, 1, 0));
    } else {
        meshed->setTransform(Transform3D::rotation(angle, 0, 0, 1));
    }
    fixture.root->addSublayer(meshed);
    const TextureContents contents = fixture.render();
    // Corners outside the transformed mesh stay transparent.
    CHECK(near(contents, 1, 1, {0, 0, 0, 0}, 1));
    CHECK(near(contents, 61, 1, {0, 0, 0, 0}, 1));
    CHECK(near(contents, 1, 61, {0, 0, 0, 0}, 1));
    CHECK(near(contents, 61, 61, {0, 0, 0, 0}, 1));
    // Each quadrant (BGRA) lands in its expected warped interior region.
    if (depth) {
        CHECK(near(contents, 17, 13, {0, 0, 255, 255}, 2));
        CHECK(near(contents, 45, 17, {0, 255, 0, 255}, 2));
        CHECK(near(contents, 21, 37, {255, 0, 0, 255}, 2));
        CHECK(near(contents, 41, 33, {204, 204, 204, 255}, 2));
        CHECK(near(contents, 45, 49, {0, 255, 255, 255}, 2));
    } else {
        CHECK(near(contents, 21, 13, {0, 0, 255, 255}, 2));
        CHECK(near(contents, 45, 21, {0, 255, 0, 255}, 2));
        CHECK(near(contents, 17, 37, {255, 0, 0, 255}, 2));
        CHECK(near(contents, 37, 37, {204, 204, 204, 255}, 2));
        CHECK(near(contents, 41, 49, {0, 255, 255, 255}, 2));
    }
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    requireNoDeviceErrors(errors);
}

void testMeshWarpsTheLayersGroup() {
    checkMeshScene(false);
}

/// A lone backdrop with an edge-replicating 7 x 7 warp (`to.z` 0.5, depth normalization `none`) under a y
/// reflection and -pi/2 rotation, at (24, -8, 56, 56) reaching past the target's top and right edges over
/// 8-point solid cells; draws its capture directly through the mesh with edge replication.
void testLoneBackdropMeshWarpsItsCapture() {
    constexpr double pi = 3.14159265358979;
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    for (int cy = 0; cy < 8; ++cy) {
        for (int cx = 0; cx < 8; ++cx) {
            fixture.root->addSublayer(Fixture::layer(
                Rect(cx * 8, cy * 8, 8, 8),
                Color{(40 + 25 * cx) / 255.0f, (40 + 25 * cy) / 255.0f, ((cx + cy) & 1) ? 1.0f : 0.0f, 1}
            ));
        }
    }
    auto backdrop = std::make_shared<BackdropLayer>();
    backdrop->setFrame(Rect(24, -8, 56, 56));
    backdrop->setGroupName(std::string("Mesh"));
    std::vector<MeshVertex> vertices;
    for (int row = 0; row <= 6; ++row) {
        for (int column = 0; column <= 6; ++column) {
            const double u = column / 6.0;
            const double v = row / 6.0;
            const double x = u + 0.18 * std::sin(pi * v) * (u - 0.5) * 2 * (1 - std::fabs(u - 0.5)) + 0.07 * v * v;
            const double y = v + 0.12 * std::sin(pi * u) * std::sin(pi * v) + 0.05 * u * (1 - v);
            vertices.push_back({{(float)u, (float)v}, {(float)x, (float)y, 0.5f}});
        }
    }
    std::vector<MeshFace> faces;
    for (int row = 0; row < 6; ++row) {
        for (int column = 0; column < 6; ++column) {
            const uint32_t a = (uint32_t)(row * 7 + column);
            faces.push_back({{a, a + 1, a + 8, a + 7}, {0, 0, 0, 0}});
        }
    }
    backdrop->setMeshTransform(MeshTransform::create(std::move(vertices), faces, MeshDepthNormalization::None, -1, true));
    backdrop->setTransform(Transform3D::rotation(-pi / 2, 0, 0, 1).scaled(1, -1, 1));
    fixture.root->addSublayer(backdrop);
    const TextureContents contents = fixture.render();
    // Outside the backdrop the original cells are untouched (BGRA).
    CHECK(near(contents, 4, 4, {0, 40, 40, 255}, 1));
    CHECK(near(contents, 4, 60, {255, 215, 40, 255}, 1));
    // Inside the warped backdrop, edge replication keeps every sample opaque and the warp displaces cells.
    int displaced = 0;
    for (uint32_t y = 4; y < 52; y += 4) {
        for (uint32_t x = 28; x < 60; x += 4) {
            const uint8_t *texel = contents.texel(x, y);
            CHECK_EQUAL(texel[3], 255u);
            const int cx = static_cast<int>(x / 8);
            const int cy = static_cast<int>(y / 8);
            const int baseB = ((cx + cy) & 1) ? 255 : 0;
            const int baseG = 40 + 25 * cy;
            const int baseR = 40 + 25 * cx;
            if (std::abs(static_cast<int>(texel[0]) - baseB) > 20 ||
                std::abs(static_cast<int>(texel[1]) - baseG) > 10 ||
                std::abs(static_cast<int>(texel[2]) - baseR) > 10) {
                ++displaced;
            }
        }
    }
    CHECK(displaced >= 10);
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

/// The 8-point solid cells of the backdrop mesh scenes over the 64-point root.
void addBackdropMeshCells(Fixture &fixture) {
    for (int cy = 0; cy < 8; ++cy) {
        for (int cx = 0; cx < 8; ++cx) {
            fixture.root->addSublayer(Fixture::layer(
                Rect(cx * 8, cy * 8, 8, 8),
                Color{(40 + 25 * cx) / 255.0f, (40 + 25 * cy) / 255.0f, ((cx + cy) & 1) ? 1.0f : 0.0f, 1}
            ));
        }
    }
}

/// The backdrop mesh scenes' edge-replicating 7 × 7 warp (depth normalization `none`).
std::shared_ptr<const MeshTransform> backdropWarpMesh(float z) {
    constexpr double pi = 3.14159265358979;
    std::vector<MeshVertex> vertices;
    for (int row = 0; row <= 6; ++row) {
        for (int column = 0; column <= 6; ++column) {
            const double u = column / 6.0;
            const double v = row / 6.0;
            const double x = u + 0.18 * std::sin(pi * v) * (u - 0.5) * 2 * (1 - std::fabs(u - 0.5)) + 0.07 * v * v;
            const double y = v + 0.12 * std::sin(pi * u) * std::sin(pi * v) + 0.05 * u * (1 - v);
            vertices.push_back({{(float)u, (float)v}, {(float)x, (float)y, z}});
        }
    }
    std::vector<MeshFace> faces;
    for (int row = 0; row < 6; ++row) {
        for (int column = 0; column < 6; ++column) {
            const uint32_t a = (uint32_t)(row * 7 + column);
            faces.push_back({{a, a + 1, a + 8, a + 7}, {0, 0, 0, 0}});
        }
    }
    return MeshTransform::create(std::move(vertices), faces, MeshDepthNormalization::None, -1, true);
}

/// A backdrop with the warp at (14, 10, 40, 40), rotated by 0.3 about z and swapping red and blue, over the
/// solid cells: its non-rectilinear transform draws it as a group whose capture is taken before the group
/// through the layer's transform, then warped through the mesh.
void testRotatedBackdropMeshCapturesBeforeItsGroup() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    addBackdropMeshCells(fixture);
    auto backdrop = std::make_shared<BackdropLayer>();
    backdrop->setFrame(Rect(14, 10, 40, 40));
    backdrop->setGroupName(std::string("Mesh"));
    backdrop->setFilters({swapRedAndBlue()});
    backdrop->setMeshTransform(backdropWarpMesh(0));
    backdrop->setTransform(Transform3D::rotation(0.3, 0, 0, 1));
    fixture.root->addSublayer(backdrop);
    const TextureContents contents = fixture.render();
    // Corners outside the rotated backdrop keep their original cell colors (BGRA).
    CHECK(near(contents, 4, 4, {0, 40, 40, 255}, 1));
    CHECK(near(contents, 60, 4, {255, 40, 215, 255}, 1));
    CHECK(near(contents, 4, 60, {255, 215, 40, 255}, 1));
    CHECK(near(contents, 60, 60, {0, 215, 215, 255}, 1));
    // Inside the rotated backdrop, red and blue are swapped: R takes 0 or 255 while B stays in [40, 215].
    int swappedInterior = 0;
    for (uint32_t y = 18; y <= 42; y += 4) {
        for (uint32_t x = 22; x <= 46; x += 4) {
            const uint8_t *texel = contents.texel(x, y);
            CHECK_EQUAL(texel[3], 255u);
            const int b = texel[0];
            const int r = texel[2];
            if ((r < 15 || r > 240) && b >= 35 && b <= 220) {
                ++swappedInterior;
            }
        }
    }
    CHECK(swappedInterior >= 16);
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

/// A meshed layer at (8, 8, 48, 48) holding an opaque sublayer at (0, 0, 32, 64) in sRGB (51, 153, 230) and a
/// backdrop at (8, 8, 48, 48) swapping red and blue: the group is a surface in another space, where the
/// backdrop's capture stops, so it reads what the group drew beneath it, and the destination beneath the
/// group not at all.
void testBackdropInMeshedGroupCapturesTheGroup() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    addBackdropMeshCells(fixture);
    auto container = Fixture::layer(Rect(8, 8, 48, 48));
    container->setMeshTransform(backdropWarpMesh(0));
    container->addSublayer(Fixture::layer(Rect(0, 0, 32, 64), Color{51 / 255.0f, 153 / 255.0f, 230 / 255.0f, 1}));
    auto backdrop = std::make_shared<BackdropLayer>();
    backdrop->setFrame(Rect(8, 8, 48, 48));
    backdrop->setGroupName(std::string("Mesh"));
    backdrop->setFilters({swapRedAndBlue()});
    container->addSublayer(backdrop);
    fixture.root->addSublayer(container);
    const TextureContents contents = fixture.render();
    // Outside the meshed container, background cells are untouched (BGRA).
    CHECK(near(contents, 4, 4, {0, 40, 40, 255}, 1));
    CHECK(near(contents, 60, 60, {0, 215, 215, 255}, 1));
    // Sublayer region not covered by the backdrop keeps sRGB (51, 153, 230) -> BGRA (230, 153, 51).
    CHECK(near(contents, 21, 13, {230, 153, 51, 255}, 2));
    // Backdrop region captures the sublayer and swaps R/B -> BGRA (51, 153, 230), not the root cells.
    CHECK(near(contents, 33, 33, {51, 153, 230, 255}, 2));
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

void testMeshWithDepthDrawsBackToFront() {
    checkMeshScene(true);
}

/// The premultiplied colour, 8-bit BGRA, a linear read of `map` at `x` gives (clamp-to-edge addressing).
std::array<int, 4> colorMapRead(const rendering::GradientColorMap &map, double x) {
    const double position = x * rendering::kGradientColorMapWidth - 0.5;
    const double lower = std::floor(position);
    const double fraction = position - lower;
    const auto texel = [&](double index) {
        const auto clamped = static_cast<size_t>(std::clamp(index, 0.0, rendering::kGradientColorMapWidth - 1.0));
        return clamped;
    };
    std::array<double, 4> rgba{};
    for (size_t channel = 0; channel < 4; ++channel) {
        const double a = rendering::halfValue(map.texels[4 * texel(lower) + channel]);
        const double b = rendering::halfValue(map.texels[4 * texel(lower + 1) + channel]);
        rgba[channel] = a + (b - a) * fraction;
    }
    const auto level = [](double value) {
        return static_cast<int>(std::lround(std::clamp(value, 0.0, 1.0) * 255));
    };
    return {level(rgba[2]), level(rgba[1]), level(rgba[0]), level(rgba[3])};
}

std::shared_ptr<GradientLayer> gradientLayer(GradientType type, Point start, Point end, std::vector<Color> colors) {
    auto layer = std::make_shared<GradientLayer>();
    layer->setFrame(Rect(0, 0, 64, 64));
    layer->setType(type);
    layer->setStartPoint(start);
    layer->setEndPoint(end);
    layer->setColors(std::move(colors));
    return layer;
}

/// Every pixel of a gradient fill is its colour map read at the fill's coordinate (`compositeGradientFragment`,
/// as the Metal reference draws it); with the dither, each channel moves at most a level from it.
void checkGradient(const std::shared_ptr<GradientLayer> &layer, const std::function<double(double, double)> &coordinate) {
    const auto map = rendering::createGradientColorMap(*layer);
    CHECK(map != nullptr);
    int undithered = 0;
    for (const bool dithered : {false, true}) {
        Fixture fixture;
        const uint64_t errors = fixture.device->errorCount();
        layer->setNoiseScale(dithered ? 1.0f : 0.0f);
        layer->removeFromSuperlayer();
        fixture.root->addSublayer(layer);
        const TextureContents contents = fixture.render();
        int moved = 0;
        for (uint32_t y = 0; y < 64; y += 3) {
            for (uint32_t x = 0; x < 64; x += 3) {
                const auto expected = colorMapRead(*map, coordinate((x + 0.5) / 64, (y + 0.5) / 64));
                CHECK(near(contents, x, y, expected, 1));
                const uint8_t *texel = contents.texel(x, y);
                for (size_t channel = 0; channel < 4; ++channel) {
                    moved += texel[channel] != expected[channel];
                }
            }
        }
        // The dither moves more channels off the map's read than the filtering's rounding does without it.
        if (dithered) {
            CHECK(moved > undithered + 100);
        } else {
            undithered = moved;
        }
        CHECK(fixture.renderer.unsupportedFeatures().empty());
        requireNoDeviceErrors(errors);
    }
}

void testAxialGradientReadsItsColorMap() {
    // From (0.1, 0.2) to (0.9, 0.7): s = (p − start) · d / |d|².
    const auto layer = gradientLayer(GradientType::Axial, {0.1, 0.2}, {0.9, 0.7}, {{1, 0, 0, 1}, {0, 1, 0, 0.5f}, {0, 0, 1, 1}});
    checkGradient(layer, [](double u, double v) {
        const double dx = 0.8;
        const double dy = 0.5;
        return ((u - 0.1) * dx + (v - 0.2) * dy) / (dx * dx + dy * dy);
    });
}

void testRadialGradientReadsItsColorMap() {
    // From (0.5, 0.5) to (1, 1): the inscribed ellipse, t = |(1 − 2u, 1 − 2v)|.
    std::vector<Color> colors;
    for (int index = 0; index < 30; ++index) {
        colors.push_back({1, 1, 1, index % 7 == 3 ? 0.0f : static_cast<float>((index * 37) % 29) / 28.0f});
    }
    auto layer = gradientLayer(GradientType::Radial, {0.5, 0.5}, {1, 1}, colors);
    std::vector<double> locations;
    for (int index = 0; index < 30; ++index) {
        locations.push_back(index / 29.0);
    }
    layer->setLocations(locations);
    checkGradient(layer, [](double u, double v) {
        const double x = 1 - 2 * u;
        const double y = 1 - 2 * v;
        return std::sqrt(x * x + y * y + 1e-6);
    });
}

/// The scene of the damage tests: a white root whose left half is red, a blurred group, a backdrop that
/// swaps red and blue, a translucent group, and a small translucent "pointer" layer at `pointer`, drawn last.
void damageScene(Fixture &fixture, Point pointer) {
    backdropScene(fixture);
    auto blurred = Fixture::layer(Rect(36, 4, 20, 20), Color{0, 0.6, 0, 1});
    blurred->addSublayer(Fixture::layer(Rect(4, 4, 8, 8), Color{0, 0, 1, 1}));
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(3);
    blurred->setFilters({blur});
    fixture.root->addSublayer(blurred);
    auto backdrop = std::make_shared<BackdropLayer>();
    backdrop->setFrame(Rect(20, 36, 24, 20));
    backdrop->setFilters({swapRedAndBlue()});
    fixture.root->addSublayer(backdrop);
    auto group = Fixture::layer(Rect(4, 40, 12, 12), Color{1, 1, 0, 1});
    group->addSublayer(Fixture::layer(Rect(4, 4, 12, 12), Color{0, 1, 1, 1}));
    group->setOpacity(0.5);
    fixture.root->addSublayer(group);
    auto marker = Fixture::layer(Rect(pointer.x, pointer.y, 6, 6), Color{0.2, 0.2, 0.2, 0.6});
    marker->setCornerRadius(3);
    marker->setName("pointer");
    fixture.root->addSublayer(marker);
}

/// A frame that redraws only its damage into the retained frame target matches a
/// full redraw of the same tree, byte for byte; a moved layer away
/// from the backdrop, over the blurred group, and over the backdrop (which captures again).
void testDamageRedrawMatchesFullRedraw() {
    const std::array<Point, 4> path{Point{50, 50}, Point{54, 30}, Point{40, 12}, Point{28, 44}};
    Fixture incremental;
    const uint64_t errors = incremental.device->errorCount();
    damageScene(incremental, path[0]);
    incremental.render();
    std::shared_ptr<Layer> marker;
    for (const auto &sublayer : incremental.root->sublayers()) {
        if (sublayer->name() == std::optional<std::string>("pointer")) {
            marker = sublayer;
        }
    }
    CHECK(marker != nullptr);
    if (!marker) {
        return;
    }
    for (size_t step = 1; step < path.size(); ++step) {
        marker->setPosition({path[step].x + 3, path[step].y + 3});
        const TextureContents redrawn = incremental.render();
        Fixture whole;
        damageScene(whole, path[step]);
        const TextureContents expected = whole.render();
        if (redrawn.bytes != expected.bytes) {
            for (uint32_t y = 0; y < expected.height; ++y) {
                for (uint32_t x = 0; x < expected.width; ++x) {
                    if (std::memcmp(redrawn.texel(x, y), expected.texel(x, y), expected.bytesPerTexel) != 0) {
                        const uint8_t *got = redrawn.texel(x, y);
                        const uint8_t *want = expected.texel(x, y);
                        std::fprintf(
                            stderr,
                            "step %zu: first difference at (%u, %u) got=(%u,%u,%u,%u) want=(%u,%u,%u,%u)\n",
                            step,
                            x,
                            y,
                            got[0],
                            got[1],
                            got[2],
                            got[3],
                            want[0],
                            want[1],
                            want[2],
                            want[3]
                        );
                        y = expected.height;
                        break;
                    }
                }
            }
        }
        CHECK(redrawn.bytes == expected.bytes);
    }
    // Every frame after the first redrew its damage.
    CHECK_EQUAL(incremental.renderer.damageRedrawFrameCount(), path.size() - 1);
    CHECK_EQUAL(incremental.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

// Compare every texel of the retained result with a fresh renderer at the same state. A changed
// foreground leaves the raw capture alone, while edits under the glass update its filter input.
void testIncrementalBackdropMatchesFreshCapture() {
    struct Layers {
        std::shared_ptr<Layer> under;
        std::shared_ptr<BackdropLayer> backdrop;
        std::shared_ptr<Layer> above;
    };

    const auto create = [](Fixture &fixture, double scale) {
        fixture.root->setBackgroundColor({0.8, 0.1, 0.2, 1});
        fixture.root->addSublayer(Fixture::layer({0, 0, 79, 160}, Color{0.1, 0.2, 0.9, 1}));
        auto under = Fixture::layer({36, 55, 8, 11}, Color{0.1, 0.9, 0.3, 1});
        auto backdrop = std::make_shared<BackdropLayer>();
        backdrop->setFrame({11, 9, 142, 121});
        backdrop->setScale(scale);
        auto blur = std::make_shared<BlurFilter>();
        blur->setRadius(2);
        backdrop->setFilters({blur, swapRedAndBlue()});
        auto above = Fixture::layer({47, 53, 16, 18}, Color{0.9, 0.7, 0.1, 0.8});
        fixture.root->addSublayer(under);
        fixture.root->addSublayer(backdrop);
        fixture.root->addSublayer(above);
        return Layers{under, backdrop, above};
    };
    const auto setStep = [](Layers &layers, size_t step) {
        const std::array<Point, 7> positions{
            {{36, 55}, {36, 55}, {44, 51}, {46, 56}, {11, 11}, {142, 120}, {51, 58}}
        };
        layers.under->setFrame({positions[step].x, positions[step].y, 8, 11});
        layers.above->setOpacity(step ? 0.5 : 1.0);
        if (step == 6) {
            layers.backdrop->setFrame({15, 11, 133, 117});
        }
    };
    for (const double scale : {1.0, 0.5, 0.25}) {
        Fixture live(176, 160);
        auto layers = create(live, scale);
        const auto errors = live.device->errorCount();
        for (size_t step = 0; step < 7; ++step) {
            setStep(layers, step);
            const auto rendered = live.render();
            Fixture reference(176, 160);
            auto fresh = create(reference, scale);
            setStep(fresh, step);
            CHECK(rendered.bytes == reference.render().bytes);
        }
        requireNoDeviceErrors(errors);
    }
}

void testBackdropTracksLuma() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->addSublayer(Fixture::layer(Rect(0, 0, 32, 64), Color{0, 0, 0, 1}));
    fixture.root->addSublayer(Fixture::layer(Rect(32, 0, 32, 64), Color{1, 1, 1, 1}));

    auto backdrop = std::make_shared<BackdropLayer>();
    backdrop->setFrame(Rect(0, 0, 64, 64));
    backdrop->setTracksLuma(true);
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(12);
    backdrop->setFilters({blur});

    double measuredLuma = -1.0;
    int callbackCount = 0;
    backdrop->setLumaChangedHandler([&](double luma) {
        measuredLuma = luma;
        callbackCount += 1;
    });
    fixture.root->addSublayer(backdrop);

    fixture.render();
    CHECK_EQUAL(callbackCount, 1);
    CHECK(std::abs(measuredLuma - 0.5) <= 0.02);

    backdrop->setLumaSubrect(Rect(40, 8, 16, 48));
    fixture.render();
    CHECK_EQUAL(callbackCount, 2);
    CHECK(std::abs(measuredLuma - 1.0) <= 0.02);

    backdrop->setLumaSubrect(Rect(8, 8, 16, 48));
    fixture.render();
    CHECK_EQUAL(callbackCount, 3);
    CHECK(std::abs(measuredLuma - 0.0) <= 0.02);

    backdrop->setEnabled(false);
    backdrop->setLumaSubrect(Rect(40, 8, 16, 48));
    const TextureContents pixels = fixture.render();
    CHECK_EQUAL(callbackCount, 4);
    CHECK(std::abs(measuredLuma - 1.0) <= 0.02);
    CHECK_EQUAL(pixels.texel(31, 32)[0], uint8_t(0));
    CHECK_EQUAL(pixels.texel(32, 32)[0], uint8_t(255));
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageConflictCount(), 0u);
    requireNoDeviceErrors(errors);
}

void testPrepareAsyncCompilesAllPipelines() {
    Device &rawDevice = sharedDevice();
    const uint64_t errors = rawDevice.errorCount();

    // Clearing the owner's liveness token before asynchronous pipeline callbacks settle must suppress
    // both `store` and `completion`, and report no WebGPU errors.
    bool abandonedCompleted = false;
    {
        auto alive = std::make_shared<bool>(true);
        MipmapGenerator abandonedMipmaps(rawDevice.device());
        PipelinePreparation preparation(rawDevice.device(), alive);
        abandonedMipmaps.prepareAsync(WGPUTextureFormat_BGRA8Unorm, preparation);
        preparation.finish([&](bool) {
            abandonedCompleted = true;
        });
        *alive = false;
    }

    // Full asynchronous preparation compiles every composite, filter, blur, glass, SDF, shadow, mesh,
    // backdrop and path-field pipeline without validation errors, and renders cleanly afterwards.
    Fixture fixture;
    bool preparedDone = false;
    bool preparedSucceeded = false;
    fixture.renderer.prepareAsync(WGPUTextureFormat_BGRA8Unorm, [&](bool ok) {
        preparedSucceeded = ok;
        preparedDone = true;
    });
    iprtest::processEventsUntil([&] { rawDevice.processEvents(); }, [&] { return preparedDone; });
    CHECK(!abandonedCompleted);
    CHECK(preparedSucceeded);
    requireNoDeviceErrors(errors);

    bool rgbaDone = false;
    bool rgbaSucceeded = false;
    fixture.renderer.prepareAsync(WGPUTextureFormat_RGBA8Unorm, [&](bool ok) {
        rgbaSucceeded = ok;
        rgbaDone = true;
    });
    iprtest::processEventsUntil([&] { rawDevice.processEvents(); }, [&] { return rgbaDone; });
    CHECK(rgbaSucceeded);

    fixture.root->setBackgroundColor({0, 0, 1, 1});
    const TextureContents pixels = fixture.render();
    CHECK(near(pixels, 32, 32, {255, 0, 0, 255}));
    requireNoDeviceErrors(errors);
}

void testRasterCacheReusesStableOffscreenGroup() {
    Fixture fixture;
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    auto group = Fixture::layer(Rect(8, 8, 24, 24), Color{1, 0, 0, 1});
    group->setOpacity(0.5);
    group->addSublayer(Fixture::layer(Rect(12, 0, 12, 24), Color{0, 0, 1, 1}));
    fixture.root->addSublayer(group);

    // Frame 1 establishes the observation; frame 2 confirms stability and retains the surface.
    fixture.render();
    const uint64_t afterFirst = fixture.renderer.frameEncoder().encodedPassCount();
    group->setFrame(Rect(12, 8, 24, 24));
    fixture.render();
    const uint64_t afterSecond = fixture.renderer.frameEncoder().encodedPassCount();
    const uint64_t passesWhenRasterized = afterSecond - afterFirst;

    // Frame 3 translates by whole pixels without modifying the subtree, reusing the cached offscreen surface.
    group->setFrame(Rect(16, 8, 24, 24));
    const TextureContents cached = fixture.render();
    const uint64_t passesWhenCached = fixture.renderer.frameEncoder().encodedPassCount() - afterSecond;
    CHECK(passesWhenCached < passesWhenRasterized);
    CHECK(near(cached, 20, 20, {128, 128, 255, 255}));
    CHECK(near(cached, 32, 20, {255, 128, 128, 255}));
    CHECK(near(cached, 10, 20, {255, 255, 255, 255}));
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

/// A frosted glass pill whose highlight stage extends beyond the glass backdrop and replays the shared
/// SDF element container through a portal keeps its outer margin clean once the retained RGBA16Float
/// field cache activates and scrolls partially off-screen and back.
void testRetainedGlassHighlightKeepsMarginClean() {
    Fixture fixture(128, 128);
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->setBackgroundColor({242.0f / 255.0f, 245.0f / 255.0f, 250.0f / 255.0f, 1.0f});
    fixture.root->addSublayer(Fixture::layer(Rect(0, 20, 128, 20), Color{220.0f / 255.0f, 40.0f / 255.0f, 60.0f / 255.0f, 1.0f}));

    auto scrollContent = Fixture::layer(Rect(0, 0, 128, 128));
    auto glassGroup = Fixture::layer(Rect(16, 20, 96, 88));

    auto shapeField = std::make_shared<SDFLayer>();
    shapeField->setFrame(Rect(32, 32, 32, 24));
    shapeField->setEffect(SDFOutputEffect{});
    shapeField->setCompositesInParent(false);
    auto elementContainer = Fixture::layer(Rect(0, 0, 32, 24));
    elementContainer->addSublayer(sdfElement(Rect(0, 0, 32, 24), 12));
    shapeField->addSublayer(elementContainer);
    glassGroup->addSublayer(shapeField);

    auto glassBackdrop = std::make_shared<BackdropLayer>();
    glassBackdrop->setFrame(Rect(16, 16, 64, 56));
    auto glass = std::make_shared<GlassBackgroundFilter>();
    glass->setShape(shapeField);
    glassBackdrop->setFilters({glass});
    glassGroup->addSublayer(glassBackdrop);

    auto highlightStage = Fixture::layer(Rect(0, 0, 96, 88));
    auto vibrant = std::make_shared<VibrantColorMatrixFilter>();
    ColorMatrix matrix;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.5f;
    matrix.m15 = matrix.m25 = matrix.m35 = 0.45f;
    vibrant->setColorMatrix(matrix);
    vibrant->setBackdropAware(true);
    highlightStage->setFilters({vibrant});

    auto highlightContour = std::make_shared<SDFLayer>();
    highlightContour->setFrame(Rect(0, 0, 96, 88));
    SDFKeyFillHighlightEffect highlightEffect;
    highlightEffect.keySpread = 4.5;
    highlightEffect.fillSpread = 4.5;
    highlightEffect.diffuseHeightScale = 1.0;
    highlightEffect.diffuseAmountScale = 1.0;
    highlightEffect.diffuseSpreadScale = 1.0;
    highlightContour->setEffect(highlightEffect);
    auto portal = std::make_shared<PortalLayer>();
    portal->setFrame(Rect(32, 32, 32, 24));
    portal->setSourceLayer(elementContainer);
    highlightContour->addSublayer(portal);
    highlightStage->addSublayer(highlightContour);
    glassGroup->addSublayer(highlightStage);

    scrollContent->addSublayer(glassGroup);
    fixture.root->addSublayer(scrollContent);

    double time = 10.0;
    for (int step = 0; step < 5; ++step) {
        scrollContent->setFrame(Rect(0, -2.0 * step, 128, 128));
        fixture.renderer.setUpdateTime(time);
        fixture.render();
        time += 0.5;
    }

    for (const double scrollY : {-96.0, -120.0, 0.0}) {
        scrollContent->setFrame(Rect(0, scrollY, 128, 128));
        fixture.renderer.setUpdateTime(time);
        if (scrollY != 0.0) {
            fixture.render();
        }
        time += 0.5;
    }

    const TextureContents returned = fixture.render();
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    CHECK(near(returned, 24, 30, {60, 40, 220, 255}));
    CHECK(near(returned, 64, 30, {60, 40, 220, 255}));
    CHECK(near(returned, 24, 64, {250, 245, 242, 255}));
    CHECK(near(returned, 42, 64, {250, 245, 242, 255}));
    CHECK(near(returned, 86, 64, {250, 245, 242, 255}));
    CHECK(near(returned, 64, 92, {250, 245, 242, 255}));
    CHECK_EQUAL(returned.texel(64, 64)[3], uint8_t(255));
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

/// A full-variant frosted glass card (`bleedOpacity > 0`, `dropShadow.opacity > 0`, `blurFill`,
/// `ringShadow`, `marginWidth = 30.8`, `scale = 0.25`) keeps its exterior backdrop margin free of stale
/// pooled tile contents both in inline SDF mode and once its retained field surface activates across scroll.
void testFrostedGlassMarginStaysCleanAcrossScroll() {
    Fixture fixture(512, 512);
    fixture.renderer.setRenderScale(2.0);
    fixture.root->setFrame(Rect(0, 0, 256, 256));
    const uint64_t errors = fixture.device->errorCount();
    fixture.root->setBackgroundColor({210.0f / 255.0f, 230.0f / 255.0f, 250.0f / 255.0f, 1.0f});

    auto scrollClip = Fixture::layer(Rect(0, 0, 256, 256));
    scrollClip->setClipToBounds(true);
    auto scrollContent = Fixture::layer(Rect(0, 0, 256, 600));

    // Poison pooled offscreen surfaces across the exact 64-pixel buckets GlassBackground, BackdropCopy,
    // VariableBlur and SDFField acquire (`384 x 320`, `448 x 384`, `128 x 128`).
    const Size poisonSizes[] = {{182, 150}, {216, 184}, {46, 38}};
    for (int index = 0; index < 3; ++index) {
        auto poison = Fixture::layer(
            Rect(8, 270 + index * 100, poisonSizes[index].width, poisonSizes[index].height),
            Color{1.0f, 0.0f, 0.8f, 1.0f}
        );
        poison->setOpacity(0.95);
        scrollContent->addSublayer(poison);
    }

    // A 120 x 88 regular glass card at (68, 56) with a 48 pt backdrop margin.
    constexpr double margin = 48.0;
    constexpr double cardW = 120.0;
    constexpr double cardH = 88.0;
    auto glassGroup = Fixture::layer(Rect(68, 56, cardW, cardH));

    auto shapeField = std::make_shared<SDFLayer>();
    shapeField->setFrame(Rect(-margin, -margin, cardW + 2 * margin, cardH + 2 * margin));
    shapeField->setEffect(SDFOutputEffect{});
    shapeField->setCompositesInParent(false);
    auto elementContainer = Fixture::layer(Rect(0, 0, cardW + 2 * margin, cardH + 2 * margin));
    auto elem = sdfElement(Rect(margin, margin, cardW, cardH), 20.0);
    elem->setGradientOvalization(0.5);
    elementContainer->addSublayer(elem);
    shapeField->addSublayer(elementContainer);
    glassGroup->addSublayer(shapeField);

    auto glassBackdrop = std::make_shared<BackdropLayer>();
    glassBackdrop->setFrame(Rect(0, 0, cardW, cardH));
    glassBackdrop->setMarginWidth(30.8);
    glassBackdrop->setScale(0.25);
    auto glass = std::make_shared<GlassBackgroundFilter>();
    glass->setShape(shapeField);
    glass->setKeyFillHighlight({0.4, 0.5333333333333333, 1.5707963267948966, 1.850049007113989, 0.0, 0.0, 0.75});
    glass->setInnerRefraction({-44.0, 20.0});
    glass->setOuterRefraction({22.0, 17.6, {-1.0f, 0.0f}, 0.6});
    glass->setBlur({5.0, {-44.0f, -1.0f, 0.0f, 0.0f}, {0.2f, 0.1f, 0.5f, 1.0f}});
    glass->setBlurFill({8.0, 0.0, 0.9, 0.5});
    glass->setFace({{1.03f, 0.4f, 1.2f}, {1.0f, 1.0f, 1.0f, 0.2f}, 1.0, 0.06});
    glass->setBleed({30.8, 30.8, 30.8, 0.125, {1.0f, 0.0f}, {1.0f, 0.9f, 1.2f}, true});
    glass->setRingShadow({4.0, 5.0, 8.0, 0.06, 1.0});
    glass->setDropShadow({0.13, 9.0, 0.0, 8.0, {0.0f, 0.0f, 0.0f, 0.1f}});
    glassBackdrop->setFilters({glass});
    glassGroup->addSublayer(glassBackdrop);

    auto highlightStage = Fixture::layer(Rect(-margin, -margin, cardW + 2 * margin, cardH + 2 * margin));
    auto vibrant = std::make_shared<VibrantColorMatrixFilter>();
    ColorMatrix matrix;
    matrix.m11 = 1.1202f;
    matrix.m22 = 0.9871f;
    matrix.m33 = 1.1574f;
    matrix.m15 = matrix.m25 = matrix.m35 = 0.1471f;
    vibrant->setColorMatrix(matrix);
    vibrant->setClampLimit(1.0);
    highlightStage->setFilters({vibrant});

    auto highlightContour = std::make_shared<SDFLayer>();
    highlightContour->setFrame(Rect(0, 0, cardW + 2 * margin, cardH + 2 * margin));
    SDFKeyFillHighlightEffect highlightEffect;
    highlightEffect.curvature = 0.75;
    highlightEffect.keyHeight = 1.0;
    highlightEffect.keySpread = 1.396;
    highlightEffect.keyAmount = 0.5;
    highlightEffect.fillHeight = 1.0;
    highlightEffect.fillAngle = 3.14159265;
    highlightEffect.fillSpread = 1.396;
    highlightEffect.fillAmount = 0.5;
    highlightEffect.diffuseHeightScale = 8.0;
    highlightEffect.diffuseAmountScale = 0.15;
    highlightEffect.diffuseSpreadScale = 0.65;
    highlightContour->setEffect(highlightEffect);
    auto portal = std::make_shared<PortalLayer>();
    portal->setFrame(Rect(0, 0, cardW + 2 * margin, cardH + 2 * margin));
    portal->setSourceLayer(elementContainer);
    highlightContour->addSublayer(portal);
    highlightStage->addSublayer(highlightContour);
    glassGroup->addSublayer(highlightStage);

    scrollContent->addSublayer(glassGroup);
    scrollClip->addSublayer(scrollContent);
    fixture.root->addSublayer(scrollClip);

    double time = 1.0;
    const TextureContents initial = fixture.render();

    // Scroll down over the poison layers, then partially clip on re-entry, then return to y = 0.
    const double steps[] = {-20.0, -60.0, -120.0, -240.0, -320.0, -240.0, -110.0, -75.0, -40.0, -10.0, 0.0};
    TextureContents returned = initial;
    for (const double scrollY : steps) {
        time += 0.5;
        scrollContent->setFrame(Rect(0, scrollY, 256, 600));
        fixture.renderer.setUpdateTime(time);
        returned = fixture.render();
    }

    // Outside the drop shadow halo (e.g. 24 pt above the card at y = 32 pt -> 64 px), the sky-blue background must remain intact.
    for (uint32_t px = 80; px <= 400; px += 16) {
        CHECK(near(returned, px, 64, {250, 230, 210, 255}, 3));
    }
    for (uint32_t py = 64; py <= 320; py += 16) {
        CHECK(near(returned, 90, py, {250, 230, 210, 255}, 3));
    }
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

/// A bounded solid card with stacked overlapping vibrant layers inside a large target composes in a
/// local cluster target and produces bit-exact pixels matching direct full-target composition.
void testLocalVibrantClusterMatchesDirectRendering() {
    const auto buildScene = [](Fixture &fixture) {
        fixture.root->setBackgroundColor({0.18f, 0.28f, 0.42f, 1.0f});
        for (int stripe = 0; stripe < 8; ++stripe) {
            const float t = stripe / 7.0f;
            fixture.root->addSublayer(
                Fixture::layer(Rect(stripe * 16.0, 0, 16, 128), Color{0.15f + 0.7f * t, 0.85f - 0.5f * t, 0.35f, 1.0f})
            );
        }
        auto card = Fixture::layer(Rect(24, 20, 48, 40), Color{0.88f, 0.90f, 0.94f, 0.82f});
        card->setCornerRadius(10);
        card->setClipToBounds(true);
        fixture.root->addSublayer(card);

        ColorMatrix firstMatrix;
        firstMatrix.m11 = 0.55f;
        firstMatrix.m22 = 0.55f;
        firstMatrix.m33 = 0.55f;
        firstMatrix.m15 = 0.12f;
        firstMatrix.m25 = 0.14f;
        firstMatrix.m35 = 0.18f;
        auto firstVibrant = Fixture::layer(Rect(28, 24, 40, 18));
        auto firstFilter = std::make_shared<VibrantColorMatrixFilter>();
        firstFilter->setBackdropAware(true);
        firstFilter->setColorMatrix(firstMatrix);
        firstVibrant->setFilters({firstFilter});
        auto firstFill = Fixture::layer(Rect(0, 0, 40, 18), Color{1, 1, 1, 0.9f});
        firstFill->setCornerRadius(6);
        firstVibrant->addSublayer(firstFill);
        fixture.root->addSublayer(firstVibrant);

        ColorMatrix secondMatrix;
        secondMatrix.m11 = 0.75f;
        secondMatrix.m22 = 0.45f;
        secondMatrix.m33 = 0.65f;
        secondMatrix.m15 = 0.08f;
        secondMatrix.m25 = 0.10f;
        secondMatrix.m35 = 0.06f;
        auto secondVibrant = Fixture::layer(Rect(34, 34, 30, 20));
        auto secondFilter = std::make_shared<VibrantColorMatrixFilter>();
        secondFilter->setBackdropAware(true);
        secondFilter->setColorMatrix(secondMatrix);
        secondVibrant->setFilters({secondFilter});
        secondVibrant->addSublayer(Fixture::layer(Rect(0, 0, 30, 20), Color{1, 1, 1, 0.75f}));
        fixture.root->addSublayer(secondVibrant);

        auto badge = Fixture::layer(Rect(40, 38, 12, 8), Color{0.1f, 0.5f, 0.95f, 0.85f});
        fixture.root->addSublayer(badge);
    };

    const uint64_t errors = sharedDevice().errorCount();
    // Large target (256 x 256): card cluster fits well below targetArea / 3 and runs in a local target.
    Fixture clustered(256, 256);
    buildScene(clustered);
    const TextureContents clusteredPixels = clustered.render();

    // Small target (80 x 72): card cluster exceeds targetArea / 3 and composes directly on the target.
    Fixture direct(80, 72);
    buildScene(direct);
    const TextureContents directPixels = direct.render();

    for (uint32_t y = 0; y < 72; ++y) {
        for (uint32_t x = 0; x < 80; ++x) {
            CHECK(std::memcmp(clusteredPixels.texel(x, y), directPixels.texel(x, y), 4) == 0);
        }
    }
    CHECK_EQUAL(clustered.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

/// A vibrant backdrop layer with a single rounded solid-color child folds its coverage directly into
/// the vibrant draw without an intermediate coverage pass and matches the unfolded two-child path.
void testSolidRoundedVibrantPillMatchesMultiChildCoverage() {
    const auto render = [](bool addExtraChild) {
        Fixture fixture(128, 64);
        fixture.renderer.setRenderScale(2.0);
        fixture.root->setFrame(Rect(0, 0, 64, 32));
        fixture.root->setBackgroundColor({0.25f, 0.45f, 0.82f, 1.0f});
        fixture.root->addSublayer(Fixture::layer(Rect(0, 0, 32, 32), Color{0.92f, 0.32f, 0.24f, 1.0f}));

        auto pill = Fixture::layer(Rect(8, 6, 48, 20));
        auto filter = std::make_shared<VibrantColorMatrixFilter>();
        filter->setBackdropAware(true);
        ColorMatrix matrix;
        matrix.m11 = 0.6f;
        matrix.m22 = 0.7f;
        matrix.m33 = 0.8f;
        matrix.m15 = 0.15f;
        matrix.m25 = 0.10f;
        matrix.m35 = 0.05f;
        filter->setColorMatrix(matrix);
        pill->setFilters({filter});

        auto fill = Fixture::layer(Rect(0, 0, 48, 20), Color{1.0f, 1.0f, 1.0f, 0.7f});
        fill->setCornerRadius(10);
        fill->setCornerCurve(CornerCurve::Continuous);
        fill->setClipToBounds(true);
        pill->addSublayer(fill);
        if (addExtraChild) {
            // A zero-alpha child outside the pill forces the offscreen coverage raster path without
            // contributing visible pixels inside the pill.
            auto sentinel = Fixture::layer(Rect(0, 0, 1, 1), Color{0.0f, 0.0f, 0.0f, 0.0f});
            sentinel->setOpacity(0.5);
            pill->addSublayer(sentinel);
        }
        fixture.root->addSublayer(pill);
        return fixture.render();
    };

    const uint64_t errors = sharedDevice().errorCount();
    const TextureContents folded = render(false);
    const TextureContents unfolded = render(true);
    for (uint32_t y = 0; y < folded.height; ++y) {
        for (uint32_t x = 0; x < folded.width; ++x) {
            const uint8_t *a = folded.texel(x, y);
            const uint8_t *b = unfolded.texel(x, y);
            for (int c = 0; c < 4; ++c) {
                CHECK(std::abs(int(a[c]) - int(b[c])) <= 1);
            }
        }
    }
    requireNoDeviceErrors(errors);
}

/// Disjoint sibling vibrant layers packed into one shared vibrant batch atlas produce bit-exact
/// pixels matching rendering each vibrant layer standalone.
void testBatchedVibrantSiblingsMatchStandalone() {
    const std::array<Color, 4> stripeColors = {{
        {0.92f, 0.22f, 0.18f, 1.0f},
        {0.18f, 0.82f, 0.34f, 1.0f},
        {0.20f, 0.38f, 0.94f, 1.0f},
        {0.94f, 0.78f, 0.16f, 1.0f},
    }};
    const std::array<double, 4> xs = {{8.0, 46.0, 86.0, 126.0}};

    const auto addBackground = [&](Fixture &fixture) {
        fixture.root->setBackgroundColor({0.1f, 0.1f, 0.12f, 1.0f});
        for (size_t i = 0; i < 4; ++i) {
            fixture.root->addSublayer(Fixture::layer(Rect(i * 40.0, 0, 40, 80), stripeColors[i]));
        }
    };
    const auto makeVibrant = [&](size_t i) {
        auto vibrantLayer = Fixture::layer(Rect(xs[i], 16, 28, 40));
        auto filter = std::make_shared<VibrantColorMatrixFilter>();
        filter->setBackdropAware(true);
        ColorMatrix matrix;
        matrix.m11 = 0.45f + 0.1f * float(i);
        matrix.m22 = 0.65f - 0.05f * float(i);
        matrix.m33 = 0.55f;
        matrix.m15 = 0.12f;
        matrix.m25 = 0.08f;
        matrix.m35 = 0.16f;
        filter->setColorMatrix(matrix);
        vibrantLayer->setFilters({filter});
        auto fill = Fixture::layer(Rect(0, 0, 28, 40), Color{1.0f, 1.0f, 1.0f, 0.85f});
        fill->setCornerRadius(6);
        vibrantLayer->addSublayer(fill);
        return vibrantLayer;
    };

    const uint64_t errors = sharedDevice().errorCount();
    Fixture batched(160, 80);
    addBackground(batched);
    for (size_t i = 0; i < 4; ++i) {
        batched.root->addSublayer(makeVibrant(i));
    }
    const TextureContents batchedPixels = batched.render();

    for (size_t i = 0; i < 4; ++i) {
        Fixture standalone(160, 80);
        addBackground(standalone);
        standalone.root->addSublayer(makeVibrant(i));
        const TextureContents expected = standalone.render();
        const uint32_t x0 = static_cast<uint32_t>(i * 40);
        for (uint32_t y = 0; y < 80; ++y) {
            for (uint32_t x = x0; x < x0 + 40; ++x) {
                CHECK(std::memcmp(batchedPixels.texel(x, y), expected.texel(x, y), 4) == 0);
            }
        }
    }
    CHECK_EQUAL(batched.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

/// Disjoint shared-group material cards (`LuminanceCurveMap + ColorMatrix + Blur(normalizesEdges)`)
/// batched across shared transient atlases produce bit-exact pixels matching standalone per-card
/// filtering with zero gutter bleed.
void testBatchedMaterialBlurCardsMatchStandalone() {
    struct PassThroughCurve final : LuminanceCurveMapFilter {
        bool isIdentity() const override { return false; }
    };

    const auto render = [](int soloCardIndex) {
        Fixture fixture(320, 160);
        fixture.renderer.setRenderScale(2.0);
        fixture.root->setFrame(Rect(0, 0, 160, 80));
        fixture.root->setBackgroundColor({0.05f, 0.05f, 0.08f, 1.0f});
        const std::array<Color, 8> stripes = {{
            {1.0f, 0.0f, 0.85f, 1.0f},
            {0.0f, 0.95f, 1.0f, 1.0f},
            {0.02f, 0.02f, 0.02f, 1.0f},
            {0.98f, 0.98f, 0.95f, 1.0f},
            {0.95f, 0.25f, 0.05f, 1.0f},
            {0.05f, 0.85f, 0.25f, 1.0f},
            {0.15f, 0.20f, 0.95f, 1.0f},
            {0.95f, 0.85f, 0.05f, 1.0f},
        }};
        for (size_t i = 0; i < stripes.size(); ++i) {
            fixture.root->addSublayer(Fixture::layer(Rect(i * 20.0, 0, 20, 80), stripes[i]));
        }

        const std::array<double, 4> cardXs = {{4.0, 42.0, 80.0, 118.0}};
        for (size_t i = 0; i < cardXs.size(); ++i) {
            auto card = Fixture::layer(Rect(cardXs[i], 8, 34, 64));
            card->setCornerRadius(8);
            card->setClipToBounds(true);

            auto backdrop = std::make_shared<BackdropLayer>();
            backdrop->setFrame(Rect(0, 0, 34, 64));
            backdrop->setGroupName("materials");
            backdrop->setScale(0.25);
            auto curve = std::make_shared<LuminanceCurveMapFilter>(
                std::array<double, 4>{0.06, 0.94, 0.30, 0.85}, 0.55 + 0.05 * double(i)
            );
            auto matrix = std::make_shared<ColorMatrixFilter>();
            matrix->setColorMatrix(ColorMatrix::saturation(1.4f + 0.1f * float(i)));
            auto blur = std::make_shared<BlurFilter>();
            blur->setRadius(20.0);
            blur->setNormalizesEdges(true);

            std::vector<std::shared_ptr<Filter>> filters{curve};
            if (soloCardIndex >= 0 && static_cast<int>(i) != soloCardIndex) {
                // Keep all 4 cards in the same shared backdrop capture while preventing the other
                // 3 cards from joining a material blur batch so `soloCardIndex` runs standalone.
                filters.push_back(std::make_shared<PassThroughCurve>());
            }
            filters.push_back(matrix);
            filters.push_back(blur);
            backdrop->setFilters(std::move(filters));
            card->addSublayer(backdrop);
            fixture.root->addSublayer(card);
        }
        return fixture.render();
    };

    const uint64_t errors = sharedDevice().errorCount();
    const TextureContents batched = render(-1);
    const std::array<uint32_t, 4> cardPxX = {{8, 84, 160, 236}};
    for (int i = 0; i < 4; ++i) {
        const TextureContents standalone = render(i);
        const uint32_t x0 = cardPxX[static_cast<size_t>(i)];
        for (uint32_t y = 16; y < 144; ++y) {
            for (uint32_t x = x0; x < x0 + 68; ++x) {
                CHECK(std::memcmp(batched.texel(x, y), standalone.texel(x, y), 4) == 0);
            }
        }
    }
    requireNoDeviceErrors(errors);
}

/// A multi-portal retained SDF field recycles its RGBA16Float texture through the pool across
/// version updates instead of allocating a new GPU texture on every animated frame.
void testRetainedSDFFieldRecyclesAcrossVersionUpdates() {
    Fixture fixture(256, 128);
    fixture.renderer.setRenderScale(2.0);
    fixture.renderer.setRecordsFrameMetrics(true);
    fixture.root->setFrame(Rect(0, 0, 128, 64));
    fixture.root->setBackgroundColor({0.15f, 0.2f, 0.3f, 1.0f});
    const uint64_t errors = fixture.device->errorCount();

    auto container = Fixture::layer(Rect(0, 0, 128, 64));
    auto element = sdfElement(Rect(16, 16, 40, 28), 10.0);
    container->addSublayer(element);

    auto firstField = std::make_shared<SDFLayer>();
    firstField->setFrame(Rect(0, 0, 128, 64));
    firstField->setEffect(SDFKeyFillHighlightEffect{});
    firstField->addSublayer(container);
    fixture.root->addSublayer(firstField);

    auto secondField = std::make_shared<SDFLayer>();
    secondField->setFrame(Rect(0, 0, 128, 64));
    secondField->setEffect(SDFKeyFillHighlightEffect{});
    auto portal = std::make_shared<PortalLayer>();
    portal->setFrame(Rect(0, 0, 128, 64));
    portal->setSourceLayer(container);
    secondField->addSublayer(portal);
    fixture.root->addSublayer(secondField);

    // Rest for 5 updates so `SDFState::cacheEligible()` turns on.
    double time = 1.0;
    for (int frame = 0; frame < 5; ++frame) {
        time += 0.5;
        fixture.renderer.setUpdateTime(time);
        fixture.root->setBackgroundColor({0.15f, 0.2f, 0.3f + 0.001f * float(frame), 1.0f});
        fixture.render();
    }

    // Move the element across frames: each frame advances the field's version, and steady-state
    // frames must recycle the retained field texture from the pool without new allocations.
    uint64_t steadyAllocations = 0;
    for (int step = 1; step <= 6; ++step) {
        time += 0.016;
        fixture.renderer.setUpdateTime(time);
        element->setFrame(Rect(16.0 + step * 6.0, 16.0, 40.0, 28.0));
        fixture.render();
        if (step >= 3) {
            steadyAllocations += fixture.renderer.frameMetrics().poolAllocations;
        }
    }
    CHECK_EQUAL(steadyAllocations, 0u);
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

int main() {
    return iprtest::runTests({
        {"FrostedGlassMarginStaysCleanAcrossScroll",
         testFrostedGlassMarginStaysCleanAcrossScroll},
        {"RetainedGlassHighlightKeepsMarginClean", testRetainedGlassHighlightKeepsMarginClean},
        {"LocalVibrantClusterMatchesDirectRendering", testLocalVibrantClusterMatchesDirectRendering},
        {"SolidRoundedVibrantPillMatchesMultiChildCoverage",
         testSolidRoundedVibrantPillMatchesMultiChildCoverage},
        {"BatchedVibrantSiblingsMatchStandalone", testBatchedVibrantSiblingsMatchStandalone},
        {"BatchedMaterialBlurCardsMatchStandalone", testBatchedMaterialBlurCardsMatchStandalone},
        {"RetainedSDFFieldRecyclesAcrossVersionUpdates", testRetainedSDFFieldRecyclesAcrossVersionUpdates},
        {"RasterCacheReusesStableOffscreenGroup", testRasterCacheReusesStableOffscreenGroup},
        {"PrepareAsyncCompilesAllPipelines", testPrepareAsyncCompilesAllPipelines},
        {"BackdropTracksLuma", testBackdropTracksLuma},
        {"testMeshWarpsTheLayersGroup", testMeshWarpsTheLayersGroup},
        {"testMeshWithDepthDrawsBackToFront", testMeshWithDepthDrawsBackToFront},
        {"testLoneBackdropMeshWarpsItsCapture", testLoneBackdropMeshWarpsItsCapture},
        {"testRotatedBackdropMeshCapturesBeforeItsGroup", testRotatedBackdropMeshCapturesBeforeItsGroup},
        {"testBackdropInMeshedGroupCapturesTheGroup", testBackdropInMeshedGroupCapturesTheGroup},
        {"EmptyRootClearsTheOutput", testEmptyRootClearsTheOutput},
        {"DamageRedrawMatchesFullRedraw", testDamageRedrawMatchesFullRedraw},
        {"IncrementalBackdropMatchesFreshCapture", testIncrementalBackdropMatchesFreshCapture},
        {"AxialGradientReadsItsColorMap", testAxialGradientReadsItsColorMap},
        {"RadialGradientReadsItsColorMap", testRadialGradientReadsItsColorMap},
        {"SolidLayersCompositeInOrder", testSolidLayersCompositeInOrder},
        {"RoundedBackgroundIsClipped", testRoundedBackgroundIsClipped},
        {"GroupOpacityDrawsOffscreen", testGroupOpacityDrawsOffscreen},
        {"UnsupportedFeaturesFailVisibly", testUnsupportedFeaturesFailVisibly},
        {"PathShadowSamplesCoreMask", testPathShadowSamplesCoreMask},
        {"RotatedLayerIsProjected", testRotatedLayerIsProjected},
        {"RectangleShadowIsDrawn", testRectangleShadowIsDrawn},
        {"RoundedShadowFollowsCorners", testRoundedShadowFollowsCorners},
        {"PunchoutShadowLeavesTheLayerArea", testPunchoutShadowLeavesTheLayerArea},
        {"CornerMaskClipsSublayers", testCornerMaskClipsSublayers},
        {"BackdropInAMaskedCornerUnderProjection", testBackdropInAMaskedCornerUnderProjection},
        {"ColorMatrixFilterMapsColors", testColorMatrixFilterMapsColors},
        {"ColorMatrixFilterOnAGroup", testColorMatrixFilterOnAGroup},
        {"AlphaThresholdPaintsAboveTheThreshold", testAlphaThresholdPaintsAboveTheThreshold},
        {"BrightnessBrightens", testBrightnessBrightens},
        {"OpacityPairCompensates", testOpacityPairCompensates},
        {"SmoothThresholdGain", testSmoothThresholdGain},
        {"LuminanceCurveMapAndSaturation", testLuminanceCurveMapAndSaturation},
        {"BackdropLuminanceCurveColorMatrix", testBackdropLuminanceCurveColorMatrix},
        {"LuminanceColorMapBackdrop", testLuminanceColorMapBackdrop},
        {"ContrastMapsStraightColor", testContrastMapsStraightColor},
        {"DestinationInClearsTheRestOfItsClip", testDestinationInClearsTheRestOfItsClip},
        {"DestinationInClearsItsGroupOnly", testDestinationInClearsItsGroupOnly},
        {"MultiplyMultipliesEveryChannel", testMultiplyMultipliesEveryChannel},
        {"ChromaticAberrationMovesChannels", testChromaticAberrationMovesChannels},
        {"ChromaticAberrationExtendsEdges", testChromaticAberrationExtendsEdges},
        {"NarrowBlurMatchesTheGaussian", testNarrowBlurMatchesTheGaussian},
        {"DownsampledBlurMatchesTheGaussian", testDownsampledBlurMatchesTheGaussian},
        {"NormalizedBlurKeepsTheInteriorOpaque", testNormalizedBlurKeepsTheInteriorOpaque},
        {"BackdropCaptureFiltersWhatIsBehind", testBackdropCaptureFiltersWhatIsBehind},
        {"BackdropBlurSoftensTheEdge", testBackdropBlurSoftensTheEdge},
        {"MaskMultipliesByItsAlpha", testMaskMultipliesByItsAlpha},
        {"MaskedBackdropMultipliesItsDrawUp", testMaskedBackdropMultipliesItsDrawUp},
        {"VibrantMatrixMapsTheBackdropUnderItsCoverage", testVibrantMatrixMapsTheBackdropUnderItsCoverage},
        {"ProjectedPortalVibrantCoveragePreservesEdges", testProjectedPortalVibrantCoveragePreservesEdges},
        {"BoundedBackdropAccumulatorsDrawInBounds", testBoundedBackdropAccumulatorsDrawInBounds},
        {"VariableBlurFollowsItsMask", testVariableBlurFollowsItsMask},
        {"ImageShadowBlursTheLayersAlpha", testImageShadowBlursTheLayersAlpha},
        {"GlassBackgroundDrawsInsideItsShape", testGlassBackgroundDrawsInsideItsShape},
        {"GlassForegroundDrawsInsideItsShape", testGlassForegroundDrawsInsideItsShape},
        {"SDFInlineElementEffect", testSDFInlineElementEffect},
        {"SDFUnitedField", testSDFUnitedField},
        {"SDFSubtraction", testSDFSubtraction},
        {"SDFGlassDisplacement", testSDFGlassDisplacement},
        {"SDFKeyFillHighlight", testSDFKeyFillHighlight},
        {"SDFDiffuseKeyFillHighlight", testSDFDiffuseKeyFillHighlight},
        {"SDFBlurredField", testSDFBlurredField},
        {"ImageContentDrawsFromTheAtlas", testImageContentDrawsFromTheAtlas},
        {"FilledPathIsRasterized", testFilledPathIsRasterized},
        {"StrokeIsDrawnOverFill", testStrokeIsDrawnOverFill},
        {"TranslucentPathUsesTheHighPrecisionAtlas", testTranslucentPathUsesTheHighPrecisionAtlas},
    });
}
