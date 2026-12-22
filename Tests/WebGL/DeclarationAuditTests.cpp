//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/WebGLTestSupport.h"
#include "Path/Path.h"
#include "Scene/BackdropLayer.h"
#include "Scene/BlurFilter.h"
#include "Scene/ChromaticAberrationFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/GradientLayer.h"
#include "Scene/LuminanceColorMapFilter.h"
#include "Scene/ImageContent.h"
#include "Scene/LuminanceCurveMapFilter.h"
#include "Scene/MeshTransform.h"
#include "Scene/PortalLayer.h"
#include "Scene/SDFEffect.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include "Scene/ShapeLayer.h"
#include "WebGL/LayerRenderer.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

using namespace ipr;
using namespace ipr::webgl;
using iprtest::requireNoDeviceErrors;
using iprtest::sharedDevicePtr;

namespace {

class SolidBitmap final : public ImageSource {
public:
    SolidBitmap(Size size, Color color) : size_(size), color_(color) {}

    Size pixelSize() const override {
        return size_;
    }

    bool rasterize(size_t width, size_t height, Size, std::vector<uint8_t> &pixels) const override {
        pixels.resize(width * height * 4);
        const std::array<uint8_t, 4> bgra = {
            static_cast<uint8_t>(std::lround(color_.blue * color_.alpha * 255)),
            static_cast<uint8_t>(std::lround(color_.green * color_.alpha * 255)),
            static_cast<uint8_t>(std::lround(color_.red * color_.alpha * 255)),
            static_cast<uint8_t>(std::lround(color_.alpha * 255)),
        };
        for (size_t index = 0; index < width * height; ++index) {
            std::copy(bgra.begin(), bgra.end(), pixels.begin() + index * 4);
        }
        return true;
    }

private:
    Size size_;
    Color color_;
};

std::shared_ptr<Layer> solidLayer(Rect frame, Color color) {
    auto layer = std::make_shared<Layer>();
    layer->setFrame(frame);
    layer->setContent(std::make_shared<ImageContent>(std::make_shared<SolidBitmap>(frame.size, color)));
    return layer;
}

std::shared_ptr<Layer> checkerboard(Rect frame) {
    auto root = solidLayer(frame, {1, 1, 1, 1});
    for (int index = 0; index < 16; ++index) {
        const Color color = (index % 2) ? Color{1, 0, 0, 1} : Color{0, 0, 1, 1};
        root->addSublayer(solidLayer(Rect((index % 4) * 40, (index / 4) * 40, 30, 30), color));
    }
    return root;
}

std::shared_ptr<SDFElementLayer> makeSDFCircle(Point center, double radius) {
    auto element = std::make_shared<SDFElementLayer>();
    element->setFrame(Rect(center.x - radius, center.y - radius, radius * 2, radius * 2));
    element->setCornerRadius(radius);
    element->setCornerCurve(CornerCurve::Circular);
    return element;
}

std::array<uint64_t, 3> assertDeclarationsComplete(
    const std::shared_ptr<Layer> &root,
    int frames,
    const std::function<void(int)> &change
) {
    auto device = sharedDevicePtr();
    const uint64_t baseline = device->errorCount();
    const uint32_t pixelWidth = static_cast<uint32_t>(std::lround(root->bounds().size.width * 2));
    const uint32_t pixelHeight = static_cast<uint32_t>(std::lround(root->bounds().size.height * 2));

    auto output = std::make_shared<TextureOutput>(*device, pixelWidth, pixelHeight);
    webgl::LayerRenderer renderer(device);
    renderer.setRenderScale(2);
    renderer.setLayer(root);
    renderer.setOutput(output);
    renderer.frameEncoder().setAuditsDeclarations(true);
    renderer.frameEncoder().setValidatesUsages(true);

    for (int frame = 0; frame < frames; ++frame) {
        if (change && frame > 0) {
            change(frame);
        }
        renderer.setNeedsRedraw();
        CHECK(renderer.renderIfNeeded());
    }

    const FrameEncoder &encoder = renderer.frameEncoder();
    CHECK_GREATER(encoder.auditedOperationCount(), 0u);
    CHECK_EQUAL(encoder.undeclaredAccessCount(), 0u);
    CHECK_EQUAL(encoder.invalidBlitStepCount(), 0u);
    CHECK_EQUAL(encoder.invalidDrawStepCount(), 0u);
    CHECK_GREATER(encoder.compositeRunCount(), 0u);
    CHECK_GREATER(encoder.auditedAccessCount(), 0u);
    CHECK_EQUAL(encoder.uncoveredAccessCount(), 0u);
    CHECK_EQUAL(encoder.usageDefectCount(), 0u);
    CHECK_EQUAL(encoder.usageConflictCount(), 0u);
    CHECK_EQUAL(encoder.failedOperationCount(), 0u);

    const auto &schedule = encoder.lastSchedule();
    CHECK_GREATER(schedule.passes, 0u);
    CHECK(schedule.presents);
    requireNoDeviceErrors(baseline);
    return {
        encoder.filterApplicationCount(),
        encoder.filterApplicationOutputCount(),
        encoder.contentRasterizationCount(),
    };
}

void testPlainAndGroupOpacityScenesDeclareEveryAccess() {
    const auto plainCounts = assertDeclarationsComplete(checkerboard(Rect(0, 0, 160, 160)), 2, nullptr);
    CHECK_GREATER(plainCounts[2], 0u);

    auto root = solidLayer(Rect(0, 0, 160, 160), {1, 1, 1, 1});
    auto group = checkerboard(Rect(10, 10, 140, 140));
    group->setOpacity(0.5);
    root->addSublayer(group);
    assertDeclarationsComplete(
        root,
        3,
        [&](int frame) {
            group->setOpacity((frame % 2) ? 0.25 : 0.75);
        }
    );

    auto fills = solidLayer(Rect(0, 0, 160, 160), {1, 1, 1, 1});
    for (int index = 0; index < 4; ++index) {
        auto shape = std::make_shared<ShapeLayer>();
        shape->setFrame(Rect(10 + index * 35, 10 + index * 20, 50, 40));
        shape->setPath(Path::rectangle(Rect(0, 0, 50, 40)).data());
        shape->setFillColor({0.2f * index, 0.4f, 0.8f, 0.7f});
        fills->addSublayer(shape);
    }
    assertDeclarationsComplete(fills, 2, nullptr);
}

void testFilterScenesDeclareEveryAccess() {
    auto root = solidLayer(Rect(0, 0, 200, 200), {1, 1, 1, 1});
    auto blurred = checkerboard(Rect(0, 0, 100, 100));
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(6);
    blurred->setFilters({blur});
    root->addSublayer(blurred);

    auto tinted = checkerboard(Rect(100, 0, 100, 100));
    auto tint = std::make_shared<ColorMatrixFilter>();
    ColorMatrix matrix;
    matrix.m15 = 0.25f;
    tint->setColorMatrix(matrix);
    tinted->setFilters({tint});
    root->addSublayer(tinted);

    auto shadowed = solidLayer(Rect(40, 120, 60, 60), {1, 0, 0, 1});
    auto shadowedBlur = std::make_shared<BlurFilter>();
    shadowedBlur->setRadius(8);
    shadowed->setFilters({shadowedBlur});
    shadowed->setShadowRadius(8);
    shadowed->setShadowOpacity(1);
    root->addSublayer(shadowed);

    const auto counts = assertDeclarationsComplete(root, 2, nullptr);
    CHECK_GREATER_EQUAL(counts[0], 2u);
    CHECK_GREATER_EQUAL(counts[1], 2u);
}

void testBackdropGroupWithRetentionDeclaresEveryAccess() {
    auto root = checkerboard(Rect(0, 0, 160, 160));
    auto sibling = solidLayer(Rect(140, 140, 16, 16), {0, 1, 0, 1});
    root->addSublayer(sibling);
    for (int index = 0; index < 2; ++index) {
        auto panel = std::make_shared<BackdropLayer>();
        panel->setFrame(Rect(10 + index * 70, 20, 60, 60));
        panel->setGroupName("panels");
        auto blur = std::make_shared<BlurFilter>();
        blur->setRadius(8);
        panel->setFilters({blur});
        root->addSublayer(panel);
    }
    auto glass = std::make_shared<BackdropLayer>();
    glass->setFrame(Rect(30, 90, 100, 50));
    auto glassShape = std::make_shared<SDFLayer>();
    glassShape->setFrame(Rect(0, 0, 100, 50));
    glassShape->setEffect(SDFOutputEffect{});
    glassShape->setCompositesInParent(false);
    glassShape->addSublayer(makeSDFCircle({50, 25}, 20));
    glass->addSublayer(glassShape);
    auto glassFilter = std::make_shared<GlassBackgroundFilter>();
    glassFilter->setShape(glassShape);
    glass->setFilters({glassFilter});
    root->addSublayer(glass);

    assertDeclarationsComplete(
        root,
        4,
        [&](int frame) {
            sibling->setOpacity((frame % 2) ? 0.5 : 1.0);
        }
    );
}

void testProjectionAndCornerMaskScenesDeclareEveryAccess() {
    auto root = solidLayer(Rect(0, 0, 200, 200), {1, 1, 1, 1});
    auto projected = checkerboard(Rect(20, 20, 160, 160));
    Transform3D perspective;
    perspective.m34 = -1.0 / 300.0;
    projected->setTransform(perspective.rotated(0.4, 0, 1, 0));
    root->addSublayer(projected);
    assertDeclarationsComplete(root, 2, nullptr);

    auto clipRoot = solidLayer(Rect(0, 0, 160, 160), {1, 1, 1, 1});
    auto container = solidLayer(Rect(20, 20, 120, 120), {0, 0, 1, 1});
    container->setCornerRadius(24);
    container->setClipToBounds(true);
    for (int index = 0; index < 4; ++index) {
        const Color color = (index % 2) ? Color{1, 0, 0, 1} : Color{0, 1, 0, 1};
        auto child = solidLayer(Rect(index * 25 - 10, index * 25 - 10, 60, 60), color);
        child->setOpacity(0.8);
        container->addSublayer(child);
    }
    clipRoot->addSublayer(container);
    assertDeclarationsComplete(clipRoot, 2, nullptr);
}

void testFieldAndPortalScenesDeclareEveryAccess() {
    auto root = solidLayer(Rect(0, 0, 200, 200), {1, 1, 1, 1});
    auto field = std::make_shared<SDFLayer>();
    field->setFrame(Rect(20, 20, 160, 100));
    field->setSmoothness(20);
    std::shared_ptr<SDFElementLayer> moving;
    for (int index = 0; index < 4; ++index) {
        moving = makeSDFCircle({30.0 + index * 30.0, 50.0}, 24.0);
        field->addSublayer(moving);
    }
    root->addSublayer(field);

    auto source = checkerboard(Rect(0, 130, 100, 60));
    root->addSublayer(source);
    auto portal = std::make_shared<PortalLayer>();
    portal->setFrame(Rect(100, 130, 100, 60));
    portal->setSourceLayer(source);
    root->addSublayer(portal);

    const Point initialPosition = moving->position();
    assertDeclarationsComplete(
        root,
        3,
        [&](int frame) {
            moving->setPosition({initialPosition.x + frame, initialPosition.y});
        }
    );
}

void testMeshGradientMaskAndLumaScenesDeclareEveryAccess() {
    auto root = solidLayer(Rect(0, 0, 200, 200), {1, 1, 1, 1});

    auto gradient = std::make_shared<GradientLayer>();
    gradient->setFrame(Rect(0, 0, 100, 100));
    gradient->setType(GradientType::Conic);
    gradient->setStartPoint({0.5, 0.5});
    gradient->setEndPoint({1.0, 0.5});
    gradient->setColors({{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}});
    gradient->setNoiseScale(1.0f);
    root->addSublayer(gradient);

    auto masked = checkerboard(Rect(100, 0, 100, 100));
    auto mask = solidLayer(Rect(10, 10, 80, 80), {0, 0, 0, 0.75f});
    masked->setMask(mask);
    root->addSublayer(masked);

    auto isolated = std::make_shared<Layer>();
    isolated->setFrame(Rect(0, 100, 100, 100));
    isolated->setIsolatesCompositing(true);
    isolated->addSublayer(solidLayer(Rect(0, 0, 100, 100), {1, 0.5f, 0.25f, 1}));
    auto multiply = solidLayer(Rect(10, 10, 80, 80), {0.5f, 1.0f, 0.5f, 1});
    multiply->setCompositingMode(CompositingMode::Multiply);
    isolated->addSublayer(multiply);
    auto destIn = solidLayer(Rect(15, 15, 70, 70), {0, 0, 0, 0.8f});
    destIn->setCompositingMode(CompositingMode::DestinationIn);
    isolated->addSublayer(destIn);
    root->addSublayer(isolated);

    auto filtered = checkerboard(Rect(100, 100, 100, 50));
    auto curve = std::make_shared<LuminanceCurveMapFilter>(std::array<double, 4>{0.2, 0.4, 0.6, 0.8}, 0.5);
    auto aberration = std::make_shared<ChromaticAberrationFilter>();
    aberration->setRedOffset({-2, 0});
    aberration->setBlueOffset({2, 0});
    filtered->setFilters({curve, aberration});
    root->addSublayer(filtered);

    auto colorMapBackdrop = std::make_shared<BackdropLayer>();
    colorMapBackdrop->setFrame(Rect(110, 155, 80, 20));
    colorMapBackdrop->setTracksLuma(true);
    auto colorMapFilter = std::make_shared<LuminanceColorMapFilter>();
    colorMapFilter->setColorMap(std::make_shared<SolidBitmap>(Size{256, 1}, Color{0.3f, 0.3f, 0.3f, 1.0f}));
    colorMapFilter->setAmount(1.0);
    colorMapBackdrop->setFilters({colorMapFilter});
    root->addSublayer(colorMapBackdrop);

    auto meshed = checkerboard(Rect(40, 40, 80, 80));
    std::vector<MeshVertex> vertices = {
        {{0, 0}, {0.05f, 0.0f, 0}},
        {{1, 0}, {0.95f, 0.05f, 0}},
        {{1, 1}, {1.0f, 0.95f, 0}},
        {{0, 1}, {0.0f, 1.0f, 0}},
    };
    meshed->setMeshTransform(MeshTransform::create(std::move(vertices), {MeshFace{{0, 1, 2, 3}, {0, 0, 0, 0}}}));
    root->addSublayer(meshed);

    assertDeclarationsComplete(
        root,
        3,
        [&](int frame) {
            masked->setInvertsMask(frame % 2 == 1);
        }
    );
}

} // namespace

namespace iprtest {

void registerDeclarationAuditTests(std::vector<NamedSuiteCase> &cases) {
    cases.push_back({"DeclarationAudit", "PlainAndGroupOpacityScenesDeclareEveryAccess", testPlainAndGroupOpacityScenesDeclareEveryAccess});
    cases.push_back({"DeclarationAudit", "FilterScenesDeclareEveryAccess", testFilterScenesDeclareEveryAccess});
    cases.push_back({"DeclarationAudit", "BackdropGroupWithRetentionDeclaresEveryAccess", testBackdropGroupWithRetentionDeclaresEveryAccess});
    cases.push_back({"DeclarationAudit", "ProjectionAndCornerMaskScenesDeclareEveryAccess", testProjectionAndCornerMaskScenesDeclareEveryAccess});
    cases.push_back({"DeclarationAudit", "FieldAndPortalScenesDeclareEveryAccess", testFieldAndPortalScenesDeclareEveryAccess});
    cases.push_back({"DeclarationAudit", "MeshGradientMaskAndLumaScenesDeclareEveryAccess", testMeshGradientMaskAndLumaScenesDeclareEveryAccess});
}

} // namespace iprtest
