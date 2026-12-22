//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/WebGLTestSupport.h"
#include "Path/Path.h"
#include "Scene/AlphaSmoothThresholdFilter.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/BackdropLayer.h"
#include "Scene/BlurFilter.h"
#include "Scene/ColorAddFilter.h"
#include "Scene/ColorBrightnessFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/GradientLayer.h"
#include "Scene/ImageContent.h"
#include "Scene/LayerOutput.h"
#include "Scene/LuminanceCurveMapFilter.h"
#include "Scene/MeshTransform.h"
#include "Scene/OpacityPairFilter.h"
#include "Scene/PortalLayer.h"
#include "Scene/SDFEffect.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include "Scene/ShapeLayer.h"
#include "Scene/VariableBlurFilter.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include "WebGL/LayerRenderer.h"
#include "WebGL/RenderOutput.h"
#include <emscripten/html5.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

using namespace ipr;
using namespace ipr::webgl;
using iprtest::nearRGBA;
using iprtest::QuietDiagnostics;
using iprtest::requireNoDeviceErrors;
using iprtest::sharedDevicePtr;

namespace {

class ProceduralBGRAImage final : public ImageSource {
public:
    using PixelFn = std::function<Color(double, double)>;

    ProceduralBGRAImage(Size size, PixelFn fn) : size_(size), fn_(std::move(fn)) {}

    Size pixelSize() const override {
        return size_;
    }

    bool rasterize(size_t width, size_t height, Size, std::vector<uint8_t> &pixels) const override {
        pixels.resize(width * height * 4);
        for (size_t y = 0; y < height; ++y) {
            for (size_t x = 0; x < width; ++x) {
                const Color c = fn_((x + 0.5) / double(width), (y + 0.5) / double(height));
                const auto ch = [&](float v) {
                    return static_cast<uint8_t>(std::lround(std::clamp(v * c.alpha, 0.0f, 1.0f) * 255.0f));
                };
                uint8_t *dst = pixels.data() + (y * width + x) * 4;
                dst[0] = ch(c.blue);
                dst[1] = ch(c.green);
                dst[2] = ch(c.red);
                dst[3] = static_cast<uint8_t>(std::lround(std::clamp(c.alpha, 0.0f, 1.0f) * 255.0f));
            }
        }
        return true;
    }

private:
    Size size_;
    PixelFn fn_;
};

struct RendererFixture {
    std::shared_ptr<Device> device = sharedDevicePtr();
    std::shared_ptr<TextureOutput> output;
    webgl::LayerRenderer renderer{device};
    std::shared_ptr<Layer> root;

    explicit RendererFixture(uint32_t width = 64, uint32_t height = 64)
        : output(std::make_shared<TextureOutput>(*device, width, height)),
          root(layer(Rect(0, 0, width, height))) {
        renderer.setRenderScale(1);
        renderer.setLayer(root);
        renderer.setOutput(output);
        renderer.frameEncoder().setValidatesUsages(true);
        renderer.frameEncoder().setAuditsDeclarations(true);
    }

    static std::shared_ptr<Layer> layer(Rect frame, std::optional<Color> background = std::nullopt) {
        auto result = std::make_shared<Layer>();
        result->setFrame(frame);
        if (background) {
            result->setBackgroundColor(*background);
        }
        return result;
    }

    TextureContents render() {
        CHECK(renderer.renderIfNeeded());
        CHECK_EQUAL(renderer.frameEncoder().usageDefectCount(), 0u);
        CHECK_EQUAL(renderer.frameEncoder().usageConflictCount(), 0u);
        CHECK_EQUAL(renderer.frameEncoder().undeclaredAccessCount(), 0u);
        CHECK_EQUAL(renderer.frameEncoder().uncoveredAccessCount(), 0u);
        auto contents = readTexture(*device, *output->texture());
        CHECK(contents.has_value());
        return std::move(*contents);
    }
};

void testEmptyRootAndSolidCompositingOrder() {
    RendererFixture fixture;
    const uint64_t baseline = fixture.device->errorCount();

    fixture.root->setBackgroundColor({1, 0, 0, 1});
    const TextureContents painted = fixture.render();
    CHECK(nearRGBA(painted, 0, 0, {255, 0, 0, 255}));

    fixture.root->setBackgroundColor({0, 0, 0, 0});
    const TextureContents cleared = fixture.render();
    CHECK(nearRGBA(cleared, 0, 0, {0, 0, 0, 0}));
    CHECK(nearRGBA(cleared, 63, 63, {0, 0, 0, 0}));

    fixture.root->setBackgroundColor({1, 1, 1, 1});
    fixture.root->addSublayer(RendererFixture::layer(Rect(8, 8, 24, 24), Color{1, 0, 0, 1}));
    auto blue = RendererFixture::layer(Rect(16, 16, 24, 24), Color{0, 0, 1, 1});
    blue->setOpacity(0.5);
    fixture.root->addSublayer(blue);

    const TextureContents composited = fixture.render();
    CHECK(nearRGBA(composited, 2, 2, {255, 255, 255, 255}));
    CHECK(nearRGBA(composited, 10, 10, {255, 0, 0, 255}));
    CHECK(nearRGBA(composited, 20, 20, {128, 0, 128, 255}));
    CHECK(nearRGBA(composited, 36, 36, {128, 128, 255, 255}));

    requireNoDeviceErrors(baseline);
}

void testCompositingModesMultiplyDestinationInDestinationOut() {
    RendererFixture fixture;
    const uint64_t baseline = fixture.device->errorCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});

    auto group = RendererFixture::layer(Rect(0, 0, 64, 64));
    group->setIsolatesCompositing(true);
    group->addSublayer(RendererFixture::layer(Rect(0, 0, 64, 64), Color{1.0f, 0.5f, 0.25f, 1.0f}));

    auto multiply = RendererFixture::layer(Rect(0, 0, 32, 32), Color{0.5f, 1.0f, 0.5f, 1.0f});
    multiply->setCompositingMode(CompositingMode::Multiply);
    group->addSublayer(multiply);

    auto punch = RendererFixture::layer(Rect(32, 0, 32, 32), Color{0, 0, 0, 1});
    punch->setCompositingMode(CompositingMode::DestinationOut);
    group->addSublayer(punch);

    auto maskIn = RendererFixture::layer(Rect(0, 0, 64, 48), Color{0, 0, 0, 1});
    maskIn->setCompositingMode(CompositingMode::DestinationIn);
    group->addSublayer(maskIn);
    fixture.root->addSublayer(group);

    const TextureContents out = fixture.render();
    // Multiply (1.0, 0.5, 0.25) * (0.5, 1.0, 0.5) = (0.5, 0.5, 0.125) -> (128, 128, 32).
    CHECK(nearRGBA(out, 16, 16, {128, 128, 32, 255}, 3));
    // Punched out by DestinationOut -> shows root's white background.
    CHECK(nearRGBA(out, 48, 16, {255, 255, 255, 255}, 2));
    // Outside DestinationIn rect (y >= 48) -> shows root's white background.
    CHECK(nearRGBA(out, 16, 56, {255, 255, 255, 255}, 2));

    requireNoDeviceErrors(baseline);
}

void testRoundedClipsContinuousCurvesAndLargeClipTable() {
    RendererFixture fixture;
    const uint64_t baseline = fixture.device->errorCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});

    // Stack 20 nested rounded-clip containers to exercise ClipTable's RGBA32F texture with >16 clips.
    std::shared_ptr<Layer> parent = fixture.root;
    for (int i = 0; i < 20; ++i) {
        auto clip = RendererFixture::layer(Rect(0, 0, 64, 64));
        clip->setCornerRadius(16);
        clip->setCornerCurve(i % 2 == 0 ? CornerCurve::Continuous : CornerCurve::Circular);
        clip->setClipToBounds(true);
        parent->addSublayer(clip);
        parent = clip;
    }
    parent->addSublayer(RendererFixture::layer(Rect(0, 0, 64, 64), Color{0, 0.8f, 0.2f, 1}));

    const TextureContents out = fixture.render();
    // Far outside 16px corner arc: remains white.
    CHECK(nearRGBA(out, 1, 1, {255, 255, 255, 255}));
    // Center: solid green.
    CHECK(nearRGBA(out, 32, 32, {0, 204, 51, 255}, 2));

    requireNoDeviceErrors(baseline);
}

void testGroupOpacityAndRasterCacheRetention() {
    RendererFixture fixture;
    const uint64_t baseline = fixture.device->errorCount();
    fixture.renderer.setRecordsFrameMetrics(true);
    fixture.root->setBackgroundColor({1, 1, 1, 1});

    auto group = RendererFixture::layer(Rect(4, 8, 40, 24));
    group->setOpacity(0.5);
    group->addSublayer(RendererFixture::layer(Rect(0, 0, 24, 24), Color{1, 0, 0, 1}));
    group->addSublayer(RendererFixture::layer(Rect(16, 0, 24, 24), Color{1, 0, 0, 1}));
    fixture.root->addSublayer(group);

    // Frame 1 records initial observation; overlap at x=24 matches interior at x=12 (composited once at 0.5 alpha over white).
    const TextureContents first = fixture.render();
    CHECK(nearRGBA(first, 12, 16, {255, 128, 128, 255}, 3));
    CHECK(nearRGBA(first, 24, 16, {255, 128, 128, 255}, 3));
    const uint64_t afterFirst = fixture.renderer.frameEncoder().encodedPassCount();

    // Frame 2 translates by whole pixels without modifying the subtree, confirming stability and retaining the surface.
    group->setFrame(Rect(8, 8, 40, 24));
    fixture.render();
    const uint64_t afterSecond = fixture.renderer.frameEncoder().encodedPassCount();
    const uint64_t passesWhenRasterized = afterSecond - afterFirst;
    CHECK_GREATER(fixture.renderer.frameMetrics().rasterCacheBytes, 0u);

    // Frame 3 reuses the cached offscreen group surface with fewer passes.
    group->setFrame(Rect(12, 8, 40, 24));
    const TextureContents third = fixture.render();
    const uint64_t passesWhenCached = fixture.renderer.frameEncoder().encodedPassCount() - afterSecond;
    CHECK_LESS(passesWhenCached, passesWhenRasterized);
    CHECK_GREATER(fixture.renderer.frameMetrics().rasterCacheHits, 0u);
    CHECK(nearRGBA(third, 20, 16, {255, 128, 128, 255}, 3));
    CHECK(nearRGBA(third, 32, 16, {255, 128, 128, 255}, 3));

    requireNoDeviceErrors(baseline);
}

void testImageContentBGRAUploadAndShapePathField() {
    RendererFixture fixture;
    const uint64_t baseline = fixture.device->errorCount();
    fixture.root->setBackgroundColor({0, 0, 0, 1});

    // Pure orange (R=1.0, G=0.5, B=0.125) through BGRA8 ImageSource verifies BGRA->RGBA swizzle accuracy.
    auto imgLayer = RendererFixture::layer(Rect(4, 4, 24, 24));
    imgLayer->setContent(std::make_shared<ImageContent>(
        std::make_shared<ProceduralBGRAImage>(Size{24, 24}, [](double, double) {
            return Color{1.0f, 0.5f, 0.125f, 1.0f};
        })
    ));
    fixture.root->addSublayer(imgLayer);

    // ShapeLayer with non-rectangular ellipse fill + stroke exercises PathFieldRasterizer + atlas upload.
    auto shape = std::make_shared<ShapeLayer>();
    shape->setFrame(Rect(32, 4, 28, 28));
    shape->setPath(Path::ellipse(Rect(2, 2, 24, 24)).data());
    shape->setFillColor({0.0f, 0.75f, 1.0f, 1.0f});
    shape->setStrokeColor({1.0f, 1.0f, 0.0f, 1.0f});
    path::StrokeStyle stroke;
    stroke.width = 4.0;
    shape->setStroke(stroke);
    fixture.root->addSublayer(shape);

    const TextureContents out = fixture.render();
    CHECK(nearRGBA(out, 16, 16, {255, 128, 32, 255}, 2));
    // Center of ellipse: cyan fill.
    CHECK(nearRGBA(out, 46, 18, {0, 191, 255, 255}, 3));
    // Top stroke edge of ellipse at (x=46, y=6): yellow stroke.
    CHECK(nearRGBA(out, 46, 6, {255, 255, 0, 255}, 10));

    requireNoDeviceErrors(baseline);
}

void testCornerMaskSaveAndTwoDrawRestore() {
    RendererFixture fixture;
    const uint64_t baseline = fixture.device->errorCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});

    auto container = RendererFixture::layer(Rect(8, 8, 48, 48), Color{0, 0, 1, 1});
    container->setCornerRadius(16);
    container->setCornerCurve(CornerCurve::Continuous);
    container->setClipToBounds(true);
    // Overflowing translucent children force the container onto the corner-mask save/restore route.
    auto childA = RendererFixture::layer(Rect(-4, -4, 40, 40), Color{1, 0, 0, 1});
    childA->setOpacity(0.8);
    auto childB = RendererFixture::layer(Rect(12, 12, 44, 44), Color{0, 1, 0, 1});
    childB->setOpacity(0.8);
    container->addSublayer(childA);
    container->addSublayer(childB);
    fixture.root->addSublayer(container);

    const TextureContents out = fixture.render();
    CHECK_GREATER(fixture.renderer.cornerMaskCount(), 0u);
    // Corner pixel at (9, 9) was saved as white and restored by the two-draw corner mask.
    CHECK(nearRGBA(out, 9, 9, {255, 255, 255, 255}, 3));
    // Center pixel is non-white content inside the container.
    CHECK_LESS(out.texel(32, 32)[2], 200);

    requireNoDeviceErrors(baseline);
}

void testBoundsShadowAndPathShadow() {
    RendererFixture fixture;
    const uint64_t baseline = fixture.device->errorCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});

    auto box = RendererFixture::layer(Rect(8, 8, 20, 20), Color{0.9f, 0.9f, 0.9f, 1});
    box->setShadowColor({0, 0, 0, 1});
    box->setShadowOpacity(0.9f);
    box->setShadowRadius(4);
    box->setShadowOffset({6, 6});
    box->setShadowPathIsBounds(true);
    fixture.root->addSublayer(box);

    auto starShape = std::make_shared<ShapeLayer>();
    starShape->setFrame(Rect(36, 8, 20, 20));
    starShape->setPath(Path::ellipse(Rect(0, 0, 20, 20)).data());
    starShape->setFillColor({1, 0, 0, 1});
    starShape->setShadowColor({0, 0, 1, 1});
    starShape->setShadowOpacity(0.9f);
    starShape->setShadowRadius(3);
    starShape->setShadowOffset({0, 8});
    starShape->setShadowPath(Path::ellipse(Rect(0, 0, 20, 20)).data());
    fixture.root->addSublayer(starShape);

    const TextureContents out = fixture.render();
    // Under box's offset shadow at (30, 26): darkened below white.
    CHECK_LESS(out.texel(30, 26)[0], 220);
    // Under ellipse's blue shadow at (46, 32): blue channel stays high while red/green darken.
    CHECK_LESS(out.texel(46, 32)[0], 235);
    CHECK_GREATER(out.texel(46, 32)[2], out.texel(46, 32)[0]);

    requireNoDeviceErrors(baseline);
}

void testPerspectiveProjectionAndMeshTransform() {
    RendererFixture fixture(96, 64);
    const uint64_t baseline = fixture.device->errorCount();
    fixture.root->setBackgroundColor({0, 0, 0, 1});

    auto card = RendererFixture::layer(Rect(8, 8, 36, 48), Color{1, 0, 0, 1});
    card->addSublayer(RendererFixture::layer(Rect(4, 4, 28, 40), Color{0, 1, 0, 1}));
    Transform3D proj;
    proj.m34 = -1.0 / 200.0;
    card->setTransform(proj.rotated(0.35, 0, 1, 0));
    fixture.root->addSublayer(card);

    auto meshed = RendererFixture::layer(Rect(52, 8, 36, 48), Color{0, 0.5f, 1, 1});
    std::vector<MeshVertex> vertices = {
        {{0, 0}, {0.0f, 0.0f, 0}},
        {{1, 0}, {1.0f, 0.0f, 0}},
        {{1, 1}, {1.0f, 1.0f, 0}},
        {{0, 1}, {0.0f, 1.0f, 0}},
    };
    meshed->setMeshTransform(MeshTransform::create(std::move(vertices), {MeshFace{{0, 1, 2, 3}, {0, 0, 0, 0}}}));
    fixture.root->addSublayer(meshed);

    const TextureContents out = fixture.render();
    CHECK_GREATER(out.texel(26, 32)[1], 180);
    CHECK(nearRGBA(out, 70, 32, {0, 128, 255, 255}, 4));

    requireNoDeviceErrors(baseline);
}

void testGradientsAndLayerMasks() {
    RendererFixture fixture;
    const uint64_t baseline = fixture.device->errorCount();
    fixture.root->setBackgroundColor({0, 0, 0, 1});

    auto grad = std::make_shared<GradientLayer>();
    grad->setFrame(Rect(0, 0, 32, 32));
    grad->setStartPoint({0, 0.5});
    grad->setEndPoint({1, 0.5});
    grad->setColors({{1, 0, 0, 1}, {0, 0, 1, 1}});
    fixture.root->addSublayer(grad);

    auto masked = RendererFixture::layer(Rect(32, 0, 32, 32), Color{0, 1, 0, 1});
    auto mask = RendererFixture::layer(Rect(8, 8, 16, 16), Color{0, 0, 0, 1});
    masked->setMask(mask);
    fixture.root->addSublayer(masked);

    const TextureContents first = fixture.render();
    CHECK_GREATER(first.texel(2, 16)[0], 220);
    CHECK_GREATER(first.texel(29, 16)[2], 220);
    CHECK(nearRGBA(first, 34, 16, {0, 0, 0, 255}, 2));
    CHECK(nearRGBA(first, 48, 16, {0, 255, 0, 255}, 2));

    // Update gradient colors and invert layer mask on second frame.
    grad->setColors({{0, 1, 0, 1}, {1, 1, 0, 1}});
    masked->setInvertsMask(true);
    const TextureContents second = fixture.render();
    CHECK_GREATER(second.texel(2, 16)[1], 220);
    CHECK_LESS(second.texel(2, 16)[0], 40);
    CHECK(nearRGBA(second, 34, 16, {0, 255, 0, 255}, 2));
    CHECK(nearRGBA(second, 48, 16, {0, 0, 0, 255}, 2));

    requireNoDeviceErrors(baseline);
}

void testPointwiseFiltersAndVibrantMaterialBlurBatching() {
    RendererFixture fixture(96, 64);
    const uint64_t baseline = fixture.device->errorCount();
    fixture.root->setBackgroundColor({0.2f, 0.4f, 0.8f, 1.0f});

    // Brightened swatch.
    auto brightLayer = RendererFixture::layer(Rect(4, 4, 20, 20), Color{0.4f, 0.4f, 0.4f, 1.0f});
    auto brightness = std::make_shared<ColorBrightnessFilter>();
    brightness->setAmount(0.3);
    brightLayer->setFilters({brightness});
    fixture.root->addSublayer(brightLayer);

    // Vibrant batching across multiple sibling BackdropLayers.
    for (int i = 0; i < 3; ++i) {
        auto vibrant = std::make_shared<BackdropLayer>();
        vibrant->setFrame(Rect(4 + i * 28, 32, 24, 24));
        ColorMatrix m;
        m.m15 = 0.2f;
        auto vf = std::make_shared<VibrantColorMatrixFilter>();
        vf->setColorMatrix(m);
        vibrant->setFilters({vf});
        fixture.root->addSublayer(vibrant);
    }

    // Material blur batching across sibling BackdropLayers with LuminanceCurveMap + BlurFilter.
    for (int i = 0; i < 2; ++i) {
        auto card = std::make_shared<BackdropLayer>();
        card->setFrame(Rect(32 + i * 30, 4, 26, 22));
        auto curve = std::make_shared<LuminanceCurveMapFilter>(std::array<double, 4>{0.1, 0.3, 0.7, 0.9}, 0.5);
        auto blur = std::make_shared<BlurFilter>();
        blur->setRadius(4);
        card->setFilters({curve, blur});
        fixture.root->addSublayer(card);
    }

    const TextureContents out = fixture.render();
    CHECK(nearRGBA(out, 14, 14, {179, 179, 179, 255}, 4));
    CHECK_GREATER(out.texel(14, 44)[0], out.texel(2, 2)[0]);

    requireNoDeviceErrors(baseline);
}

void testBackdropCaptureGaussianBlurAndVariableBlur() {
    RendererFixture fixture(64, 64);
    const uint64_t baseline = fixture.device->errorCount();

    // Sharp split background: left half pure red, right half pure blue.
    fixture.root->addSublayer(RendererFixture::layer(Rect(0, 0, 32, 64), Color{1, 0, 0, 1}));
    fixture.root->addSublayer(RendererFixture::layer(Rect(32, 0, 32, 64), Color{0, 0, 1, 1}));

    // Backdrop blur across the seam mixes red and blue at x=31..32 in the top half.
    auto panel = std::make_shared<BackdropLayer>();
    panel->setFrame(Rect(12, 4, 40, 24));
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(6);
    panel->setFilters({blur});
    fixture.root->addSublayer(panel);

    // Variable blur in the bottom half with an alpha ramp mask (0 on top -> sharp, 1 on bottom -> blurred).
    auto varGroup = RendererFixture::layer(Rect(12, 32, 40, 28));
    varGroup->addSublayer(RendererFixture::layer(Rect(0, 0, 20, 28), Color{1, 0, 0, 1}));
    varGroup->addSublayer(RendererFixture::layer(Rect(20, 0, 20, 28), Color{0, 1, 0, 1}));
    auto mask = RendererFixture::layer(Rect(0, 0, 40, 28));
    mask->setContent(std::make_shared<ImageContent>(
        std::make_shared<ProceduralBGRAImage>(Size{4, 28}, [](double, double v) {
            return Color{0, 0, 0, v < 0.25 ? 0.0f : 1.0f};
        })
    ));
    mask->setCompositesInParent(false);
    varGroup->addSublayer(mask);
    auto varBlur = std::make_shared<VariableBlurFilter>();
    varBlur->setMask(mask);
    varBlur->setRadius(6);
    varGroup->setFilters({varBlur});
    fixture.root->addSublayer(varGroup);

    const TextureContents out = fixture.render();
    // Backdrop blur seam at (32, 16) mixes red and blue -> both channels substantially > 60.
    CHECK_GREATER(out.texel(32, 16)[0], 60);
    CHECK_GREATER(out.texel(32, 16)[2], 60);
    // Variable blur top row near seam (x=31, y=34) where mask alpha=0 stays unblurred red; bottom row (x=31, y=56) mixes green!
    CHECK_LESS(out.texel(31, 34)[1], 25);
    CHECK_GREATER(out.texel(31, 56)[1], 40);

    requireNoDeviceErrors(baseline);
}

void testSDFFieldSmoothUnionSubtractionAndGlassBackgroundForeground() {
    RendererFixture fixture(80, 80);
    const uint64_t baseline = fixture.device->errorCount();

    // Striped background behind glass.
    fixture.root->setContent(std::make_shared<ImageContent>(
        std::make_shared<ProceduralBGRAImage>(Size{80, 80}, [](double u, double) {
            return (static_cast<int>(u * 8) % 2 == 0) ? Color{1, 0.2f, 0.2f, 1} : Color{0.2f, 0.4f, 1, 1};
        })
    ));

    // Visualized SDF field with smooth union + subtraction in top-left.
    auto visField = std::make_shared<SDFLayer>();
    visField->setFrame(Rect(4, 4, 36, 36));
    visField->setSmoothness(8);
    auto a = std::make_shared<SDFElementLayer>();
    a->setFrame(Rect(2, 6, 20, 20));
    a->setCornerRadius(10);
    auto b = std::make_shared<SDFElementLayer>();
    b->setFrame(Rect(14, 6, 20, 20));
    b->setCornerRadius(10);
    auto hole = std::make_shared<SDFElementLayer>();
    hole->setFrame(Rect(13, 11, 10, 10));
    hole->setCornerRadius(5);
    hole->setOperation(SDFElementOperation::Subtraction);
    visField->addSublayer(a);
    visField->addSublayer(b);
    visField->addSublayer(hole);
    fixture.root->addSublayer(visField);

    // Frosted glass backdrop + foreground shaped by an SDF pill in bottom half.
    auto glassPanel = std::make_shared<BackdropLayer>();
    glassPanel->setFrame(Rect(8, 44, 64, 32));
    auto shapeField = std::make_shared<SDFLayer>();
    shapeField->setFrame(Rect(0, 0, 64, 32));
    shapeField->setEffect(SDFOutputEffect{});
    shapeField->setSmoothness(10);
    shapeField->setCompositesInParent(false);
    auto pill = std::make_shared<SDFElementLayer>();
    pill->setFrame(Rect(6, 4, 52, 24));
    pill->setCornerRadius(12);
    pill->setCornerCurve(CornerCurve::Continuous);
    shapeField->addSublayer(pill);
    glassPanel->addSublayer(shapeField);

    auto glassBg = std::make_shared<GlassBackgroundFilter>();
    glassBg->setShape(shapeField);
    GlassBackgroundInputs bgInputs = glassBg->inputs();
    bgInputs.blurRadius = 4;
    bgInputs.innerRefractionAmount = -20;
    bgInputs.innerRefractionHeight = 12;
    glassBg->setInputs(bgInputs);

    auto glassFg = std::make_shared<GlassForegroundFilter>();
    glassFg->setShape(shapeField);
    glassFg->setAberrationAmount(4.0);
    glassFg->setAberrationHeight(8.0);
    glassPanel->setFilters({glassBg});

    auto fgHost = RendererFixture::layer(Rect(8, 44, 64, 32), Color{1, 1, 1, 0.2f});
    fgHost->setFilters({glassFg});
    fixture.root->addSublayer(glassPanel);
    fixture.root->addSublayer(fgHost);

    const TextureContents out = fixture.render();
    CHECK(fixture.renderer.unsupportedFeatures().empty());
    CHECK_EQUAL(out.texel(40, 56)[3], 255);

    requireNoDeviceErrors(baseline);
}

void testPortalLayerOutputAndSurfaceOutputDamageRedraw() {
    auto device = sharedDevicePtr();
    const uint64_t baseline = device->errorCount();

    // 1. LayerOutput / PortalLayer copy.
    {
        RendererFixture fixture(64, 32);
        fixture.root->setBackgroundColor({0, 0, 0, 1});
        auto src = RendererFixture::layer(Rect(4, 4, 24, 24), Color{0.9f, 0.2f, 0.5f, 1});
        fixture.root->addSublayer(src);

        auto mirror = RendererFixture::layer(Rect(36, 4, 24, 24));
        mirror->setContent(std::make_shared<LayerOutputContent>(std::make_shared<LayerOutput>(src)));
        fixture.root->addSublayer(mirror);

        const TextureContents out = fixture.render();
        CHECK(nearRGBA(out, 16, 16, {230, 51, 128, 255}, 3));
        CHECK(nearRGBA(out, 48, 16, {230, 51, 128, 255}, 3));
    }

    // 2. SurfaceOutput (canvas FBO 0): frameTarget retention, partial damage redraw, and Y-flipped presentation.
    emscripten_set_canvas_element_size("#canvas", 128, 128);
    auto surfaceOutput = std::make_shared<SurfaceOutput>(*device);
    CHECK(surfaceOutput->configure(128, 128));
    webgl::LayerRenderer canvasRenderer(device);
    canvasRenderer.setRenderScale(1);
    auto root = RendererFixture::layer(Rect(0, 0, 128, 128), Color{0.1f, 0.2f, 0.3f, 1.0f});
    auto topBanner = RendererFixture::layer(Rect(0, 0, 128, 32), Color{1.0f, 0.0f, 0.0f, 1.0f});
    auto smallIndicator = RendererFixture::layer(Rect(96, 96, 16, 16), Color{0.0f, 1.0f, 0.0f, 1.0f});
    root->addSublayer(topBanner);
    root->addSublayer(smallIndicator);
    canvasRenderer.setLayer(root);
    canvasRenderer.setOutput(surfaceOutput);

    CHECK(canvasRenderer.renderIfNeeded());
    const auto firstCanvas = readDefaultFramebuffer(*device, 128, 128);
    CHECK(firstCanvas.has_value());
    // Visual top of canvas is red banner; bottom indicator at (104, 104) is green.
    CHECK(nearRGBA(*firstCanvas, 64, 16, {255, 0, 0, 255}, 2));
    CHECK(nearRGBA(*firstCanvas, 104, 104, {0, 255, 0, 255}, 2));

    // Mutate only the small indicator -> triggers a retained frameTarget damage redraw!
    smallIndicator->setBackgroundColor({0.0f, 0.0f, 1.0f, 1.0f});
    CHECK(canvasRenderer.renderIfNeeded());
    CHECK_GREATER(canvasRenderer.damageRedrawFrameCount(), 0u);
    const auto secondCanvas = readDefaultFramebuffer(*device, 128, 128);
    CHECK(secondCanvas.has_value());
    CHECK(nearRGBA(*secondCanvas, 64, 16, {255, 0, 0, 255}, 2));
    CHECK(nearRGBA(*secondCanvas, 104, 104, {0, 0, 255, 255}, 2));

    requireNoDeviceErrors(baseline);
}

class UnsupportedExternalFilter final : public Filter {
public:
    std::shared_ptr<Filter> makeCopy() const override {
        return std::make_shared<UnsupportedExternalFilter>(*this);
    }
};

void testPrepareAndExternalFilterFallback() {
    RendererFixture fixture;
    const uint64_t baseline = fixture.device->errorCount();

    CHECK(fixture.renderer.prepare(TextureFormat::RGBA8));
    CHECK_FALSE(fixture.renderer.prepare(TextureFormat::Undefined));

    fixture.root->setBackgroundColor({1, 1, 1, 1});
    auto child = RendererFixture::layer(Rect(8, 8, 32, 32), Color{1, 0, 0, 1});
    child->setFilters({std::make_shared<UnsupportedExternalFilter>()});
    fixture.root->addSublayer(child);
    {
        QuietDiagnostics quiet;
        fixture.render();
    }
    CHECK_EQUAL(fixture.renderer.unsupportedFeatures().count("external filters"), size_t{1});

    requireNoDeviceErrors(baseline);
}

void testMultiFrameRoundedClipUpdateAndDamageRedraw() {
    auto device = sharedDevicePtr();
    const uint64_t baseline = device->errorCount();

    emscripten_set_canvas_element_size("#canvas", 128, 128);
    auto surfaceOutput = std::make_shared<SurfaceOutput>(*device);
    CHECK(surfaceOutput->configure(128, 128));
    webgl::LayerRenderer canvasRenderer(device);
    canvasRenderer.setRenderScale(1);

    auto root = RendererFixture::layer(Rect(0, 0, 128, 128), Color{0.9f, 0.9f, 0.9f, 1.0f});
    auto card = RendererFixture::layer(Rect(8, 16, 112, 96), Color{1.0f, 1.0f, 1.0f, 1.0f});
    card->setCornerRadius(16);
    card->setCornerCurve(CornerCurve::Continuous);
    root->addSublayer(card);

    auto pill = RendererFixture::layer(Rect(76, 32, 32, 20), Color{0.0f, 0.8f, 0.2f, 1.0f});
    pill->setCornerRadius(10);
    pill->setCornerCurve(CornerCurve::Continuous);
    card->addSublayer(pill);

    canvasRenderer.setLayer(root);
    canvasRenderer.setOutput(surfaceOutput);

    // Frame 1 populates ClipTable on the upload unit and then switches GL_ACTIVE_TEXTURE during draws.
    CHECK(canvasRenderer.renderIfNeeded());
    const auto first = readDefaultFramebuffer(*device, 128, 128);
    CHECK(first.has_value());
    // Card's outside corner at (9, 17) stays gray; pill center at (100, 58) is green; right of pill at (107, 49) is white outside pill's corner.
    CHECK(nearRGBA(*first, 9, 17, {230, 230, 230, 255}, 3));
    CHECK(nearRGBA(*first, 100, 58, {0, 204, 51, 255}, 3));

    // Frame 2 mutates only the rounded pill -> triggers incremental damage redraw and re-uploads ClipTable.
    pill->setFrame(Rect(64, 32, 44, 20));
    pill->setCornerRadius(10);
    pill->setBackgroundColor({0.0f, 0.4f, 1.0f, 1.0f});
    CHECK(canvasRenderer.renderIfNeeded());
    CHECK_GREATER(canvasRenderer.damageRedrawFrameCount(), 0u);
    const auto second = readDefaultFramebuffer(*device, 128, 128);
    CHECK(second.has_value());
    // Card interior across the damage boundary remains intact white; pill's corners and interior match its updated clip.
    CHECK(nearRGBA(*second, 9, 17, {230, 230, 230, 255}, 3));
    CHECK(nearRGBA(*second, 40, 60, {255, 255, 255, 255}, 3));
    CHECK(nearRGBA(*second, 96, 58, {0, 102, 255, 255}, 3));
    // Pill's top-left outer corner at (8 + 64 + 1 = 73, 16 + 32 + 1 = 49) stays card white.
    CHECK(nearRGBA(*second, 73, 49, {255, 255, 255, 255}, 3));
    // Pill's top-right outer corner at (8 + 64 + 44 - 2 = 114, 49) stays card white.
    CHECK(nearRGBA(*second, 114, 49, {255, 255, 255, 255}, 3));

    requireNoDeviceErrors(baseline);
}

} // namespace

namespace iprtest {

void registerRendererTests(std::vector<NamedSuiteCase> &cases) {
    cases.push_back({"Renderer", "EmptyRootAndSolidCompositingOrder", testEmptyRootAndSolidCompositingOrder});
    cases.push_back({"Renderer", "CompositingModesMultiplyDestinationInDestinationOut", testCompositingModesMultiplyDestinationInDestinationOut});
    cases.push_back({"Renderer", "RoundedClipsContinuousCurvesAndLargeClipTable", testRoundedClipsContinuousCurvesAndLargeClipTable});
    cases.push_back({"Renderer", "GroupOpacityAndRasterCacheRetention", testGroupOpacityAndRasterCacheRetention});
    cases.push_back({"Renderer", "ImageContentBGRAUploadAndShapePathField", testImageContentBGRAUploadAndShapePathField});
    cases.push_back({"Renderer", "CornerMaskSaveAndTwoDrawRestore", testCornerMaskSaveAndTwoDrawRestore});
    cases.push_back({"Renderer", "BoundsShadowAndPathShadow", testBoundsShadowAndPathShadow});
    cases.push_back({"Renderer", "PerspectiveProjectionAndMeshTransform", testPerspectiveProjectionAndMeshTransform});
    cases.push_back({"Renderer", "GradientsAndLayerMasks", testGradientsAndLayerMasks});
    cases.push_back({"Renderer", "PointwiseFiltersAndVibrantMaterialBlurBatching", testPointwiseFiltersAndVibrantMaterialBlurBatching});
    cases.push_back({"Renderer", "BackdropCaptureGaussianBlurAndVariableBlur", testBackdropCaptureGaussianBlurAndVariableBlur});
    cases.push_back({"Renderer", "SDFFieldSmoothUnionSubtractionAndGlassBackgroundForeground", testSDFFieldSmoothUnionSubtractionAndGlassBackgroundForeground});
    cases.push_back({"Renderer", "PortalLayerOutputAndSurfaceOutputDamageRedraw", testPortalLayerOutputAndSurfaceOutputDamageRedraw});
    cases.push_back({"Renderer", "PrepareAndExternalFilterFallback", testPrepareAndExternalFilterFallback});
    cases.push_back({"Renderer", "MultiFrameRoundedClipUpdateAndDamageRedraw", testMultiFrameRoundedClipUpdateAndDamageRedraw});
}

} // namespace iprtest
