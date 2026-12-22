//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Support/VulkanTestSupport.h"
#include "Path/Path.h"
#include "Rendering/GradientDraw.h"
#include "Rendering/HalfPrecision.h"
#include "Scene/AlphaSmoothThresholdFilter.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/BackdropLayer.h"
#include "Scene/BlurFilter.h"
#include "Scene/ChromaticAberrationFilter.h"
#include "Scene/ColorBrightnessFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/GradientLayer.h"
#include "Scene/LuminanceColorMapFilter.h"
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
#include "Vulkan/Contents/ContentRegistry.h"
#include "Vulkan/Filters/FilterRegistry.h"
#include "Vulkan/LayerRenderer.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace ipr;
using namespace ipr::vulkan;
using iprtest::ReadbackContents;
using iprtest::requireNoValidationIssues;
using iprtest::sharedDevicePtr;

namespace {

struct Fixture {
    std::shared_ptr<Device> device = sharedDevicePtr();
    std::shared_ptr<OffscreenOutput> output;
    vulkan::LayerRenderer renderer{device};
    std::shared_ptr<Layer> root;

    explicit Fixture(uint32_t width = 64, uint32_t height = 64)
        : output(std::make_shared<OffscreenOutput>(*device, width, height)),
          root(layer(Rect(0, 0, width, height))) {
        renderer.setRenderScale(1);
        renderer.setLayer(root);
        renderer.setOutput(output);
        renderer.frameEncoder().setAuditsDeclarations(true);
        renderer.frameEncoder().setValidatesUsages(true);
    }

    static std::shared_ptr<Layer> layer(Rect frame, std::optional<Color> background = std::nullopt) {
        auto result = std::make_shared<Layer>();
        result->setFrame(frame);
        if (background) {
            result->setBackgroundColor(*background);
        }
        return result;
    }

    ReadbackContents render() {
        CHECK(renderer.renderIfNeeded());
        const FrameEncoder &encoder = renderer.frameEncoder();
        CHECK_EQUAL(encoder.undeclaredAccessCount(), 0u);
        CHECK_EQUAL(encoder.uncoveredAccessCount(), 0u);
        CHECK_EQUAL(encoder.usageDefectCount(), 0u);
        CHECK_EQUAL(encoder.usageConflictCount(), 0u);
        auto contents = iprtest::readImageLevel(*device, *output->image());
        iprtest::require(contents.has_value(), "the output could not be read back");
        return std::move(*contents);
    }
};

bool nearRGBA(const ReadbackContents &contents, uint32_t x, uint32_t y, std::array<int, 4> rgba, int tolerance = 2) {
    const auto actual = contents.rgba(x, y);
    for (size_t channel = 0; channel < 4; ++channel) {
        if (std::abs(static_cast<int>(actual[channel]) - rgba[channel]) > tolerance) {
            std::fprintf(
                stderr,
                "texel (%u, %u) is %d %d %d %d (RGBA), expected %d %d %d %d\n",
                x,
                y,
                actual[0],
                actual[1],
                actual[2],
                actual[3],
                rgba[0],
                rgba[1],
                rgba[2],
                rgba[3]
            );
            return false;
        }
    }
    return true;
}

void testEmptyRootClearsTheOutput() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    fixture.root->setBackgroundColor({1, 0, 0, 1});
    fixture.render();
    fixture.root->setBackgroundColor({0, 0, 0, 0});
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 0, 0, {0, 0, 0, 0}));
    CHECK(nearRGBA(contents, 63, 63, {0, 0, 0, 0}));
    CHECK_EQUAL(fixture.renderer.submittedFrameCount(), 2u);
    requireNoValidationIssues(baseline);
}

void testSolidLayersCompositeInOrder() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    fixture.root->addSublayer(Fixture::layer(Rect(8, 8, 24, 24), Color{1, 0, 0, 1}));
    auto blue = Fixture::layer(Rect(16, 16, 24, 24), Color{0, 0, 1, 1});
    blue->setOpacity(0.5);
    fixture.root->addSublayer(blue);
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 2, 2, {255, 255, 255, 255}));
    CHECK(nearRGBA(contents, 10, 10, {255, 0, 0, 255}));
    CHECK(nearRGBA(contents, 20, 20, {128, 0, 128, 255}));
    CHECK(nearRGBA(contents, 36, 36, {128, 128, 255, 255}));
    requireNoValidationIssues(baseline);
}

void testRoundedBackgroundIsClipped() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    auto rounded = Fixture::layer(Rect(16, 16, 32, 32), Color{0, 1, 0, 1});
    rounded->setCornerRadius(8);
    fixture.root->addSublayer(rounded);
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 16, 16, {255, 255, 255, 255}));
    CHECK(nearRGBA(contents, 32, 32, {0, 255, 0, 255}));
    CHECK(nearRGBA(contents, 16, 32, {0, 255, 0, 255}));
    requireNoValidationIssues(baseline);
}

void testGroupOpacityDrawsOffscreen() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    auto group = Fixture::layer(Rect(0, 0, 64, 64));
    group->setOpacity(0.5);
    group->addSublayer(Fixture::layer(Rect(0, 0, 32, 32), Color{1, 0, 0, 1}));
    group->addSublayer(Fixture::layer(Rect(16, 0, 32, 32), Color{1, 0, 0, 1}));
    fixture.root->addSublayer(group);
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 8, 8, {128, 0, 0, 128}));
    CHECK(nearRGBA(contents, 24, 8, {128, 0, 0, 128}));
    CHECK(nearRGBA(contents, 8, 48, {0, 0, 0, 0}));
    requireNoValidationIssues(baseline);
}

class UnregisteredFilter final : public Filter {
public:
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<UnregisteredFilter>(*this); }
};

void testUnregisteredExternalFilterReportsDiagnostic() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 1});
    layer->setFilters({std::make_shared<UnregisteredFilter>()});
    fixture.root->addSublayer(layer);
    unsigned errorCount = 0;
    {
        ScopedDiagnosticSink sink([&](const Diagnostic &diag) {
            if (diag.level == DiagnosticLevel::Error) {
                ++errorCount;
            }
        });
        fixture.render();
    }
    CHECK_GREATER_EQUAL(errorCount, 1u);
    CHECK_EQUAL(fixture.renderer.submittedFrameCount(), 1u);
    requireNoValidationIssues(baseline);
}

class RegisteredClearFilter final : public Filter {
public:
    explicit RegisteredClearFilter(Color fill) : fill_(fill) {}
    const Color &fill() const { return fill_; }
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<RegisteredClearFilter>(*this); }

private:
    Color fill_;
};

class RegisteredClearFilterPass final : public FilterPass {
public:
    explicit RegisteredClearFilterPass(const RegisteredClearFilter &model) : model_(model) {}

    std::optional<rendering::FilterOutput> apply(
        const rendering::FilterInputs &,
        FilterContext &context
    ) override {
        rendering::SurfaceRef out = context.acquireOutput ? context.acquireOutput() : nullptr;
        if (!out) {
            return std::nullopt;
        }
        const Color &fill = model_.fill();
        const size_t op = context.encoder.beginDraw({
            out,
            rendering::LoadAction::clear,
            rendering::StoreAction::store,
            {fill.red, fill.green, fill.blue, fill.alpha},
        });
        context.encoder.endDraw(op);
        return rendering::FilterOutput{out, colorEncoding()};
    }

private:
    const RegisteredClearFilter &model_;
};

class RegisteredContent final : public ImageContent {
public:
    explicit RegisteredContent(Color fill) : ImageContent(nullptr), fill_(fill) {}
    const Color &fill() const { return fill_; }
    Size contentSize(double scale) override { return {16 * scale, 16 * scale}; }
    std::shared_ptr<LayerContent> makeCopy() const override { return std::make_shared<RegisteredContent>(fill_); }

private:
    Color fill_;
};

class RegisteredContentRasterizer final : public ContentRasterizer {
public:
    explicit RegisteredContentRasterizer(RegisteredContent &model) : model_(model) {}
    LayerContent &model() const override { return model_; }
    bool isImageContent() const override { return false; }
    rendering::SurfaceRef standaloneSurface(Size, ContentContext &context) override {
        Image::Descriptor descriptor;
        descriptor.width = 16;
        descriptor.height = 16;
        descriptor.format = imageFormat(PixelFormat::BGRA8Unorm, context.device.capabilities());
        descriptor.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        auto img = Image::create(context.device, descriptor);
        if (!img) {
            return nullptr;
        }
        rendering::SurfaceRef surface = context.surfaces.surface(img);
        const Color &fill = model_.fill();
        const size_t op = context.encoder.beginDraw({
            surface,
            rendering::LoadAction::clear,
            rendering::StoreAction::store,
            {fill.red, fill.green, fill.blue, fill.alpha},
        });
        context.encoder.endDraw(op);
        return surface;
    }

private:
    RegisteredContent &model_;
};

void testExternalFactoriesExecuteCustomPassAndContent() {
    static const bool registered = [] {
        registerFilterPassFactory({
            matchesFilter<RegisteredClearFilter>,
            +[](const Filter &filter) -> std::unique_ptr<FilterPass> {
                return std::make_unique<RegisteredClearFilterPass>(
                    static_cast<const RegisteredClearFilter &>(filter)
                );
            },
            true,
        });
        registerContentRasterizerFactory({
            matchesContent<RegisteredContent>,
            +[](const std::shared_ptr<LayerContent> &content) -> std::shared_ptr<ContentRasterizer> {
                return std::make_shared<RegisteredContentRasterizer>(
                    static_cast<RegisteredContent &>(*content)
                );
            },
            true,
        });
        return true;
    }();
    (void)registered;

    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});

    auto filtered = Fixture::layer(Rect(4, 4, 24, 24), Color{1, 0, 0, 1});
    filtered->setFilters({std::make_shared<RegisteredClearFilter>(Color{0, 1, 0, 1})});
    fixture.root->addSublayer(filtered);

    auto customContent = Fixture::layer(Rect(36, 36, 16, 16));
    customContent->setContent(std::make_shared<RegisteredContent>(Color{0, 0, 1, 1}));
    fixture.root->addSublayer(customContent);

    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 16, 16, {0, 255, 0, 255}));
    CHECK(nearRGBA(contents, 44, 44, {0, 0, 255, 255}));
    requireNoValidationIssues(baseline);
}

void testPathShadowSamplesCoreMask() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    auto shadowed = Fixture::layer(Rect(8, 16, 32, 32), Color{0, 0, 1, 1});
    shadowed->setShadowOpacity(1);
    shadowed->setShadowRadius(2);
    shadowed->setShadowOffset({20, 0});
    shadowed->setShadowPath(Path::ellipse(Rect(0, 0, 32, 32)).data());
    fixture.root->addSublayer(shadowed);
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 20, 32, {0, 0, 255, 255}));
    CHECK(contents.rgba(54, 32)[3] > 200);
    const uint8_t edge = contents.rgba(60, 32)[3];
    CHECK(edge > 30 && edge < 225);
    CHECK(nearRGBA(contents, 60, 4, {0, 0, 0, 0}));
    requireNoValidationIssues(baseline);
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
    const uint64_t baseline = fixture.device->validationIssueCount();
    fixture.root->addSublayer(shadowedLayer(Rect(8, 8, 32, 32), 0));
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 20, 20, {0, 0, 255, 255}));
    CHECK(contents.rgba(44, 44)[3] > 200);
    const uint8_t edge = contents.rgba(48, 30)[3];
    CHECK(edge > 30 && edge < 225);
    CHECK(nearRGBA(contents, 60, 60, {0, 0, 0, 0}));
    requireNoValidationIssues(baseline);
}

void testRoundedShadowFollowsCorners() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    fixture.root->addSublayer(shadowedLayer(Rect(8, 8, 32, 32), 6));
    const ReadbackContents contents = fixture.render();
    CHECK(contents.rgba(44, 30)[3] > 200);
    CHECK(contents.rgba(47, 47)[3] < 60);
    requireNoValidationIssues(baseline);
}

void testPunchoutShadowLeavesTheLayerArea() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    auto layer = Fixture::layer(Rect(16, 16, 32, 32));
    layer->setCornerRadius(4);
    layer->setShadowOpacity(1);
    layer->setShadowRadius(2);
    layer->setShadowPathIsBounds(true);
    layer->setPunchoutShadow(true);
    layer->setShadowOffset({0, 0});
    fixture.root->addSublayer(layer);
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 32, 32, {0, 0, 0, 0}));
    const uint8_t halo = contents.rgba(32, 48)[3];
    CHECK(halo > 60 && halo < 160);
    CHECK(contents.rgba(32, 51)[3] > 5);
    requireNoValidationIssues(baseline);
}

void testRotatedLayerIsProjected() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    auto rotated = Fixture::layer(Rect(16, 16, 32, 32), Color{0, 0, 1, 1});
    rotated->setTransform(Transform3D::rotation(M_PI / 4, 0, 0, 1));
    fixture.root->addSublayer(rotated);
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 32, 32, {0, 0, 255, 255}));
    CHECK(nearRGBA(contents, 32, 12, {0, 0, 255, 255}));
    CHECK(nearRGBA(contents, 17, 17, {0, 0, 0, 0}));
    requireNoValidationIssues(baseline);
}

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
                // Premultiplied BGRA8, matching ImageSource::rasterize's contract.
                const std::array<uint8_t, 4> bgra = !bottom
                    ? (right ? std::array<uint8_t, 4>{0, 255, 0, 255} : std::array<uint8_t, 4>{0, 0, 255, 255})
                    : (right ? std::array<uint8_t, 4>{128, 128, 128, 128} : std::array<uint8_t, 4>{255, 0, 0, 255});
                std::copy(bgra.begin(), bgra.end(), pixels.begin() + (y * width + x) * 4);
            }
        }
        return true;
    }

private:
    double size_;
};

void testImageContentDrawsFromAtlasAndStandaloneMipmaps() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    auto image = Fixture::layer(Rect(16, 16, 32, 32));
    image->setContent(std::make_shared<ImageContent>(std::make_shared<QuadrantImage>(32)));
    fixture.root->addSublayer(image);
    ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 22, 22, {255, 0, 0, 255}));
    CHECK(nearRGBA(contents, 42, 22, {0, 255, 0, 255}));
    CHECK(nearRGBA(contents, 22, 42, {0, 0, 255, 255}));
    CHECK(nearRGBA(contents, 42, 42, {128, 128, 128, 128}));
    CHECK(nearRGBA(contents, 8, 8, {0, 0, 0, 0}));

    image->setPosition({40, 40});
    contents = fixture.render();
    CHECK(nearRGBA(contents, 30, 30, {255, 0, 0, 255}));
    CHECK(nearRGBA(contents, 50, 50, {128, 128, 128, 128}));

    // Minified below 0.5x (`kMinificationThreshold`): standalone trilinear mipmapped surface.
    auto minified = Fixture::layer(Rect(0, 0, 16, 16));
    minified->setContent(std::make_shared<ImageContent>(std::make_shared<QuadrantImage>(128)));
    fixture.root->addSublayer(minified);
    contents = fixture.render();
    CHECK(nearRGBA(contents, 3, 3, {255, 0, 0, 255}));
    CHECK(nearRGBA(contents, 12, 3, {0, 255, 0, 255}));
    requireNoValidationIssues(baseline);
}

std::shared_ptr<ShapeLayer> shape(Rect frame, const Path &path) {
    auto layer = std::make_shared<ShapeLayer>();
    layer->setFrame(frame);
    layer->setPath(path.data());
    return layer;
}

void testFilledPathStrokeAndTranslucentAtlas() {
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto circle = shape(Rect(16, 16, 32, 32), Path::ellipse(Rect(0, 0, 32, 32)));
        circle->setFillColor({1, 0, 0, 1});
        fixture.root->addSublayer(circle);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 32, 32, {255, 0, 0, 255}));
        CHECK(nearRGBA(contents, 32, 18, {255, 0, 0, 255}));
        CHECK(nearRGBA(contents, 17, 17, {0, 0, 0, 0}));
        const uint8_t alpha = contents.rgba(20, 20)[3];
        CHECK(alpha > 40 && alpha < 160);
        requireNoValidationIssues(baseline);
    }
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto square = shape(Rect(16, 16, 32, 32), Path::rectangle(Rect(4, 4, 24, 24)));
        square->setFillColor({1, 0, 0, 1});
        square->setStrokeColor({0, 0, 1, 1});
        path::StrokeStyle style;
        style.width = 4;
        square->setStroke(style);
        fixture.root->addSublayer(square);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 32, 32, {255, 0, 0, 255}));
        CHECK(nearRGBA(contents, 20, 32, {0, 0, 255, 255}));
        CHECK(nearRGBA(contents, 23, 32, {255, 0, 0, 255}));
        CHECK(nearRGBA(contents, 17, 32, {0, 0, 0, 0}));
        requireNoValidationIssues(baseline);
    }
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto circle = shape(Rect(16, 16, 32, 32), Path::ellipse(Rect(0, 0, 32, 32)));
        circle->setFillColor({0, 1, 0, 0.5f});
        fixture.root->addSublayer(circle);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 32, 32, {0, 128, 0, 128}));
        CHECK(nearRGBA(contents, 17, 17, {0, 0, 0, 0}));
        requireNoValidationIssues(baseline);
    }
}

void testCornerMaskClipsSublayers() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    auto container = Fixture::layer(Rect(8, 8, 48, 48));
    container->setCornerRadius(12);
    container->setClipToBounds(true);
    container->addSublayer(Fixture::layer(Rect(-8, -8, 64, 64), Color{1, 0, 0, 1}));
    container->addSublayer(Fixture::layer(Rect(24, 24, 16, 16), Color{0, 0, 1, 1}));
    fixture.root->addSublayer(container);
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 8, 8, {255, 255, 255, 255}));
    CHECK(nearRGBA(contents, 55, 55, {255, 255, 255, 255}));
    CHECK(nearRGBA(contents, 40, 40, {0, 0, 255, 255}));
    CHECK(nearRGBA(contents, 30, 30, {255, 0, 0, 255}));
    CHECK(nearRGBA(contents, 12, 32, {255, 0, 0, 255}));
    CHECK(nearRGBA(contents, 4, 32, {255, 255, 255, 255}));
    CHECK(nearRGBA(contents, 32, 60, {255, 255, 255, 255}));
    // On programmable-blending GPUs, the aliased corner-mask attachment handles the container
    // inside the single unbroken pass without splitting; without programmable blending, Vulkan
    // clips per entry in-pass when only one child crosses the curved corners.
    if (fixture.device->capabilities().supportsRasterizationOrderColorAttachmentAccess &&
        fixture.device->capabilities().supportsIndependentBlend) {
        CHECK_EQUAL(fixture.renderer.cornerMaskCount(), 1u);
        CHECK_EQUAL(fixture.renderer.frameEncoder().lastSchedule().passes, 1u);
    } else {
        CHECK_EQUAL(fixture.renderer.cornerMaskCount(), 0u);
    }

    // When a second child also crosses the curved corner boundary, the packed corner-mask path runs.
    container->addSublayer(Fixture::layer(Rect(24, 24, 32, 32), Color{0, 1, 0, 1}));
    const ReadbackContents masked = fixture.render();
    CHECK(nearRGBA(masked, 8, 8, {255, 255, 255, 255}));
    CHECK(nearRGBA(masked, 55, 55, {255, 255, 255, 255}));
    CHECK(nearRGBA(masked, 40, 40, {0, 255, 0, 255}));
    CHECK(nearRGBA(masked, 30, 30, {255, 0, 0, 255}));
    CHECK(nearRGBA(masked, 32, 60, {255, 255, 255, 255}));
    CHECK_GREATER(fixture.renderer.cornerMaskCount(), 0u);
    requireNoValidationIssues(baseline);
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

void testPointwiseFiltersAndColorMatrices() {
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 1});
        layer->setFilters({swapRedAndBlue()});
        fixture.root->addSublayer(layer);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 32, 32, {0, 0, 255, 255}));
        CHECK(nearRGBA(contents, 8, 8, {0, 0, 0, 0}));
        requireNoValidationIssues(baseline);
    }
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 0.6f});
        auto threshold = std::make_shared<AlphaThresholdFilter>();
        threshold->setAmount(0.5);
        threshold->setColor({0, 1, 0, 1});
        layer->setFilters({threshold});
        fixture.root->addSublayer(layer);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 32, 32, {0, 255, 0, 255}));
        requireNoValidationIssues(baseline);
    }
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{0.4f, 0.4f, 0.4f, 1});
        auto brightness = std::make_shared<ColorBrightnessFilter>();
        brightness->setAmount(0.2);
        layer->setFilters({brightness});
        fixture.root->addSublayer(layer);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 32, 32, {153, 153, 153, 255}));
        requireNoValidationIssues(baseline);
    }
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 0.5f});
        auto pair = std::make_shared<OpacityPairFilter>();
        pair->setAmount(0.5);
        layer->setFilters({pair});
        fixture.root->addSublayer(layer);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 32, 32, {85, 0, 0, 85}));
        requireNoValidationIssues(baseline);
    }
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 0.5f});
        auto smooth = std::make_shared<AlphaSmoothThresholdFilter>();
        smooth->setStart(0.25);
        smooth->setEnd(0.75);
        smooth->setAmount(0.5);
        smooth->setColor({0, 0, 1, 1});
        layer->setFilters({smooth});
        fixture.root->addSublayer(layer);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 32, 32, {0, 0, 128, 128}));
        requireNoValidationIssues(baseline);
    }
}

double stepCoverage(double x, double edge, double sigma) {
    return 0.5 * std::erfc(-(x - edge) / (sigma * std::sqrt(2.0)));
}

double intervalCoverage(double x, double lo, double hi, double sigma) {
    return stepCoverage(x, lo, sigma) - stepCoverage(x, hi, sigma);
}

void checkBlurredSquare(double radius, int tolerance) {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 1});
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(radius);
    layer->setFilters({blur});
    fixture.root->addSublayer(layer);
    const ReadbackContents contents = fixture.render();

    int worst = 0;
    for (uint32_t y = 0; y < 64; y += 3) {
        for (uint32_t x = 0; x < 64; x += 3) {
            const double coverage = intervalCoverage(x + 0.5, 16, 48, radius) * intervalCoverage(y + 0.5, 16, 48, radius);
            const int expected = static_cast<int>(std::lround(coverage * 255));
            const auto pixel = contents.rgba(x, y);
            worst = std::max({worst, std::abs(int(pixel[0]) - expected), std::abs(int(pixel[3]) - expected)});
            CHECK(pixel[1] == 0 && pixel[2] == 0);
        }
    }
    if (worst > tolerance) {
        std::fprintf(stderr, "blur radius %g is %d levels from analytic Gaussian (tolerance %d)\n", radius, worst, tolerance);
    }
    CHECK(worst <= tolerance);
    CHECK(std::abs(int(contents.rgba(14, 32)[3]) - int(contents.rgba(49, 32)[3])) <= 1);
    CHECK(std::abs(int(contents.rgba(32, 14)[3]) - int(contents.rgba(32, 49)[3])) <= 1);
    requireNoValidationIssues(baseline);
}

void testGaussianBlurNarrowDownsampledAndNormalized() {
    checkBlurredSquare(2, 4);
    checkBlurredSquare(10, 8);

    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{0, 0, 1, 1});
    layer->addSublayer(Fixture::layer(Rect(0, 0, 16, 32), Color{1, 0, 0, 1}));
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(4);
    blur->setNormalizesEdges(true);
    layer->setFilters({blur});
    fixture.root->addSublayer(layer);
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 17, 17, {255, 0, 0, 255}, 3));
    CHECK(nearRGBA(contents, 46, 46, {0, 0, 255, 255}, 3));
    CHECK(nearRGBA(contents, 8, 8, {255, 255, 255, 255}));
    const auto seam = contents.rgba(32, 32);
    CHECK(seam[0] > 64 && seam[0] < 192 && seam[2] > 64 && seam[2] < 192 && seam[3] == 255);
    requireNoValidationIssues(baseline);
}

std::shared_ptr<Layer> backdropScene(Fixture &fixture) {
    fixture.root->setBackgroundColor({1, 1, 1, 1});
    fixture.root->addSublayer(Fixture::layer(Rect(0, 0, 32, 64), Color{1, 0, 0, 1}));
    return fixture.root;
}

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

void testBackdropCapturesAndVibrancy() {
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        backdropScene(fixture);
        auto backdrop = std::make_shared<BackdropLayer>();
        backdrop->setFrame(Rect(16, 16, 32, 32));
        backdrop->setFilters({swapRedAndBlue()});
        fixture.root->addSublayer(backdrop);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 20, 32, {0, 0, 255, 255}));
        CHECK(nearRGBA(contents, 40, 32, {255, 255, 255, 255}));
        CHECK(nearRGBA(contents, 8, 32, {255, 0, 0, 255}));
        requireNoValidationIssues(baseline);
    }
    {
        const float grey = 252.0f / 255;
        for (const bool nested : {false, true}) {
            Fixture fixture;
            const uint64_t baseline = fixture.device->validationIssueCount();
            fixture.renderer.setRecordsFrameMetrics(true);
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
            const ReadbackContents contents = fixture.render();
            CHECK(nearRGBA(contents, 32, 32, {205, 205, 205, 255}));
            CHECK(nearRGBA(contents, 4, 4, {252, 252, 252, 255}));
            if (!nested && fixture.device->capabilities().supportsRasterizationOrderColorAttachmentAccess) {
                CHECK_GREATER_EQUAL(fixture.renderer.frameMetrics().inPlaceBackdropStages, 1u);
            }
            if (nested) {
                CHECK_EQUAL(fixture.renderer.frameMetrics().backdropCaptures, 0u);
            }
            requireNoValidationIssues(baseline);
        }
    }
}

void testVariableBlurAndImageShadow() {
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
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
        const ReadbackContents contents = fixture.render();
        const auto blurred = contents.rgba(28, 32);
        CHECK(blurred[2] > 80 && blurred[2] < 176 && blurred[0] >= 245 && blurred[3] >= 245);
        CHECK(contents.rgba(10, 32)[3] < contents.rgba(18, 32)[3]);
        CHECK(nearRGBA(contents, 41, 32, {255, 0, 0, 255}));
        CHECK(nearRGBA(contents, 45, 32, {255, 255, 255, 255}));
        requireNoValidationIssues(baseline);
    }
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto circle = shape(Rect(12, 8, 32, 32), Path::ellipse(Rect(0, 0, 32, 32)));
        circle->setFillColor({1, 0, 0, 1});
        circle->setShadowOpacity(1);
        circle->setShadowColor(Color{0, 0, 1, 1});
        circle->setShadowRadius(2);
        circle->setShadowOffset({8, 12});
        fixture.root->addSublayer(circle);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 28, 24, {255, 0, 0, 255}));
        const auto shadow = contents.rgba(44, 44);
        CHECK(shadow[0] == 0 && shadow[1] == 0 && shadow[3] > 230 && shadow[2] == shadow[3]);
        const auto edge = contents.rgba(36, 52);
        CHECK(edge[0] == 0 && edge[1] == 0 && edge[3] > 20 && edge[3] < 235);
        requireNoValidationIssues(baseline);
    }
}

std::shared_ptr<SDFLayer> glassScene(Fixture &fixture) {
    backdropScene(fixture);
    fixture.root->addSublayer(Fixture::layer(Rect(0, 40, 64, 6), Color{0, 0, 1, 1}));
    auto shapeLayer = std::make_shared<SDFLayer>();
    shapeLayer->setFrame(Rect(0, 0, 64, 64));
    shapeLayer->setEffect(SDFOutputEffect{});
    shapeLayer->setCompositesInParent(false);
    auto element = std::make_shared<SDFElementLayer>();
    element->setFrame(Rect(12, 12, 40, 40));
    element->setCornerRadius(8);
    element->setCornerCurve(CornerCurve::Circular);
    shapeLayer->addSublayer(element);
    fixture.root->addSublayer(shapeLayer);
    return shapeLayer;
}

void testGlassBackgroundAndForeground() {
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto glass = std::make_shared<GlassBackgroundFilter>();
        glass->setShape(glassScene(fixture));
        fixture.root->setFilters({glass});
        const ReadbackContents contents = fixture.render();
        CHECK_EQUAL(contents.rgba(32, 32)[3], 255u);
        CHECK(nearRGBA(contents, 2, 2, {0, 0, 0, 0}));
        requireNoValidationIssues(baseline);
    }
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto glass = std::make_shared<GlassForegroundFilter>();
        glass->setShape(glassScene(fixture));
        fixture.root->setFilters({glass});
        fixture.render();
        requireNoValidationIssues(baseline);
    }
}

std::shared_ptr<SDFElementLayer> sdfElement(Rect frame, double radius) {
    auto element = std::make_shared<SDFElementLayer>();
    element->setFrame(frame);
    element->setCornerRadius(radius);
    element->setCornerCurve(CornerCurve::Circular);
    return element;
}

void testAllSDFFieldVariants() {
    for (int kind = 0; kind <= 6; ++kind) {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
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
        const ReadbackContents contents = fixture.render();
        const auto inside = contents.rgba(20, 20);
        CHECK(inside[0] != 51 || inside[1] != 51 || inside[2] != 51);
        if ((kind == 1 || kind == 2) &&
            fixture.device->capabilities().supportsRasterizationOrderColorAttachmentAccess) {
            // Single-pass programmable SDF blending executes all elements in one field pass
            // followed by the final composite pass.
            CHECK_LESS_EQUAL(fixture.renderer.frameEncoder().lastSchedule().passes, 2u);
        }
        requireNoValidationIssues(baseline);
    }
}

void testBoundedBackdropAccumulatorsDrawInBounds() {
    {
        Fixture fixture(128, 128);
        const uint64_t baseline = fixture.device->validationIssueCount();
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

        const ReadbackContents contents = fixture.render();
        const auto top = contents.rgba(64, 10);
        CHECK(top[0] > 200 && top[2] < 60 && top[3] == 255);
        CHECK(nearRGBA(contents, 64, 96, {26, 26, 255, 255}, 3));
        CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
        requireNoValidationIssues(baseline);
    }
    {
        const float grey = 252.0f / 255.0f;
        Fixture fixture(128, 128);
        const uint64_t baseline = fixture.device->validationIssueCount();
        fixture.root->setBackgroundColor({1, 1, 1, 1});
        auto group = Fixture::layer(Rect(0, 0, 128, 128));
        group->setFilters({swapRedAndBlue()});
        group->addSublayer(Fixture::layer(Rect(16, 56, 64, 64), Color{grey, grey, grey, 1}));
        group->addSublayer(vibrantTitle(Rect(24, 64, 48, 48), 0.2));
        fixture.root->addSublayer(group);

        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 48, 88, {205, 205, 205, 255}));
        CHECK(nearRGBA(contents, 20, 60, {252, 252, 252, 255}));
        CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
        requireNoValidationIssues(baseline);
    }
}

void testBackdropInAMaskedCornerUnderProjection() {
    Fixture fixture(128, 128);
    const uint64_t baseline = fixture.device->validationIssueCount();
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

    const ReadbackContents contents = fixture.render();
    CHECK_GREATER_EQUAL(fixture.renderer.cornerMaskCount(), 1u);
    const uint32_t sampleX = static_cast<uint32_t>(
        std::lround(64 + (38 - 64) * std::cos(angle) - (30 - 64) * std::sin(angle))
    );
    const uint32_t sampleY = static_cast<uint32_t>(
        std::lround(64 + (38 - 64) * std::sin(angle) + (30 - 64) * std::cos(angle))
    );
    const auto halved = contents.rgba(sampleX, sampleY);
    CHECK(halved[0] > 90 && halved[0] < 140 && halved[3] == 255);
    CHECK_EQUAL(fixture.renderer.frameEncoder().usageDefectCount(), 0u);
    requireNoValidationIssues(baseline);
}

void testPortalLayerOutputAndRasterCache() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});

    auto cached = Fixture::layer(Rect(4, 4, 24, 24), Color{1, 0, 0, 1});
    cached->setOpacity(0.95);
    fixture.root->addSublayer(cached);

    auto portal = std::make_shared<PortalLayer>();
    portal->setFrame(Rect(36, 4, 24, 24));
    portal->setSourceLayer(cached);
    fixture.root->addSublayer(portal);

    auto outputCopy = Fixture::layer(Rect(4, 36, 24, 24));
    outputCopy->setContent(std::make_shared<LayerOutputContent>(std::make_shared<LayerOutput>(cached)));
    fixture.root->addSublayer(outputCopy);

    ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 16, 16, {255, 13, 13, 255}, 4));
    // PortalLayer replays the source subtree without inheriting the source layer's own opacity.
    CHECK(nearRGBA(contents, 48, 16, {255, 0, 0, 255}, 4));
    CHECK(nearRGBA(contents, 16, 48, {255, 13, 13, 255}, 4));

    // Move another layer across multiple frames so `cached` is admitted and reused from Core's
    // persistent raster cache even when positioned outside the root clip.
    auto marker = Fixture::layer(Rect(40, 40, 16, 16), Color{0, 1, 0, 1});
    fixture.root->addSublayer(marker);
    fixture.renderer.setRecordsFrameMetrics(true);
    cached->setFrame(Rect(999, 999, 24, 24));
    portal->setHidesSourceLayer(true);
    for (int frame = 0; frame < 4; ++frame) {
        marker->setPosition(Point(48.0 + frame, 48.0));
        contents = fixture.render();
        CHECK(nearRGBA(contents, 48, 16, {255, 0, 0, 255}, 4));
        CHECK(nearRGBA(contents, 16, 48, {255, 13, 13, 255}, 4));
    }
    CHECK(fixture.renderer.frameMetrics().rasterCacheHits > 0);
    requireNoValidationIssues(baseline);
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

void testLuminanceCurveMapAndColorMapFilters() {
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 0, 0, 1});
        auto saturate = std::make_shared<ColorMatrixFilter>();
        saturate->setColorMatrix(ColorMatrix::saturation(0.0f));
        auto curve = std::make_shared<LuminanceCurveMapFilter>(std::array<double, 4>{0.6, 0.6, 0.6, 0.6}, 0.5);
        layer->setFilters({saturate, curve});
        fixture.root->addSublayer(layer);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 32, 32, {104, 104, 104, 255}));
        requireNoValidationIssues(baseline);
    }
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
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

        const ReadbackContents contents = fixture.render();
        const auto light = contents.rgba(16, 32);
        CHECK(light[0] < 110 && light[1] < 110 && light[2] < 110 && light[3] == 255);
        const auto dark = contents.rgba(48, 32);
        CHECK(dark[0] > 150 && dark[1] > 150 && dark[2] > 150 && dark[3] == 255);
        requireNoValidationIssues(baseline);
    }
}

void testChromaticAberrationMovesChannelsAndExtendsEdges() {
    for (const bool extendsEdges : {false, true}) {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto layer = Fixture::layer(Rect(16, 16, 32, 32), Color{1, 1, 1, 1});
        auto aberration = std::make_shared<ChromaticAberrationFilter>();
        aberration->setRedOffset({-4, 0});
        aberration->setBlueOffset({4, 0});
        aberration->setExtendsEdges(extendsEdges);
        layer->setFilters({aberration});
        fixture.root->addSublayer(layer);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 32, 32, {255, 255, 255, 255}));
        if (extendsEdges) {
            CHECK(nearRGBA(contents, 13, 32, {255, 255, 255, 255}));
            CHECK(nearRGBA(contents, 50, 32, {255, 255, 255, 255}));
        } else {
            CHECK(nearRGBA(contents, 13, 32, {85, 0, 0, 85}));
            CHECK(nearRGBA(contents, 50, 32, {0, 0, 85, 85}));
        }
        CHECK(nearRGBA(contents, 8, 32, {0, 0, 0, 0}));
        requireNoValidationIssues(baseline);
    }
}

void testDestinationInAndMultiplyCompositing() {
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        fixture.root->addSublayer(Fixture::layer(Rect(0, 0, 64, 64), Color{1, 0, 0, 1}));
        auto mask = Fixture::layer(Rect(16, 16, 32, 32), Color{0, 0, 0, 0.5f});
        mask->setCompositingMode(CompositingMode::DestinationIn);
        fixture.root->addSublayer(mask);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 32, 32, {128, 0, 0, 128}));
        CHECK(nearRGBA(contents, 4, 4, {0, 0, 0, 0}));
        CHECK(nearRGBA(contents, 60, 32, {0, 0, 0, 0}));
        CHECK(nearRGBA(contents, 32, 60, {0, 0, 0, 0}));
        requireNoValidationIssues(baseline);
    }
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        fixture.root->setBackgroundColor({1, 1, 1, 1});
        auto group = Fixture::layer(Rect(8, 8, 48, 48));
        group->setIsolatesCompositing(true);
        group->addSublayer(Fixture::layer(Rect(0, 0, 48, 48), Color{1, 0, 0, 1}));
        auto mask = Fixture::layer(Rect(16, 16, 16, 16), Color{0, 0, 0, 1});
        mask->setCompositingMode(CompositingMode::DestinationIn);
        group->addSublayer(mask);
        fixture.root->addSublayer(group);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 32, 32, {255, 0, 0, 255}));
        CHECK(nearRGBA(contents, 12, 12, {255, 255, 255, 255}));
        CHECK(nearRGBA(contents, 50, 50, {255, 255, 255, 255}));
        requireNoValidationIssues(baseline);
    }
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        fixture.root->addSublayer(Fixture::layer(Rect(0, 0, 64, 64), Color{1, 0.5f, 0.25f, 1}));
        auto tint = Fixture::layer(Rect(16, 16, 32, 32), Color{0.5f, 0.5f, 1, 1});
        tint->setCompositingMode(CompositingMode::Multiply);
        fixture.root->addSublayer(tint);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 32, 32, {128, 64, 64, 255}));
        CHECK(nearRGBA(contents, 4, 4, {0, 0, 0, 0}));
        requireNoValidationIssues(baseline);
    }
}

void testMaskMultipliesByItsAlphaAndMaskedBackdrop() {
    for (const bool inverts : {false, true}) {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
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
        const ReadbackContents contents = fixture.render();
        const std::array<int, 4> red{255, 0, 0, 255};
        const std::array<int, 4> blue{0, 0, 255, 255};
        const std::array<int, 4> white{255, 255, 255, 255};
        CHECK(nearRGBA(contents, 20, 20, inverts ? white : red));
        CHECK(nearRGBA(contents, 44, 20, inverts ? white : blue));
        CHECK(nearRGBA(contents, 20, 40, {255, 128, 128, 255}));
        CHECK(nearRGBA(contents, 44, 40, {128, 128, 255, 255}));
        CHECK(nearRGBA(contents, 12, 12, inverts ? red : white));
        CHECK(nearRGBA(contents, 52, 52, inverts ? blue : white));
        CHECK(nearRGBA(contents, 2, 2, white));
        requireNoValidationIssues(baseline);
    }
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        backdropScene(fixture);
        auto backdrop = std::make_shared<BackdropLayer>();
        backdrop->setFrame(Rect(16, 16, 32, 32));
        backdrop->setFilters({swapRedAndBlue()});
        auto mask = Fixture::layer(Rect(0, 0, 32, 16), Color{0, 0, 0, 1});
        auto half = Fixture::layer(Rect(0, 16, 32, 16), Color{0, 0, 0, 0.5f});
        auto maskRoot = Fixture::layer(Rect(0, 0, 32, 32));
        maskRoot->addSublayer(mask);
        maskRoot->addSublayer(half);
        backdrop->setMask(maskRoot);
        fixture.root->addSublayer(backdrop);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 20, 20, {0, 0, 255, 255}));
        CHECK(nearRGBA(contents, 20, 40, {128, 0, 128, 255}));
        CHECK(nearRGBA(contents, 40, 40, {255, 255, 255, 255}));
        CHECK(nearRGBA(contents, 8, 32, {255, 0, 0, 255}));
        requireNoValidationIssues(baseline);
    }
}

void checkMeshScene(bool depth) {
    constexpr double pi = 3.14159265358979;
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
    auto meshed = Fixture::layer(Rect(8, 8, 48, 48), Color{0.8, 0.8, 0.8, 1});
    meshed->addSublayer(Fixture::layer(Rect(0, 0, 24, 24), Color{1, 0, 0, 1}));
    meshed->addSublayer(Fixture::layer(Rect(24, 0, 24, 24), Color{0, 1, 0, 1}));
    meshed->addSublayer(Fixture::layer(Rect(0, 24, 24, 24), Color{0, 0, 1, 1}));
    meshed->addSublayer(Fixture::layer(Rect(30, 30, 30, 30), Color{1, 1, 0, 1}));
    const int columns = depth ? 4 : 2;
    std::vector<MeshVertex> vertices;
    for (int row = 0; row <= columns; ++row) {
        for (int column = 0; column <= columns; ++column) {
            const double u = static_cast<double>(column) / columns;
            const double v = static_cast<double>(row) / columns;
            double x = u;
            double y = v;
            double z = 0;
            if (depth) {
                z = 0.6 * std::sin(pi * u) * std::sin(pi * v);
            } else {
                x = u + 0.18 * std::sin(pi * v) * (u - 0.5) * 2 * (1 - std::fabs(u - 0.5)) + 0.07 * v * v;
                y = v + 0.12 * std::sin(pi * u) * std::sin(pi * v) + 0.05 * u * (1 - v);
            }
            vertices.push_back({
                {static_cast<float>(u), static_cast<float>(v)},
                {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)},
            });
        }
    }
    std::vector<MeshFace> faces;
    for (int row = 0; row < columns; ++row) {
        for (int column = 0; column < columns; ++column) {
            const uint32_t a = static_cast<uint32_t>(row * (columns + 1) + column);
            const uint32_t stride = static_cast<uint32_t>(columns + 1);
            faces.push_back({{a, a + 1, a + 1 + stride, a + stride}, {0, 0, 0, 0}});
        }
    }
    meshed->setMeshTransform(MeshTransform::create(
        std::move(vertices),
        faces,
        depth ? MeshDepthNormalization::Width : MeshDepthNormalization::None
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
    const ReadbackContents contents = fixture.render();
    CHECK(nearRGBA(contents, 1, 1, {0, 0, 0, 0}, 1));
    CHECK(nearRGBA(contents, 61, 1, {0, 0, 0, 0}, 1));
    CHECK(nearRGBA(contents, 1, 61, {0, 0, 0, 0}, 1));
    CHECK(nearRGBA(contents, 61, 61, {0, 0, 0, 0}, 1));
    if (depth) {
        CHECK(nearRGBA(contents, 17, 13, {255, 0, 0, 255}, 2));
        CHECK(nearRGBA(contents, 45, 17, {0, 255, 0, 255}, 2));
        CHECK(nearRGBA(contents, 21, 37, {0, 0, 255, 255}, 2));
        CHECK(nearRGBA(contents, 41, 33, {204, 204, 204, 255}, 2));
        CHECK(nearRGBA(contents, 45, 49, {255, 255, 0, 255}, 2));
    } else {
        CHECK(nearRGBA(contents, 21, 13, {255, 0, 0, 255}, 2));
        CHECK(nearRGBA(contents, 45, 21, {0, 255, 0, 255}, 2));
        CHECK(nearRGBA(contents, 17, 37, {0, 0, 255, 255}, 2));
        CHECK(nearRGBA(contents, 37, 37, {204, 204, 204, 255}, 2));
        CHECK(nearRGBA(contents, 41, 49, {255, 255, 0, 255}, 2));
    }
    requireNoValidationIssues(baseline);
}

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

std::shared_ptr<const MeshTransform> backdropWarpMesh(float z) {
    constexpr double pi = 3.14159265358979;
    std::vector<MeshVertex> vertices;
    for (int row = 0; row <= 6; ++row) {
        for (int column = 0; column <= 6; ++column) {
            const double u = column / 6.0;
            const double v = row / 6.0;
            const double x = u + 0.18 * std::sin(pi * v) * (u - 0.5) * 2 * (1 - std::fabs(u - 0.5)) + 0.07 * v * v;
            const double y = v + 0.12 * std::sin(pi * u) * std::sin(pi * v) + 0.05 * u * (1 - v);
            vertices.push_back({{static_cast<float>(u), static_cast<float>(v)}, {static_cast<float>(x), static_cast<float>(y), z}});
        }
    }
    std::vector<MeshFace> faces;
    for (int row = 0; row < 6; ++row) {
        for (int column = 0; column < 6; ++column) {
            const uint32_t a = static_cast<uint32_t>(row * 7 + column);
            faces.push_back({{a, a + 1, a + 8, a + 7}, {0, 0, 0, 0}});
        }
    }
    return MeshTransform::create(std::move(vertices), faces, MeshDepthNormalization::None, -1, true);
}

void testMeshTransformAndBackdropMeshReferences() {
    checkMeshScene(false);
    checkMeshScene(true);

    {
        constexpr double pi = 3.14159265358979;
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        addBackdropMeshCells(fixture);
        auto backdrop = std::make_shared<BackdropLayer>();
        backdrop->setFrame(Rect(24, -8, 56, 56));
        backdrop->setGroupName(std::string("Mesh"));
        backdrop->setMeshTransform(backdropWarpMesh(0.5f));
        backdrop->setTransform(Transform3D::rotation(-pi / 2, 0, 0, 1).scaled(1, -1, 1));
        fixture.root->addSublayer(backdrop);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 4, 4, {40, 40, 0, 255}, 1));
        CHECK(nearRGBA(contents, 4, 60, {40, 215, 255, 255}, 1));
        int displaced = 0;
        for (uint32_t y = 4; y < 52; y += 4) {
            for (uint32_t x = 28; x < 60; x += 4) {
                const auto rgba = contents.rgba(x, y);
                CHECK_EQUAL(rgba[3], 255u);
                const int cx = static_cast<int>(x / 8);
                const int cy = static_cast<int>(y / 8);
                const int baseR = 40 + 25 * cx;
                const int baseG = 40 + 25 * cy;
                const int baseB = ((cx + cy) & 1) ? 255 : 0;
                if (std::abs(static_cast<int>(rgba[0]) - baseR) > 10 ||
                    std::abs(static_cast<int>(rgba[1]) - baseG) > 10 ||
                    std::abs(static_cast<int>(rgba[2]) - baseB) > 20) {
                    ++displaced;
                }
            }
        }
        CHECK(displaced >= 10);
        requireNoValidationIssues(baseline);
    }

    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        addBackdropMeshCells(fixture);
        auto backdrop = std::make_shared<BackdropLayer>();
        backdrop->setFrame(Rect(14, 10, 40, 40));
        backdrop->setGroupName(std::string("Mesh"));
        backdrop->setFilters({swapRedAndBlue()});
        backdrop->setMeshTransform(backdropWarpMesh(0));
        backdrop->setTransform(Transform3D::rotation(0.3, 0, 0, 1));
        fixture.root->addSublayer(backdrop);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 4, 4, {40, 40, 0, 255}, 1));
        CHECK(nearRGBA(contents, 60, 4, {215, 40, 255, 255}, 1));
        CHECK(nearRGBA(contents, 4, 60, {40, 215, 255, 255}, 1));
        CHECK(nearRGBA(contents, 60, 60, {215, 215, 0, 255}, 1));
        int swappedInterior = 0;
        for (uint32_t y = 18; y <= 42; y += 4) {
            for (uint32_t x = 22; x <= 46; x += 4) {
                const auto rgba = contents.rgba(x, y);
                CHECK_EQUAL(rgba[3], 255u);
                if ((rgba[0] < 15 || rgba[0] > 240) && rgba[2] >= 35 && rgba[2] <= 220) {
                    ++swappedInterior;
                }
            }
        }
        CHECK(swappedInterior >= 16);
        requireNoValidationIssues(baseline);
    }

    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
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
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 4, 4, {40, 40, 0, 255}, 1));
        CHECK(nearRGBA(contents, 60, 60, {215, 215, 0, 255}, 1));
        CHECK(nearRGBA(contents, 21, 13, {51, 153, 230, 255}, 2));
        CHECK(nearRGBA(contents, 33, 33, {230, 153, 51, 255}, 2));
        requireNoValidationIssues(baseline);
    }
}

std::array<int, 4> colorMapReadRGBA(const rendering::GradientColorMap &map, double x) {
    const double position = x * rendering::kGradientColorMapWidth - 0.5;
    const double lower = std::floor(position);
    const double fraction = position - lower;
    const auto texel = [&](double index) {
        return static_cast<size_t>(std::clamp(index, 0.0, rendering::kGradientColorMapWidth - 1.0));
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
    return {level(rgba[0]), level(rgba[1]), level(rgba[2]), level(rgba[3])};
}

std::shared_ptr<GradientLayer> makeGradientLayer(GradientType type, Point start, Point end, std::vector<Color> colors) {
    auto layer = std::make_shared<GradientLayer>();
    layer->setFrame(Rect(0, 0, 64, 64));
    layer->setType(type);
    layer->setStartPoint(start);
    layer->setEndPoint(end);
    layer->setColors(std::move(colors));
    return layer;
}

void checkGradient(const std::shared_ptr<GradientLayer> &layer, const std::function<double(double, double)> &coordinate) {
    const auto map = rendering::createGradientColorMap(*layer);
    CHECK(map != nullptr);
    int undithered = 0;
    for (const bool dithered : {false, true}) {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        layer->setNoiseScale(dithered ? 1.0f : 0.0f);
        layer->removeFromSuperlayer();
        fixture.root->addSublayer(layer);
        const ReadbackContents contents = fixture.render();
        int moved = 0;
        for (uint32_t y = 0; y < 64; y += 3) {
            for (uint32_t x = 0; x < 64; x += 3) {
                const auto expected = colorMapReadRGBA(*map, coordinate((x + 0.5) / 64, (y + 0.5) / 64));
                CHECK(nearRGBA(contents, x, y, expected, 1));
                const auto actual = contents.rgba(x, y);
                for (size_t channel = 0; channel < 4; ++channel) {
                    moved += static_cast<int>(actual[channel]) != expected[channel];
                }
            }
        }
        if (dithered) {
            CHECK(moved > undithered + 100);
        } else {
            undithered = moved;
        }
        requireNoValidationIssues(baseline);
    }
}

void testGradientLayerAxialRadialAndConic() {
    {
        const auto layer = makeGradientLayer(
            GradientType::Axial,
            {0.1, 0.2},
            {0.9, 0.7},
            {{1, 0, 0, 1}, {0, 1, 0, 0.5f}, {0, 0, 1, 1}}
        );
        checkGradient(layer, [](double u, double v) {
            const double dx = 0.8;
            const double dy = 0.5;
            return ((u - 0.1) * dx + (v - 0.2) * dy) / (dx * dx + dy * dy);
        });
    }
    {
        std::vector<Color> colors;
        for (int index = 0; index < 30; ++index) {
            colors.push_back({1, 1, 1, index % 7 == 3 ? 0.0f : static_cast<float>((index * 37) % 29) / 28.0f});
        }
        auto layer = makeGradientLayer(GradientType::Radial, {0.5, 0.5}, {1, 1}, colors);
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
    {
        Fixture fixture;
        const uint64_t baseline = fixture.device->validationIssueCount();
        auto layer = makeGradientLayer(
            GradientType::Conic,
            {0.5, 0.5},
            {1.0, 0.5},
            {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 0, 0, 1}}
        );
        fixture.root->addSublayer(layer);
        const ReadbackContents contents = fixture.render();
        CHECK(nearRGBA(contents, 56, 32, {255, 0, 0, 255}, 12));
        CHECK_EQUAL(contents.rgba(32, 8)[3], 255u);
        CHECK_EQUAL(contents.rgba(32, 56)[3], 255u);
        requireNoValidationIssues(baseline);
    }
}

void testBackdropTracksLuma() {
    Fixture fixture;
    const uint64_t baseline = fixture.device->validationIssueCount();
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
    const ReadbackContents pixels = fixture.render();
    CHECK_EQUAL(callbackCount, 4);
    CHECK(std::abs(measuredLuma - 1.0) <= 0.02);
    CHECK_EQUAL(pixels.rgba(31, 32)[0], uint8_t(0));
    CHECK_EQUAL(pixels.rgba(32, 32)[0], uint8_t(255));
    requireNoValidationIssues(baseline);
}

void testGlassMarginsStayCleanAcrossScroll() {
    {
        Fixture fixture(128, 128);
        const uint64_t baseline = fixture.device->validationIssueCount();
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

        const ReadbackContents returned = fixture.render();
        CHECK(nearRGBA(returned, 24, 30, {220, 40, 60, 255}));
        CHECK(nearRGBA(returned, 64, 30, {220, 40, 60, 255}));
        CHECK(nearRGBA(returned, 24, 64, {242, 245, 250, 255}));
        CHECK(nearRGBA(returned, 42, 64, {242, 245, 250, 255}));
        CHECK(nearRGBA(returned, 86, 64, {242, 245, 250, 255}));
        CHECK(nearRGBA(returned, 64, 92, {242, 245, 250, 255}));
        CHECK_EQUAL(returned.rgba(64, 64)[3], uint8_t(255));
        requireNoValidationIssues(baseline);
    }

    {
        Fixture fixture(512, 512);
        fixture.renderer.setRenderScale(2.0);
        fixture.root->setFrame(Rect(0, 0, 256, 256));
        const uint64_t baseline = fixture.device->validationIssueCount();
        fixture.root->setBackgroundColor({210.0f / 255.0f, 230.0f / 255.0f, 250.0f / 255.0f, 1.0f});

        auto scrollClip = Fixture::layer(Rect(0, 0, 256, 256));
        scrollClip->setClipToBounds(true);
        auto scrollContent = Fixture::layer(Rect(0, 0, 256, 600));

        const Size poisonSizes[] = {{182, 150}, {216, 184}, {46, 38}};
        for (int index = 0; index < 3; ++index) {
            auto poison = Fixture::layer(
                Rect(8, 270 + index * 100, poisonSizes[index].width, poisonSizes[index].height),
                Color{1.0f, 0.0f, 0.8f, 1.0f}
            );
            poison->setOpacity(0.95);
            scrollContent->addSublayer(poison);
        }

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
        ReadbackContents returned = fixture.render();

        const double steps[] = {-20.0, -60.0, -120.0, -240.0, -320.0, -240.0, -110.0, -75.0, -40.0, -10.0, 0.0};
        for (const double scrollY : steps) {
            time += 0.5;
            scrollContent->setFrame(Rect(0, scrollY, 256, 600));
            fixture.renderer.setUpdateTime(time);
            returned = fixture.render();
        }

        for (uint32_t px = 80; px <= 400; px += 16) {
            CHECK(nearRGBA(returned, px, 64, {210, 230, 250, 255}, 3));
        }
        for (uint32_t py = 64; py <= 320; py += 16) {
            CHECK(nearRGBA(returned, 90, py, {210, 230, 250, 255}, 3));
        }
        requireNoValidationIssues(baseline);
    }
}

} // namespace

int main() {
    return iprtest::runTests({
        {"EmptyRootClearsTheOutput", testEmptyRootClearsTheOutput},
        {"SolidLayersCompositeInOrder", testSolidLayersCompositeInOrder},
        {"RoundedBackgroundIsClipped", testRoundedBackgroundIsClipped},
        {"GroupOpacityDrawsOffscreen", testGroupOpacityDrawsOffscreen},
        {"UnregisteredExternalFilterReportsDiagnostic", testUnregisteredExternalFilterReportsDiagnostic},
        {"ExternalFactoriesExecuteCustomPassAndContent", testExternalFactoriesExecuteCustomPassAndContent},
        {"PathShadowSamplesCoreMask", testPathShadowSamplesCoreMask},
        {"RectangleShadowIsDrawn", testRectangleShadowIsDrawn},
        {"RoundedShadowFollowsCorners", testRoundedShadowFollowsCorners},
        {"PunchoutShadowLeavesTheLayerArea", testPunchoutShadowLeavesTheLayerArea},
        {"RotatedLayerIsProjected", testRotatedLayerIsProjected},
        {"ImageContentDrawsFromAtlasAndStandaloneMipmaps", testImageContentDrawsFromAtlasAndStandaloneMipmaps},
        {"FilledPathStrokeAndTranslucentAtlas", testFilledPathStrokeAndTranslucentAtlas},
        {"CornerMaskClipsSublayers", testCornerMaskClipsSublayers},
        {"BackdropInAMaskedCornerUnderProjection", testBackdropInAMaskedCornerUnderProjection},
        {"PointwiseFiltersAndColorMatrices", testPointwiseFiltersAndColorMatrices},
        {"LuminanceCurveMapAndColorMapFilters", testLuminanceCurveMapAndColorMapFilters},
        {"ChromaticAberrationMovesChannelsAndExtendsEdges", testChromaticAberrationMovesChannelsAndExtendsEdges},
        {"DestinationInAndMultiplyCompositing", testDestinationInAndMultiplyCompositing},
        {"MaskMultipliesByItsAlphaAndMaskedBackdrop", testMaskMultipliesByItsAlphaAndMaskedBackdrop},
        {"GaussianBlurNarrowDownsampledAndNormalized", testGaussianBlurNarrowDownsampledAndNormalized},
        {"BackdropCapturesAndVibrancy", testBackdropCapturesAndVibrancy},
        {"BoundedBackdropAccumulatorsDrawInBounds", testBoundedBackdropAccumulatorsDrawInBounds},
        {"VariableBlurAndImageShadow", testVariableBlurAndImageShadow},
        {"GlassBackgroundAndForeground", testGlassBackgroundAndForeground},
        {"AllSDFFieldVariants", testAllSDFFieldVariants},
        {"PortalLayerOutputAndRasterCache", testPortalLayerOutputAndRasterCache},
        {"MeshTransformAndBackdropMeshReferences", testMeshTransformAndBackdropMeshReferences},
        {"GradientLayerAxialRadialAndConic", testGradientLayerAxialRadialAndConic},
        {"BackdropTracksLuma", testBackdropTracksLuma},
        {"GlassMarginsStayCleanAcrossScroll", testGlassMarginsStayCleanAcrossScroll},
    });
}
