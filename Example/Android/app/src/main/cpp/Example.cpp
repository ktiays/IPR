//
//  Created by ktiays on 2026/10/3.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "ExternalImageContent.h"
#include "Android/BitmapImageSource.h"
#include "Android/Diagnostics.h"
#include "Diagnostics/Diagnostics.h"
#include "Path/Path.h"
#include "Scene/AlphaSmoothThresholdFilter.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/BackdropLayer.h"
#include "Scene/BlurFilter.h"
#include "Scene/ColorAddFilter.h"
#include "Scene/ColorBrightnessFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/ImageContent.h"
#include "Scene/LayerOutput.h"
#include "Scene/MultiplyColorFilter.h"
#include "Scene/OpacityPairFilter.h"
#include "Scene/PortalLayer.h"
#include "Scene/SDFEffect.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include "Scene/ShapeLayer.h"
#include "Scene/VariableBlurFilter.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include "Vulkan/Contents/ContentRegistry.h"
#include "Vulkan/Filters/FilterPass.h"
#include "Vulkan/Filters/FilterRegistry.h"
#include "Vulkan/LayerRenderer.h"
#include "Vulkan/RenderOutput.h"
#include <algorithm>
#include <android/native_window_jni.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <future>
#include <jni.h>
#include <limits>
#include <memory>
#include <mutex>
#include <typeinfo>
#include <vector>

namespace {

constexpr const char *kLogCategory = "AndroidExample";

class UnregisteredExampleFilter final : public ipr::Filter {
public:
    std::shared_ptr<ipr::Filter> makeCopy() const override {
        return std::make_shared<UnregisteredExampleFilter>(*this);
    }
};

/// External `ipr::Filter` model paired with a registered `ipr::vulkan::FilterPass` factory.
class ExampleBrightnessFilter final : public ipr::Filter {
public:
    std::shared_ptr<ipr::Filter> makeCopy() const override {
        return std::make_shared<ExampleBrightnessFilter>(*this);
    }

    void copyParameters(const ipr::Filter &source) override {
        *this = static_cast<const ExampleBrightnessFilter &>(source);
    }

    bool allowsRasterCaching() const override {
        return true;
    }

    bool isIdentity() const override {
        return amount_ == 0.0;
    }

    double amount() const {
        return amount_;
    }

    bool setAmount(double value) {
        if (!std::isfinite(value)) {
            return false;
        }
        return assign(amount_, value);
    }

private:
    double amount_ = 0.0;
};

class ExampleBrightnessPass final : public ipr::vulkan::FilterPass {
public:
    explicit ExampleBrightnessPass(const ExampleBrightnessFilter &model)
        : model_(model) {
        ++living_;
    }

    ~ExampleBrightnessPass() override {
        --living_;
    }

    std::optional<ipr::rendering::FilterOutput> apply(
        const ipr::rendering::FilterInputs &inputs,
        ipr::vulkan::FilterContext &context
    ) override {
        if (!inputs.result || !inputs.result->surface) {
            return std::nullopt;
        }
        ipr::ColorMatrix matrix;
        const float bias = static_cast<float>(model_.amount());
        matrix.m15 = bias;
        matrix.m25 = bias;
        matrix.m35 = bias;
        if (!matrix.isFinite()) {
            return std::nullopt;
        }
        ipr::rendering::FilterChainNode node;
        node.colorMatrix = matrix;
        return ipr::vulkan::drawColorMatrixNode(node, *inputs.result, context);
    }

    static size_t livingCount() {
        return living_.load();
    }

private:
    const ExampleBrightnessFilter &model_;
    inline static std::atomic<size_t> living_{0};
};

std::unique_ptr<ipr::vulkan::FilterPass> createExampleBrightnessPass(const ipr::Filter &filter) {
    return std::make_unique<ExampleBrightnessPass>(
        static_cast<const ExampleBrightnessFilter &>(filter)
    );
}

void registerExampleFilter() {
    static std::once_flag registration;
    std::call_once(registration, [] {
        ipr::vulkan::registerFilterPassFactory({
            ipr::vulkan::matchesFilter<ExampleBrightnessFilter>,
            createExampleBrightnessPass,
            true,
        });
    });
}

class GradientImageSource final : public ipr::ImageSource {
public:
    ipr::Size pixelSize() const override {
        return {64, 64};
    }

    bool isOpaque() const override {
        return true;
    }

    bool rasterize(
        size_t width,
        size_t height,
        ipr::Size,
        std::vector<uint8_t> &pixels
    ) const override {
        if (width != 64 || height != 64) {
            return false;
        }
        pixels.resize(width * height * 4);
        for (size_t y = 0; y < height; ++y) {
            for (size_t x = 0; x < width; ++x) {
                const size_t offset = (y * width + x) * 4;
                pixels[offset] = 128;
                pixels[offset + 1] = static_cast<uint8_t>(y * 4);
                pixels[offset + 2] = static_cast<uint8_t>(x * 4);
                pixels[offset + 3] = 255;
            }
        }
        return true;
    }
};

class TestImageSource final : public ipr::ImageSource {
public:
    explicit TestImageSource(int variant, bool fails = false)
        : variant_(variant),
          fails_(fails) {}

    ipr::Size pixelSize() const override {
        return {8, 4};
    }

    bool rasterize(
        size_t width,
        size_t height,
        ipr::Size,
        std::vector<uint8_t> &pixels
    ) const override {
        ++rasterizations_;
        if (fails_ || width != 8 || height != 4) {
            return false;
        }
        const std::array<std::array<uint8_t, 4>, 4> colors{{
            {16, static_cast<uint8_t>(variant_ == 0 ? 32 : 192), 240, 255},
            {48, 224, 24, 255},
            {112, 32, 16, 128},
            {0, 0, 0, 0},
        }};
        pixels.resize(width * height * 4);
        for (size_t y = 0; y < height; ++y) {
            for (size_t x = 0; x < width; ++x) {
                const auto &color = colors[(y >= 2 ? 2 : 0) + (x >= 4 ? 1 : 0)];
                std::copy(
                    color.begin(),
                    color.end(),
                    pixels.begin() + static_cast<std::ptrdiff_t>((y * width + x) * 4)
                );
            }
        }
        return true;
    }

    size_t rasterizations() const {
        return rasterizations_.load();
    }

private:
    int variant_ = 0;
    bool fails_ = false;
    mutable std::atomic<size_t> rasterizations_{0};
};

class BatchImageSource final : public ipr::ImageSource {
public:
    BatchImageSource(size_t index, int variant)
        : index_(index),
          variant_(variant) {}

    ipr::Size pixelSize() const override {
        return {4, 4};
    }

    bool isOpaque() const override {
        return true;
    }

    bool rasterize(
        size_t width,
        size_t height,
        ipr::Size,
        std::vector<uint8_t> &pixels
    ) const override {
        if (width != 4 || height != 4) {
            return false;
        }
        pixels.resize(64);
        for (size_t y = 0; y < height; ++y) {
            for (size_t x = 0; x < width; ++x) {
                const size_t offset = (y * width + x) * 4;
                pixels[offset] = index_ ? 255 : 0;
                pixels[offset + 1] = y % 2 ? 255 : 0;
                pixels[offset + 2] = (x + static_cast<size_t>(variant_)) % 2 ? 255 : 0;
                pixels[offset + 3] = 255;
            }
        }
        return true;
    }

private:
    size_t index_ = 0;
    int variant_ = 0;
};

class ExternalImageSource final : public ipr::ImageSource {
public:
    explicit ExternalImageSource(int variant)
        : variant_(variant) {}

    ipr::Size pixelSize() const override {
        return {16, 16};
    }

    bool isOpaque() const override {
        return true;
    }

    bool rasterize(
        size_t width,
        size_t height,
        ipr::Size contentSize,
        std::vector<uint8_t> &pixels
    ) const override {
        if (width != 16 || height != 16 || contentSize != pixelSize()) {
            return false;
        }
        pixels.resize(width * height * 4);
        for (size_t y = 0; y < height; ++y) {
            for (size_t x = 0; x < width; ++x) {
                const size_t offset = (y * width + x) * 4;
                pixels[offset] = variant_ ? 192 : 64;
                pixels[offset + 1] = static_cast<uint8_t>(32 + 12 * y);
                pixels[offset + 2] = static_cast<uint8_t>(16 + 14 * x);
                pixels[offset + 3] = 255;
            }
        }
        return true;
    }

private:
    int variant_ = 0;
};

std::shared_ptr<ipr::Layer> rectangle(ipr::Rect frame, ipr::Color color) {
    auto layer = std::make_shared<ipr::Layer>();
    layer->setFrame(frame);
    layer->setBackgroundColor(color);
    return layer;
}

std::shared_ptr<ipr::SDFElementLayer> sdfRoundedRect(
    ipr::Rect frame,
    double radius,
    ipr::CornerCurve curve = ipr::CornerCurve::Continuous,
    ipr::SDFElementOperation operation = ipr::SDFElementOperation::Union
) {
    auto element = std::make_shared<ipr::SDFElementLayer>();
    element->setFrame(frame);
    element->setCornerRadius(radius);
    element->setCornerCurve(curve);
    element->setOperation(operation);
    return element;
}

struct Example {
    Example(std::shared_ptr<ipr::vulkan::Device> device, int scenario)
        : device_(std::move(device)),
          windowOutput_(std::make_shared<ipr::vulkan::WindowOutput>(*device_)),
          renderer_(device_),
          scenario_(scenario) {}

    std::shared_ptr<ipr::vulkan::Device> device_;
    std::shared_ptr<ipr::vulkan::WindowOutput> windowOutput_;
    ipr::vulkan::LayerRenderer renderer_;
    int scenario_ = 0;
    int variant_ = -1;
    bool verifiedExternalImage_ = false;

    std::shared_ptr<ipr::Layer> root_;
    std::shared_ptr<ipr::Layer> moving_;
    std::shared_ptr<ipr::Layer> marker_;
    std::shared_ptr<ipr::Layer> cornerMaskContainer_;
    std::shared_ptr<ipr::BackdropLayer> backdrop_;
    std::shared_ptr<ipr::BlurFilter> backdropBlur_;
    std::shared_ptr<ipr::Layer> shadowLayer_;
    std::shared_ptr<ipr::SDFLayer> unionField_;
    std::shared_ptr<ipr::SDFElementLayer> unionLobe_;
    std::shared_ptr<ipr::SDFLayer> glassShape_;
    std::shared_ptr<ipr::GlassBackgroundFilter> glassBackground_;
    std::shared_ptr<ipr::GlassForegroundFilter> glassForeground_;
    std::shared_ptr<ipr::BlurFilter> blur_;
    std::shared_ptr<ipr::VariableBlurFilter> variableBlur_;
    std::shared_ptr<ipr::Layer> fillMask_;
    std::shared_ptr<ipr::DisplacementMapFilter> displacement_;
    std::shared_ptr<ipr::Layer> displacementMapLayer_;
    std::shared_ptr<ipr::ColorMatrixFilter> matrix_;
    std::shared_ptr<ipr::Layer> externalGroup_;
    std::shared_ptr<ExampleBrightnessFilter> externalBrightness_;
    std::shared_ptr<ipr::Layer> projectedCard_;
    std::shared_ptr<ipr::Layer> portalSource_;
    std::shared_ptr<ipr::PortalLayer> portal_;
    std::shared_ptr<ipr::LayerOutput> layerOutput_;
    std::shared_ptr<ipr::Layer> layerOutputConsumer_;
    std::array<std::shared_ptr<ipr::ShapeLayer>, 6> shapes_;
    std::array<std::shared_ptr<ipr::Layer>, 8> images_;
    std::shared_ptr<ipr::ImageContent> imageContent_;
    std::array<std::shared_ptr<ipr::Layer>, 4> bitmaps_;
    std::shared_ptr<ipr::Layer> filteredImage_;
    std::shared_ptr<ipr::Layer> roundedImage_;
    std::shared_ptr<ipr::Layer> galleryExternalImageLayer_;

    std::array<std::shared_ptr<ipr::Layer>, 48> batchingLayers_;
    std::array<std::shared_ptr<ipr::Layer>, 5> orientationLayers_;
    std::shared_ptr<ipr::example::ExternalImageContent> externalImageContent_;
    std::array<std::shared_ptr<ipr::Layer>, 7> externalImageLayers_;
};

Example *exampleFromHandle(jlong handle) {
    return reinterpret_cast<Example *>(handle);
}

void updateSolidBatches(Example &example, int variant) {
    using namespace ipr;
    const std::array<double, 6> positions{20, 180, 35, 195, 70, variant ? 110.25 : 100.25};
    const std::array<double, 6> offsets{0, 0, 8, 8, 16, 24};
    const float alpha = 128.0f / 255.0f;
    const std::array<Color, 6> colors{
        Color{1, 0, 0, 1},
        Color{0, 1, 0, alpha},
        Color{0, 0, 1, 1},
        Color{1, 1, 0, alpha},
        Color{0, 1, 1, alpha},
        Color{1, 0, 1, variant ? alpha : 1.0f},
    };
    for (size_t index = 0; index < example.batchingLayers_.size(); ++index) {
        const size_t item = index % 6;
        const auto &layer = example.batchingLayers_[index];
        layer->setFrame({
            positions[item],
            60.25 + 80.0 * static_cast<double>(index / 6) + offsets[item],
            item == 4 ? 170.0 : 100.0,
            40.0,
        });
        layer->setBackgroundColor(colors[item]);
    }
}

void configureSolidBatches(Example &example) {
    example.root_ = rectangle({0, 0, 360, 900}, {16.0f / 255.0f, 24.0f / 255.0f, 40.0f / 255.0f, 1});
    for (auto &layer : example.batchingLayers_) {
        layer = std::make_shared<ipr::Layer>();
        example.root_->addSublayer(layer);
    }
    updateSolidBatches(example, 0);
    example.variant_ = 0;
    example.renderer_.setLayer(example.root_);
}

void updateTextureBatches(Example &example, int variant) {
    using namespace ipr;
    const std::array<std::shared_ptr<ImageContent>, 2> images{
        std::make_shared<ImageContent>(std::make_shared<BatchImageSource>(0, variant)),
        std::make_shared<ImageContent>(std::make_shared<BatchImageSource>(1, variant)),
    };
    const std::array<double, 6> positions{20, 180, 35, 195, 70, variant ? 110.25 : 100.25};
    const std::array<double, 6> offsets{0, 0, 8, 8, 16, 24};
    for (size_t index = 0; index < example.batchingLayers_.size(); ++index) {
        const size_t item = index % 6;
        const double width = item == 4 ? 170.0 : 100.0;
        const auto &layer = example.batchingLayers_[index];
        layer->setFrame({
            positions[item],
            60.25 + 80.0 * static_cast<double>(index / 6) + offsets[item],
            width,
            40.0,
        });
        layer->setContent(images[item % 2]);
        layer->setOpacity(item == 0 || item == 2 || (item == 5 && !variant) ? 1.0 : 128.0 / 255.0);
        layer->setContentTransform({2, 0, 0, 1, -width * (static_cast<double>(item % 3) * 0.25), 0});
        layer->setMinificationFilter((index / 6) % 2 ? ContentFilter::Trilinear : ContentFilter::Linear);
        layer->setMagnificationFilter(item == 4 ? ContentFilter::Linear : ContentFilter::Nearest);
    }
}

void configureTextureBatches(Example &example) {
    example.root_ = rectangle({0, 0, 360, 900}, {16.0f / 255.0f, 24.0f / 255.0f, 40.0f / 255.0f, 1});
    for (auto &layer : example.batchingLayers_) {
        layer = std::make_shared<ipr::Layer>();
        layer->setClipToBounds(true);
        example.root_->addSublayer(layer);
    }
    updateTextureBatches(example, 0);
    example.variant_ = 0;
    example.renderer_.setLayer(example.root_);
}

void configureOrientation(Example &example) {
    example.root_ = rectangle({0, 0, 360, 800}, {16.0f / 255.0f, 24.0f / 255.0f, 40.0f / 255.0f, 1});
    const std::array<ipr::Color, 5> colors{{
        {1, 0, 0, 1},
        {0, 1, 0, 1},
        {0, 0, 1, 1},
        {1, 1, 0, 1},
        {1, 0, 1, 1},
    }};
    for (size_t index = 0; index < colors.size(); ++index) {
        example.orientationLayers_[index] = rectangle({0, 0, 1, 1}, colors[index]);
        example.root_->addSublayer(example.orientationLayers_[index]);
    }
    example.orientationLayers_[0]->setCornerRadius(12);
    example.orientationLayers_[0]->setCornerCurve(ipr::CornerCurve::Circular);
    example.orientationLayers_[0]->setClipToBounds(true);
    example.orientationLayers_[1]->setContent(
        std::make_shared<ipr::ImageContent>(std::make_shared<BatchImageSource>(1, 0))
    );
    example.orientationLayers_[1]->setMinificationFilter(ipr::ContentFilter::Nearest);
    example.orientationLayers_[1]->setMagnificationFilter(ipr::ContentFilter::Nearest);
    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(2);
    example.orientationLayers_[2]->setFilters({blur});
    example.orientationLayers_.back()->setCornerRadius(8);
    example.orientationLayers_.back()->setCornerCurve(ipr::CornerCurve::Circular);
    example.orientationLayers_.back()->setClipToBounds(true);
    example.renderer_.setLayer(example.root_);
}

void applyExternalImageContent(Example &example, int variant) {
    example.externalImageContent_ = std::make_shared<ipr::example::ExternalImageContent>(
        std::make_shared<ExternalImageSource>(variant)
    );
    for (const auto &layer : example.externalImageLayers_) {
        layer->setContent(example.externalImageContent_);
    }
}

void configureExternalImageContent(Example &example) {
    ipr::example::registerExternalImageContentFactory();
    example.root_ = rectangle({0, 0, 360, 800}, {16.0f / 255.0f, 24.0f / 255.0f, 40.0f / 255.0f, 1});
    const std::array<ipr::Rect, 7> frames{{
        {24, 40, 64, 64},
        {112, 40, 64, 64},
        {200, 40, 4, 4},
        {200, 80, 1, 1},
        {24, 160, 64, 64},
        {112, 160, 64, 64},
        {240, 160, 4, 4},
    }};
    for (size_t index = 0; index < frames.size(); ++index) {
        auto layer = rectangle(frames[index], {0, 0, 0, 0});
        const bool nearest = index < 2 || index == 4 || index == 5;
        layer->setMagnificationFilter(nearest ? ipr::ContentFilter::Nearest : ipr::ContentFilter::Linear);
        layer->setMinificationFilter(nearest ? ipr::ContentFilter::Nearest : ipr::ContentFilter::Trilinear);
        if (index >= 5) {
            layer->setTransform(ipr::Transform3D::rotation(0.35, 0, 0, 1));
        }
        example.externalImageLayers_[index] = layer;
        example.root_->addSublayer(layer);
    }
    example.externalImageLayers_[1]->setOpacity(0.5);
    example.externalImageLayers_[4]->setOpacity(0.75);
    example.externalImageLayers_[4]->setCornerRadius(12);
    example.externalImageLayers_[4]->setCornerCurve(ipr::CornerCurve::Circular);
    example.externalImageLayers_[4]->setClipToBounds(true);
    applyExternalImageContent(example, 0);
    example.variant_ = 0;
    example.renderer_.setLayer(example.root_);
}

bool verifyExternalImageOwnership(Example &example) {
    auto &renderer = example.renderer_;
    const uint64_t validation = renderer.validationIssueCount();
    {
        const auto copy = example.externalImageContent_->makeCopy();
        if (!copy) {
            return false;
        }
        const ipr::LayerContent &copyRef = *copy;
        if (typeid(copyRef) != typeid(ipr::example::ExternalImageContent) ||
            copy->renderID() != example.externalImageContent_->renderID()) {
            return false;
        }
    }
    example.externalImageContent_->didChange();
    if (!renderer.renderIfNeeded() || ipr::example::externalImageRasterizerCount() != 1) {
        return false;
    }
    const std::weak_ptr<ipr::LayerContent> previous = example.externalImageContent_;
    applyExternalImageContent(example, example.variant_);
    if (!renderer.renderIfNeeded() ||
        !previous.expired() ||
        ipr::example::externalImageRasterizerCount() != 1) {
        return false;
    }
    for (const auto &layer : example.externalImageLayers_) {
        layer->setContent(nullptr);
    }
    example.externalImageContent_.reset();
    if (!renderer.renderIfNeeded() || ipr::example::externalImageRasterizerCount() != 0) {
        return false;
    }
    applyExternalImageContent(example, example.variant_);
    if (!renderer.renderIfNeeded() ||
        ipr::example::externalImageRasterizerCount() != 1 ||
        renderer.validationIssueCount() != validation) {
        return false;
    }
    IPR_TRACE(
        kLogCategory,
        "External image registry contracts passed: subtype, revision, shared execution, weak ownership, removal and restoration"
    );
    return true;
}

void updateGalleryVariant(Example &example, int variant) {
    using namespace ipr;
    example.moving_->setPosition(variant == 0 ? Point{104, 104} : Point{124, 104});
    example.moving_->setBackgroundColor(
        variant == 0
            ? Color{224.0f / 255.0f, 48.0f / 255.0f, 64.0f / 255.0f, 1}
            : Color{48.0f / 255.0f, 208.0f / 255.0f, 112.0f / 255.0f, 1}
    );
    example.backdropBlur_->setRadius(variant == 0 ? 3.0 : 6.0);
    example.unionLobe_->setFrame(variant == 0 ? Rect{26, 12, 34, 34} : Rect{32, 8, 34, 34});
    example.glassForeground_->setRefractionAmount(variant == 0 ? 6.0 : 10.0);
    example.externalBrightness_->setAmount(variant == 0 ? 0.2 : -0.15);

    Transform3D perspective;
    const double angle = variant == 0 ? 0.42 : -0.42;
    perspective.m11 = std::cos(angle);
    perspective.m13 = -std::sin(angle);
    perspective.m31 = std::sin(angle);
    perspective.m33 = std::cos(angle);
    perspective.m34 = -1.0 / 220.0;
    example.projectedCard_->setTransform(perspective);

    example.imageContent_ = std::make_shared<ImageContent>(std::make_shared<TestImageSource>(variant));
    example.imageContent_->setScale(variant == 0 ? 0.125 : 0.25);
    for (const auto &image : example.images_) {
        image->setContent(example.imageContent_);
    }
    example.galleryExternalImageLayer_->setContent(
        std::make_shared<example::ExternalImageContent>(std::make_shared<ExternalImageSource>(variant))
    );
    if (example.layerOutput_) {
        example.layerOutput_->requestUpdate();
    }
}

void configureGallery(Example &example) {
    using namespace ipr;
    registerExampleFilter();
    example::registerExternalImageContentFactory();

    example.root_ = rectangle({0, 0, 360, 800}, {16.0f / 255.0f, 24.0f / 255.0f, 40.0f / 255.0f, 1});

    // Band 1 (y = 8..40): ShapeLayer fills, even-odd ring, strokes, curves, concave path.
    for (size_t index = 0; index < example.shapes_.size(); ++index) {
        auto shape = std::make_shared<ShapeLayer>();
        shape->setFrame({24.0 + 54.0 * static_cast<double>(index), 8, 32, 32});
        example.root_->addSublayer(shape);
        example.shapes_[index] = std::move(shape);
    }
    example.shapes_[0]->setPath(Path::ellipse({0, 0, 32, 32}).data());
    example.shapes_[0]->setFillColor({1, 1, 1, 1});

    example.shapes_[1]->setBounds({10, 20, 32, 32});
    Path ring = Path::rectangle({10, 20, 32, 32});
    ring.appendPath(Path::rectangle({18, 28, 16, 16}));
    example.shapes_[1]->setPath(ring.data());
    example.shapes_[1]->setFillRule(path::FillRule::EvenOdd);
    example.shapes_[1]->setFillColor({1, 0.85f, 0.2f, 1});

    Path triangle;
    triangle.moveToPoint({0, 32});
    triangle.addLineToPoint({16, 0});
    triangle.addLineToPoint({32, 32});
    triangle.closeSubpath();
    example.shapes_[2]->setPath(triangle.data());
    example.shapes_[2]->setFillColor({0, 0.9f, 0.9f, 0.65f});
    path::StrokeStyle triangleStroke;
    triangleStroke.width = 3;
    example.shapes_[2]->setStroke(triangleStroke);
    example.shapes_[2]->setStrokeColor({1, 0.3f, 0.2f, 0.9f});

    Path line;
    line.moveToPoint({4, 16});
    line.addLineToPoint({28, 16});
    example.shapes_[3]->setPath(line.data());
    example.shapes_[3]->setFills(false);
    path::StrokeStyle roundStroke;
    roundStroke.width = 6;
    roundStroke.cap = path::LineCap::Round;
    example.shapes_[3]->setStroke(roundStroke);
    example.shapes_[3]->setStrokeColor({1, 0.25f, 0.35f, 1});

    Path curve;
    curve.moveToPoint({2, 28});
    curve.addQuadCurveToPoint({30, 28}, {16, -18});
    curve.closeSubpath();
    example.shapes_[4]->setPath(curve.data());
    example.shapes_[4]->setFillColor({0.25f, 0.9f, 0.45f, 1});

    Path concave;
    concave.moveToPoint({0, 0});
    concave.addLineToPoint({32, 0});
    concave.addLineToPoint({32, 8});
    concave.addLineToPoint({8, 8});
    concave.addLineToPoint({8, 32});
    concave.addLineToPoint({0, 32});
    concave.closeSubpath();
    example.shapes_[5]->setPath(concave.data());
    example.shapes_[5]->setFillColor({0.9f, 0.3f, 0.95f, 1});

    // Band 2 (y = 52..164): compositing, corner-masked backdrop container, group opacity, DestinationOut.
    example.moving_ = rectangle({32, 56, 144, 96}, {224.0f / 255.0f, 48.0f / 255.0f, 64.0f / 255.0f, 1});
    example.moving_->setCornerRadius(14);
    example.moving_->setCornerCurve(CornerCurve::Continuous);
    example.root_->addSublayer(example.moving_);

    auto translucentBlue = rectangle({104, 76, 140, 84}, {32.0f / 255.0f, 128.0f / 255.0f, 240.0f / 255.0f, 1});
    translucentBlue->setOpacity(0.6);
    translucentBlue->setCornerRadii({18, 6, 18, 6});
    translucentBlue->setCornerCurve(CornerCurve::Circular);
    example.root_->addSublayer(translucentBlue);

    example.cornerMaskContainer_ = std::make_shared<Layer>();
    example.cornerMaskContainer_->setFrame({120, 64, 116, 84});
    example.cornerMaskContainer_->setClipToBounds(true);
    example.cornerMaskContainer_->setCornerRadius(20);
    example.cornerMaskContainer_->setCornerCurve(CornerCurve::Continuous);
    example.backdrop_ = std::make_shared<BackdropLayer>();
    example.backdrop_->setFrame({0, 0, 116, 84});
    example.backdropBlur_ = std::make_shared<BlurFilter>();
    example.backdropBlur_->setRadius(3);
    example.backdrop_->setFilters({example.backdropBlur_});
    example.cornerMaskContainer_->addSublayer(example.backdrop_);
    example.cornerMaskContainer_->addSublayer(rectangle({8, 8, 28, 20}, {1, 0.9f, 0.2f, 0.85f}));
    example.root_->addSublayer(example.cornerMaskContainer_);

    auto groupOpacity = std::make_shared<Layer>();
    groupOpacity->setFrame({256, 56, 80, 48});
    groupOpacity->setOpacity(0.5);
    groupOpacity->setClipToBounds(true);
    groupOpacity->setCornerRadius(10);
    groupOpacity->addSublayer(rectangle({0, 0, 52, 32}, {1, 0.2f, 0.2f, 1}));
    groupOpacity->addSublayer(rectangle({28, 16, 52, 32}, {0.2f, 0.5f, 1, 1}));
    example.root_->addSublayer(groupOpacity);

    auto destinationOutGroup = rectangle({256, 112, 80, 48}, {0.95f, 0.95f, 0.98f, 1});
    destinationOutGroup->setIsolatesCompositing(true);
    destinationOutGroup->setClipToBounds(true);
    destinationOutGroup->setCornerRadii({10, 6, 12, 4});
    destinationOutGroup->setCornerCurve(CornerCurve::Continuous);
    auto cutout = rectangle({18, 10, 44, 28}, {1, 1, 1, 0.75f});
    cutout->setCompositingMode(CompositingMode::DestinationOut);
    destinationOutGroup->addSublayer(cutout);
    example.root_->addSublayer(destinationOutGroup);

    // Band 3 (y = 180..252): Bounds shadow, explicit path punchout shadow, and alpha image shadow.
    example.shadowLayer_ = rectangle({28, 184, 84, 52}, {0.22f, 0.32f, 0.52f, 1});
    example.shadowLayer_->setCornerRadius(12);
    example.shadowLayer_->setCornerCurve(CornerCurve::Continuous);
    example.shadowLayer_->setShadowColor(Color{0, 0.95f, 0.65f, 0.85f});
    example.shadowLayer_->setShadowOpacity(0.75f);
    example.shadowLayer_->setShadowRadius(6);
    example.shadowLayer_->setShadowOffset({0, 5});
    example.shadowLayer_->setShadowPathIsBounds(true);
    example.root_->addSublayer(example.shadowLayer_);

    auto punchoutShadow = rectangle({138, 184, 84, 52}, {1, 1, 1, 0.2f});
    punchoutShadow->setCornerRadius(14);
    punchoutShadow->setShadowColor(Color{1, 0.55f, 0.15f, 0.9f});
    punchoutShadow->setShadowOpacity(0.8f);
    punchoutShadow->setShadowRadius(5);
    punchoutShadow->setShadowOffset({3, 4});
    punchoutShadow->setShadowPath(Path::roundedRectangle({0, 0, 84, 52}, 14).data());
    punchoutShadow->setPunchoutShadow(true);
    example.root_->addSublayer(punchoutShadow);

    auto imageShadowShape = std::make_shared<ShapeLayer>();
    imageShadowShape->setFrame({252, 184, 80, 52});
    imageShadowShape->setPath(Path::ellipse({12, 6, 56, 40}).data());
    imageShadowShape->setFillColor({0.95f, 0.35f, 0.65f, 1});
    imageShadowShape->setShadowColor(Color{0.1f, 0.85f, 1.0f, 1.0f});
    imageShadowShape->setShadowOpacity(0.85f);
    imageShadowShape->setShadowRadius(4);
    imageShadowShape->setShadowOffset({4, 4});
    example.root_->addSublayer(imageShadowShape);

    // Band 4 (y = 264..424): SDFLayer + SDFElementLayer effects + GlassBackgroundFilter + GlassForegroundFilter.
    example.unionField_ = std::make_shared<SDFLayer>();
    example.unionField_->setFrame({24, 268, 76, 60});
    example.unionField_->setClipToBounds(true);
    example.unionField_->setSmoothness(6);
    example.unionField_->setEffect(SDFVisualizationEffect{});
    example.unionField_->addSublayer(sdfRoundedRect({6, 12, 34, 34}, 17, CornerCurve::Circular));
    example.unionLobe_ = sdfRoundedRect({26, 12, 34, 34}, 10, CornerCurve::Continuous);
    example.unionField_->addSublayer(example.unionLobe_);
    example.unionField_->addSublayer(
        sdfRoundedRect({24, 22, 14, 14}, 7, CornerCurve::Circular, SDFElementOperation::Subtraction)
    );
    example.root_->addSublayer(example.unionField_);

    auto highlightField = std::make_shared<SDFLayer>();
    highlightField->setFrame({112, 268, 72, 60});
    highlightField->setGaussianRadius(1.0);
    SDFKeyFillHighlightEffect highlightEffect;
    highlightEffect.keyColor = {1, 0.55f, 0.2f, 0.9f};
    highlightEffect.fillColor = {0.2f, 0.65f, 1.0f, 0.8f};
    highlightEffect.keyAmount = 0.75;
    highlightEffect.fillAmount = 0.6;
    highlightEffect.keyHeight = 14;
    highlightEffect.fillHeight = 14;
    highlightField->setEffect(highlightEffect);
    highlightField->addSublayer(sdfRoundedRect({8, 8, 56, 44}, 16));
    example.root_->addSublayer(highlightField);

    auto displacementField = std::make_shared<SDFLayer>();
    displacementField->setFrame({196, 268, 68, 60});
    displacementField->setCompositesInParent(false);
    SDFGlassDisplacementEffect glassDisplacement;
    glassDisplacement.height = 18;
    glassDisplacement.curvature = 0.85;
    displacementField->setEffect(glassDisplacement);
    displacementField->addSublayer(sdfRoundedRect({8, 8, 52, 44}, 18, CornerCurve::Circular));
    example.root_->addSublayer(displacementField);
    example.displacementMapLayer_ = displacementField;

    auto displacedImage = std::make_shared<Layer>();
    displacedImage->setFrame({196, 268, 68, 60});
    displacedImage->setContent(std::make_shared<ImageContent>(std::make_shared<GradientImageSource>()));
    example.displacement_ = std::make_shared<DisplacementMapFilter>();
    example.displacement_->setMap(displacementField);
    example.displacement_->setAmount(8);
    displacedImage->setFilters({example.displacement_});
    example.root_->addSublayer(displacedImage);

    // Vivid stripes underneath the two Glass filters (y = 338..422).
    example.root_->addSublayer(rectangle({24, 340, 156, 76}, {0.88f, 0.22f, 0.24f, 1}));
    example.root_->addSublayer(rectangle({102, 340, 78, 76}, {0.16f, 0.58f, 0.92f, 1}));
    example.root_->addSublayer(rectangle({192, 340, 144, 76}, {0.92f, 0.68f, 0.16f, 1}));
    example.root_->addSublayer(rectangle({264, 340, 72, 76}, {0.22f, 0.36f, 0.92f, 1}));

    example.glassShape_ = std::make_shared<SDFLayer>();
    example.glassShape_->setFrame({36, 346, 132, 64});
    example.glassShape_->setSmoothness(8);
    example.glassShape_->setEffect(SDFOutputEffect{});
    example.glassShape_->setCompositesInParent(false);
    example.glassShape_->addSublayer(sdfRoundedRect({8, 8, 76, 48}, 22));
    example.glassShape_->addSublayer(sdfRoundedRect({64, 12, 60, 40}, 20, CornerCurve::Circular));
    example.root_->addSublayer(example.glassShape_);

    auto glassBgLayer = std::make_shared<BackdropLayer>();
    glassBgLayer->setFrame({36, 346, 132, 64});
    example.glassBackground_ = std::make_shared<GlassBackgroundFilter>();
    example.glassBackground_->setShape(example.glassShape_);
    example.glassBackground_->setInnerRefraction({-10, 22});
    example.glassBackground_->setBlur({2.0, {-28, -16, -6, 0}, {0, 0.3, 0.75, 1}});
    auto glassHighlight = example.glassBackground_->keyFillHighlight();
    glassHighlight.amount = 0.65;
    glassHighlight.height = 10;
    example.glassBackground_->setKeyFillHighlight(glassHighlight);
    glassBgLayer->setFilters({example.glassBackground_});
    example.root_->addSublayer(glassBgLayer);

    auto glassFgShape = std::make_shared<SDFLayer>();
    glassFgShape->setFrame({204, 346, 120, 64});
    glassFgShape->setEffect(SDFOutputEffect{});
    glassFgShape->setCompositesInParent(false);
    glassFgShape->addSublayer(sdfRoundedRect({12, 6, 96, 52}, 26, CornerCurve::Circular));
    example.root_->addSublayer(glassFgShape);

    auto glassFgLayer = std::make_shared<BackdropLayer>();
    glassFgLayer->setFrame({204, 346, 120, 64});
    example.glassForeground_ = std::make_shared<GlassForegroundFilter>();
    example.glassForeground_->setShape(glassFgShape);
    example.glassForeground_->setRefractionAmount(6);
    example.glassForeground_->setRefractionHeight(16);
    example.glassForeground_->setAberrationAmount(4);
    example.glassForeground_->setAberrationHeight(20);
    glassFgLayer->setFilters({example.glassForeground_});
    example.root_->addSublayer(glassFgLayer);

    // Band 5 (y = 432..540): Filters, VariableBlur, Vibrancy, Shared BackdropLayer, External Filter.
    auto blurredCard = rectangle({24, 436, 56, 28}, {0.95f, 0.45f, 0.25f, 1});
    example.blur_ = std::make_shared<BlurFilter>();
    example.blur_->setRadius(2.5);
    blurredCard->setFilters({example.blur_});
    example.root_->addSublayer(blurredCard);

    auto variableCard = std::make_shared<Layer>();
    variableCard->setFrame({92, 436, 80, 28});
    variableCard->addSublayer(rectangle({0, 0, 44, 28}, {1, 0.2f, 0.4f, 1}));
    variableCard->addSublayer(rectangle({36, 0, 44, 28}, {0.2f, 0.8f, 1, 1}));
    example.fillMask_ = rectangle({96, 436, 72, 28}, {1, 1, 1, 0.65f});
    example.fillMask_->setCompositesInParent(false);
    example.root_->addSublayer(example.fillMask_);
    example.variableBlur_ = std::make_shared<VariableBlurFilter>();
    example.variableBlur_->setRadius(2.0);
    example.variableBlur_->setMask(example.fillMask_);
    example.variableBlur_->setFillMask(example.fillMask_);
    example.variableBlur_->setFillRadius(1.0);
    example.variableBlur_->setFillNormalOpacity(0.25);
    variableCard->setFilters({example.variableBlur_});
    example.root_->addSublayer(variableCard);

    auto colorOpsGroup = std::make_shared<Layer>();
    colorOpsGroup->setFrame({184, 436, 72, 28});
    colorOpsGroup->addSublayer(rectangle({0, 0, 40, 28}, {0.9f, 0.25f, 0.25f, 0.8f}));
    colorOpsGroup->addSublayer(rectangle({32, 0, 40, 28}, {0.25f, 0.45f, 0.95f, 0.8f}));
    auto colorAdd = std::make_shared<ColorAddFilter>();
    colorAdd->setColor({0.25f, 0.15f, 0.05f, 0.5f});
    auto colorBright = std::make_shared<ColorBrightnessFilter>();
    colorBright->setAmount(0.1);
    auto colorMul = std::make_shared<MultiplyColorFilter>();
    colorMul->setColor({0.85f, 1.0f, 0.7f, 0.9f});
    colorOpsGroup->setFilters({colorAdd, colorBright, colorMul});
    example.root_->addSublayer(colorOpsGroup);

    example.externalGroup_ = std::make_shared<Layer>();
    example.externalGroup_->setFrame({268, 436, 68, 28});
    example.externalGroup_->addSublayer(rectangle({0, 0, 38, 28}, {0.75f, 0.25f, 0.85f, 1}));
    example.externalGroup_->addSublayer(rectangle({30, 0, 38, 28}, {0.2f, 0.75f, 0.55f, 1}));
    example.externalBrightness_ = std::make_shared<ExampleBrightnessFilter>();
    example.externalBrightness_->setAmount(0.2);
    example.externalGroup_->setFilters({example.externalBrightness_});
    example.root_->addSublayer(example.externalGroup_);

    // Threshold, OpacityPair, VibrantColorMatrix (backdrop + ordinary coverage), and shared BackdropLayer.
    auto thresholdGroup = std::make_shared<Layer>();
    thresholdGroup->setFrame({24, 476, 68, 28});
    thresholdGroup->addSublayer(rectangle({0, 0, 40, 28}, {1, 1, 1, 0.4f}));
    thresholdGroup->addSublayer(rectangle({28, 0, 40, 28}, {1, 1, 1, 0.85f}));
    auto smoothThreshold = std::make_shared<AlphaSmoothThresholdFilter>();
    smoothThreshold->setStart(0.25);
    smoothThreshold->setEnd(0.8);
    smoothThreshold->setAmount(0.65);
    smoothThreshold->setColor({0.25f, 0.9f, 0.55f, 0.9f});
    auto opacityPair = std::make_shared<OpacityPairFilter>();
    opacityPair->setAmount(0.6);
    thresholdGroup->setFilters({smoothThreshold, opacityPair});
    example.root_->addSublayer(thresholdGroup);

    auto hardThresholdGroup = rectangle({104, 476, 52, 28}, {1, 1, 1, 0.75f});
    auto hardThreshold = std::make_shared<AlphaThresholdFilter>();
    hardThreshold->setAmount(0.5);
    hardThreshold->setColor({0.95f, 0.65f, 0.2f, 0.9f});
    hardThresholdGroup->setFilters({hardThreshold});
    example.root_->addSublayer(hardThresholdGroup);

    example.root_->addSublayer(rectangle({168, 476, 80, 28}, {0.2f, 0.55f, 0.85f, 1}));
    auto vibrantCoverage = std::make_shared<ShapeLayer>();
    vibrantCoverage->setFrame({168, 476, 80, 28});
    vibrantCoverage->setPath(Path::roundedRectangle({6, 4, 68, 20}, 8).data());
    vibrantCoverage->setFillColor({1, 1, 1, 0.85f});
    auto vibrantFilter = std::make_shared<VibrantColorMatrixFilter>();
    ColorMatrix vibrantMatrix;
    vibrantMatrix.m11 = 1.6f;
    vibrantMatrix.m25 = 0.25f;
    vibrantMatrix.m33 = 1.4f;
    vibrantFilter->setColorMatrix(vibrantMatrix);
    vibrantFilter->setClampLimit(0.85);
    vibrantFilter->setBackdropAware(true);
    vibrantCoverage->setFilters({vibrantFilter});
    example.root_->addSublayer(vibrantCoverage);

    example.root_->addSublayer(rectangle({260, 476, 76, 28}, {0.85f, 0.25f, 0.55f, 1}));
    for (size_t member = 0; member < 2; ++member) {
        auto sharedBackdrop = std::make_shared<BackdropLayer>();
        sharedBackdrop->setFrame({264.0 + 36.0 * static_cast<double>(member), 480, 32, 20});
        sharedBackdrop->setGroupName("gallery-shared");
        sharedBackdrop->setCornerRadius(6);
        sharedBackdrop->setClipToBounds(true);
        sharedBackdrop->setFilters({example.blur_});
        example.root_->addSublayer(sharedBackdrop);
    }

    // Band 6 (y = 516..788): 3D Projection, Edge AA, PortalLayer, LayerOutput, ImageContent, Bitmaps, ExternalImageContent.
    example.projectedCard_ = rectangle({28, 520, 76, 44}, {0.25f, 0.82f, 0.72f, 1});
    example.projectedCard_->setCornerRadius(10);
    example.projectedCard_->setAllowsEdgeAntialiasing(true);
    example.projectedCard_->addSublayer(rectangle({10, 8, 28, 16}, {1, 0.9f, 0.3f, 1}));
    example.root_->addSublayer(example.projectedCard_);

    for (size_t index = 0; index < 2; ++index) {
        auto edge = std::make_shared<ShapeLayer>();
        edge->setFrame({120.125 + 44.0 * static_cast<double>(index), 524.25, 34.5, 16.5});
        edge->setPath(Path::rectangle({0, 0, 34.5, 16.5}).data());
        edge->setFillColor({1, 1, 1, 0.8f});
        edge->setAllowsEdgeAntialiasing(true);
        edge->setEdgeAntialiasingMask(
            index == 0
                ? EdgeAntialiasingAllEdges
                : static_cast<uint8_t>(EdgeAntialiasingMinXEdge | EdgeAntialiasingMaxYEdge)
        );
        example.root_->addSublayer(edge);
    }

    example.marker_ = rectangle({120, 548, 44, 20}, {1, 0.5f, 0.1f, 1});
    example.root_->addSublayer(example.marker_);

    example.portalSource_ = rectangle({999, 999, 48, 28}, {0.9f, 0.25f, 0.35f, 1});
    example.portalSource_->addSublayer(rectangle({12, 6, 24, 16}, {0.2f, 0.65f, 1.0f, 1}));
    example.root_->addSublayer(example.portalSource_);

    example.portal_ = std::make_shared<PortalLayer>();
    example.portal_->setFrame({216, 520, 52, 32});
    example.portal_->setSourceLayer(example.portalSource_);
    example.portal_->setHidesSourceLayer(true);
    example.root_->addSublayer(example.portal_);

    example.layerOutput_ = std::make_shared<LayerOutput>(example.portalSource_, LayerOutputUpdateMode::Live);
    example.layerOutputConsumer_ = std::make_shared<Layer>();
    example.layerOutputConsumer_->setFrame({280, 520, 56, 32});
    example.layerOutputConsumer_->setContent(std::make_shared<LayerOutputContent>(example.layerOutput_));
    example.root_->addSublayer(example.layerOutputConsumer_);

    example.matrix_ = std::make_shared<ColorMatrixFilter>();
    ColorMatrix swapRedBlue;
    swapRedBlue.m11 = 0;
    swapRedBlue.m33 = 0;
    swapRedBlue.m13 = 1;
    swapRedBlue.m31 = 1;
    swapRedBlue.m44 = 0.85f;
    example.matrix_->setColorMatrix(swapRedBlue);

    example.filteredImage_ = std::make_shared<Layer>();
    example.filteredImage_->setFrame({216, 560, 56, 28});
    example.filteredImage_->setMagnificationFilter(ContentFilter::Nearest);
    example.filteredImage_->setFilters({example.matrix_});
    example.root_->addSublayer(example.filteredImage_);

    example.roundedImage_ = std::make_shared<Layer>();
    example.roundedImage_->setFrame({280, 560, 56, 28});
    example.roundedImage_->setClipToBounds(true);
    example.roundedImage_->setCornerRadius(12);
    example.roundedImage_->setCornerCurve(CornerCurve::Circular);
    example.roundedImage_->setMagnificationFilter(ContentFilter::Nearest);
    example.root_->addSublayer(example.roundedImage_);

    const std::array<Rect, 8> imageFrames{{
        {24, 584, 84, 52},
        {120, 584, 84, 52},
        {24, 648, 96, 64},
        {132, 648, 96, 64},
        {240, 648, 60, 32},
        {308, 648, 12, 12},
        {308, 668, 12, 12},
        {240.125, 688.25, 48.5, 20.5},
    }};
    for (size_t index = 0; index < example.images_.size(); ++index) {
        auto &image = example.images_[index];
        image = std::make_shared<Layer>();
        image->setFrame(imageFrames[index]);
        image->setClipToBounds(index != 7);
        image->setAllowsEdgeAntialiasing(index == 7);
        image->setMinificationFilter(index == 5 ? ContentFilter::Trilinear : ContentFilter::Nearest);
        image->setMagnificationFilter(index == 0 ? ContentFilter::Linear : ContentFilter::Nearest);
        if (index == 2 || index == 3) {
            image->setBackgroundColor({64.0f / 255.0f, 64.0f / 255.0f, 64.0f / 255.0f, 1});
            image->setContentGravity(index == 2 ? ContentGravity::ResizeAspect : ContentGravity::ResizeAspectFill);
        }
        if (index == 4) {
            image->setContentGravity(ContentGravity::Center);
        }
        example.root_->addSublayer(image);
    }

    for (size_t index = 0; index < example.bitmaps_.size(); ++index) {
        auto layer = std::make_shared<Layer>();
        layer->setFrame({24.0 + 62.0 * static_cast<double>(index), 728, 48, 36});
        layer->setMinificationFilter(ContentFilter::Nearest);
        layer->setMagnificationFilter(ContentFilter::Nearest);
        example.root_->addSublayer(layer);
        example.bitmaps_[index] = std::move(layer);
    }

    example.galleryExternalImageLayer_ = std::make_shared<Layer>();
    example.galleryExternalImageLayer_->setFrame({280, 724, 56, 44});
    example.galleryExternalImageLayer_->setCornerRadius(10);
    example.galleryExternalImageLayer_->setClipToBounds(true);
    example.galleryExternalImageLayer_->setMinificationFilter(ContentFilter::Trilinear);
    example.galleryExternalImageLayer_->setMagnificationFilter(ContentFilter::Linear);
    example.root_->addSublayer(example.galleryExternalImageLayer_);

    updateGalleryVariant(example, 0);
    example.variant_ = 0;
    example.renderer_.setLayer(example.root_);
}

bool auditClean(const ipr::vulkan::LayerRenderer &renderer) {
    const auto &encoder = renderer.frameEncoder();
    const auto &metrics = renderer.frameMetrics();
    return encoder.undeclaredAccessCount() == 0 &&
        encoder.uncoveredAccessCount() == 0 &&
        encoder.usageDefectCount() == 0 &&
        encoder.usageConflictCount() == 0 &&
        encoder.invalidBlitStepCount() == 0 &&
        encoder.invalidDrawStepCount() == 0 &&
        encoder.failedOperationCount() == 0 &&
        metrics.reasons[static_cast<size_t>(ipr::RenderPassReason::unattributed)].passes == 0 &&
        renderer.validationIssueCount() == 0;
}

} // namespace

extern "C" JNIEXPORT jlong JNICALL Java_me_ktiays_ipr_example_MainActivity_createRenderer(
    JNIEnv *,
    jclass,
    jboolean validation,
    jint scenario,
    jboolean capture
) {
    ipr::android::installDiagnosticSink();
    ipr::vulkan::Device::Options options;
    options.enablesValidation = static_cast<bool>(validation);
    options.enablesSurfaceExtensions = true;
    auto device = ipr::vulkan::Device::create(options);
    if (!device) {
        IPR_REPORT_ERROR(kLogCategory, "Failed to create Vulkan device");
        return 0;
    }
    auto result = std::make_unique<Example>(std::move(device), scenario);
    #if defined(IPR_DEBUG)
    result->renderer_.setCapturesFrames(static_cast<bool>(capture));
    #else
    (void)capture;
    #endif
    if (scenario == 26) {
        configureExternalImageContent(*result);
    } else if (scenario == 24) {
        configureOrientation(*result);
    } else if (scenario == 18) {
        configureTextureBatches(*result);
    } else if (scenario == 17) {
        configureSolidBatches(*result);
    } else {
        configureGallery(*result);
    }
    return reinterpret_cast<jlong>(result.release());
}

extern "C" JNIEXPORT void JNICALL Java_me_ktiays_ipr_example_MainActivity_destroyRenderer(
    JNIEnv *,
    jclass,
    jlong handle
) {
    delete exampleFromHandle(handle);
}

extern "C" JNIEXPORT jlong JNICALL Java_me_ktiays_ipr_example_MainActivity_acquireSurface(
    JNIEnv *environment,
    jclass,
    jobject surface
) {
    if (!surface) {
        return 0;
    }
    return reinterpret_cast<jlong>(ANativeWindow_fromSurface(environment, surface));
}

extern "C" JNIEXPORT jboolean JNICALL Java_me_ktiays_ipr_example_MainActivity_attachSurface(
    JNIEnv *,
    jclass,
    jlong handle,
    jlong nativeWindow
) {
    auto *value = exampleFromHandle(handle);
    auto *window = reinterpret_cast<ANativeWindow *>(nativeWindow);
    bool attached = false;
    if (value && window) {
        attached = value->windowOutput_->attachWindow(window);
        if (attached) {
            value->renderer_.prepare(value->windowOutput_->format());
            value->renderer_.setOutput(value->windowOutput_);
            value->renderer_.setNeedsRedraw();
        }
    }
    if (window) {
        ANativeWindow_release(window);
    }
    return attached;
}

extern "C" JNIEXPORT void JNICALL Java_me_ktiays_ipr_example_MainActivity_detachSurface(
    JNIEnv *,
    jclass,
    jlong handle
) {
    if (auto *value = exampleFromHandle(handle)) {
        value->renderer_.setOutput(nullptr);
        value->windowOutput_->detachWindow();
        value->renderer_.releaseTransientResources();
        value->device_->waitUntilIdle();
    }
}

extern "C" JNIEXPORT jboolean JNICALL Java_me_ktiays_ipr_example_MainActivity_resizeSurface(
    JNIEnv *,
    jclass,
    jlong handle
) {
    auto *value = exampleFromHandle(handle);
    if (!value || !value->windowOutput_->hasWindow()) {
        return false;
    }
    const bool refreshed = value->windowOutput_->refreshSize();
    value->renderer_.setNeedsRedraw();
    return refreshed;
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_me_ktiays_ipr_example_MainActivity_readFrame(
    JNIEnv *environment,
    jclass,
    jlong handle
) {
    #if defined(IPR_DEBUG)
    auto *value = exampleFromHandle(handle);
    if (!value) {
        return nullptr;
    }
    const uint32_t width = value->renderer_.capturedFrameWidth();
    const uint32_t height = value->renderer_.capturedFrameHeight();
    const auto &rgba = value->renderer_.capturedFrameRGBA8();
    const uint64_t expectedBytes = static_cast<uint64_t>(width) * height * 4;
    if (width == 0 ||
        height == 0 ||
        rgba.size() != expectedBytes ||
        expectedBytes > static_cast<uint64_t>(INT32_MAX - 8)) {
        return nullptr;
    }
    jbyteArray result = environment->NewByteArray(static_cast<jsize>(expectedBytes + 8));
    if (!result) {
        return nullptr;
    }
    jbyte header[8];
    for (unsigned index = 0; index < 4; ++index) {
        header[index] = static_cast<jbyte>((width >> (index * 8)) & 0xffu);
        header[index + 4] = static_cast<jbyte>((height >> (index * 8)) & 0xffu);
    }
    environment->SetByteArrayRegion(result, 0, 8, header);
    environment->SetByteArrayRegion(
        result,
        8,
        static_cast<jsize>(expectedBytes),
        reinterpret_cast<const jbyte *>(rgba.data())
    );
    return result;
    #else
    (void)environment;
    (void)handle;
    return nullptr;
    #endif
}

extern "C" JNIEXPORT jboolean JNICALL Java_me_ktiays_ipr_example_MainActivity_render(
    JNIEnv *,
    jclass,
    jlong handle,
    jint variant
) {
    auto *value = exampleFromHandle(handle);
    if (!value || !value->windowOutput_->hasWindow()) {
        return false;
    }
    auto &renderer = value->renderer_;
    value->windowOutput_->refreshSize();
    const VkExtent2D extent = value->windowOutput_->pixelSize();
    if (extent.width == 0 || extent.height == 0) {
        return false;
    }
    const double scale = static_cast<double>(extent.width) / 360.0;
    renderer.setRenderScale(scale);
    value->root_->setFrame({0, 0, 360.0, static_cast<double>(extent.height) / scale});

    if (value->scenario_ == 26) {
        if (value->variant_ != variant) {
            applyExternalImageContent(*value, variant);
            value->variant_ = variant;
        }
        const bool rendered = renderer.renderIfNeeded();
        if (rendered) {
            if (!value->verifiedExternalImage_) {
                if (!verifyExternalImageOwnership(*value)) {
                    IPR_REPORT_ERROR(kLogCategory, "External image registry ownership contracts failed");
                    return false;
                }
                value->verifiedExternalImage_ = true;
            }
            const auto &metrics = renderer.frameMetrics();
            if (metrics.compositePasses != 1 ||
                metrics.projectionPasses != 2 ||
                metrics.reasons[static_cast<size_t>(ipr::RenderPassReason::unattributed)].passes != 0 ||
                metrics.imageTextureBytes == 0) {
                IPR_REPORT_ERROR(
                    kLogCategory,
                    "External image content must composite its shared texture with attributed projection passes"
                );
                return false;
            }
            IPR_TRACE(
                kLogCategory,
                "External image content variant ",
                variant,
                " at ",
                extent.width,
                "x",
                extent.height
            );
        }
        return rendered;
    }

    if (value->scenario_ == 24) {
        const auto logical = value->root_->bounds().size;
        const std::array<ipr::Rect, 5> regions{{
            {0.04, 0.07, 0.17, 0.13},
            {0.71, 0.04, 0.23, 0.19},
            {0.03, 0.76, 0.13, 0.18},
            {0.68, 0.70, 0.28, 0.24},
            {0.43, 0.44, 0.14, 0.12},
        }};
        for (size_t index = 0; index < regions.size(); ++index) {
            const auto &region = regions[index];
            const ipr::Size itemExtent{
                region.size.width * logical.width,
                region.size.height * logical.height,
            };
            value->orientationLayers_[index]->setBounds({0, 0, itemExtent.width, itemExtent.height});
            value->orientationLayers_[index]->setPosition({
                region.origin.x * logical.width + itemExtent.width / 2.0,
                region.origin.y * logical.height + itemExtent.height / 2.0,
            });
        }
        value->orientationLayers_.back()->setBackgroundColor(
            variant == 0 ? ipr::Color{1, 0, 1, 1} : ipr::Color{0, 1, 1, 1}
        );
        const double angle = variant == 0 ? 0.5235987755982988 : -0.5235987755982988;
        value->orientationLayers_.back()->setTransform(ipr::Transform3D::rotation(angle, 0, 0, 1));
        value->variant_ = variant;
        const bool rendered = renderer.renderIfNeeded();
        if (rendered) {
            const auto &metrics = renderer.frameMetrics();
            if (metrics.compositePasses == 0 ||
                metrics.reasons[static_cast<size_t>(ipr::RenderPassReason::unattributed)].passes != 0) {
                IPR_REPORT_ERROR(kLogCategory, "Orientation fixture produced unattributed passes");
                return false;
            }
            IPR_TRACE(
                kLogCategory,
                "Orientation variant ",
                variant,
                " at ",
                extent.width,
                "x",
                extent.height
            );
        }
        return rendered;
    }

    if (value->scenario_ == 17 || value->scenario_ == 18) {
        if (value->variant_ != variant) {
            if (value->scenario_ == 18) {
                updateTextureBatches(*value, variant);
            } else {
                updateSolidBatches(*value, variant);
            }
            value->variant_ = variant;
        }
        const bool rendered = renderer.renderIfNeeded();
        if (rendered) {
            const auto &metrics = renderer.frameMetrics();
            const uint64_t expectedOpaque = variant ? 17u : 25u;
            const bool exactSolidCount = value->scenario_ == 17
                ? (metrics.compositeInstances == 49 && metrics.opaqueInstances == expectedOpaque)
                : (metrics.compositeInstances >= 49 && metrics.opaqueInstances >= expectedOpaque);
            if (metrics.renderEncoders != 1 ||
                metrics.compositePasses != 1 ||
                !exactSolidCount ||
                metrics.compositeDrawCalls == 0 ||
                metrics.compositeDrawCalls >= metrics.compositeInstances) {
                IPR_REPORT_ERROR(
                    kLogCategory,
                    "Composite instances must preserve coverage and reduce draws in one presentation pass"
                );
                return false;
            }
            IPR_TRACE(
                kLogCategory,
                value->scenario_ == 18 ? "Texture batches variant " : "Solid batches variant ",
                variant,
                " at ",
                extent.width,
                "x",
                extent.height
            );
        }
        return rendered;
    }

    if (value->variant_ != variant) {
        updateGalleryVariant(*value, variant);
        value->variant_ = variant;
    }
    if (!renderer.needsRedraw()) {
        return true;
    }
    const bool rendered = renderer.renderIfNeeded();
    if (rendered) {
        const auto &metrics = renderer.frameMetrics();
        if (metrics.reasons[static_cast<size_t>(ipr::RenderPassReason::unattributed)].passes != 0 ||
            renderer.validationIssueCount() != 0) {
            IPR_REPORT_ERROR(kLogCategory, "Gallery frame produced unattributed passes or validation issues");
            return false;
        }
        const uint64_t finalPasses =
            metrics.reasons[static_cast<size_t>(ipr::RenderPassReason::final)].passes;
        IPR_TRACE(
            kLogCategory,
            "Presented variant ",
            variant,
            " at ",
            extent.width,
            "x",
            extent.height,
            "; final passes=",
            finalPasses
        );
    }
    return rendered;
}

extern "C" JNIEXPORT jboolean JNICALL Java_me_ktiays_ipr_example_MainActivity_verifyRenderer(
    JNIEnv *,
    jclass,
    jlong handle,
    jint step
) {
    auto *value = exampleFromHandle(handle);
    if (!value) {
        return false;
    }
    auto &renderer = value->renderer_;
    bool passed = true;
    std::vector<int> failedLines;
    const auto check = [&](bool condition, int line) {
        if (!condition) {
            passed = false;
            failedLines.push_back(line);
        }
    };

    if (step == 0) {
        IPR_TRACE(kLogCategory, "Android contracts started");
        check(!renderer.renderIfNeeded() && !renderer.needsRedraw(), __LINE__);
        renderer.frameEncoder().setAuditsDeclarations(true);
        renderer.frameEncoder().setValidatesUsages(true);
        renderer.setNeedsRedraw();
        check(renderer.renderIfNeeded(), __LINE__);
        check(auditClean(renderer), __LINE__);
        check(renderer.frameMetrics().cornerMasks >= 1, __LINE__);
        check(renderer.frameMetrics().projectionPasses >= 1, __LINE__);
        check(renderer.frameMetrics().backdropCaptures >= 1, __LINE__);
        check(renderer.frameMetrics().sdfFieldSurfaces >= 1, __LINE__);
    } else if (step == 1) {
        const ipr::Point original = value->marker_->position();
        value->marker_->setPosition({original.x + 8.0, original.y});
        check(renderer.needsRedraw() && renderer.renderIfNeeded(), __LINE__);
        check(!renderer.frameMetrics().fullDamage && renderer.frameMetrics().damagePixels > 0, __LINE__);
        check(auditClean(renderer), __LINE__);
        value->marker_->setPosition(original);
        check(renderer.renderIfNeeded(), __LINE__);
        renderer.setNeedsRedraw();
        check(renderer.renderIfNeeded(), __LINE__);
        check(renderer.frameMetrics().poolAllocations == 0, __LINE__);
        check(auditClean(renderer), __LINE__);
    } else if (step == 2) {
        const size_t before = ExampleBrightnessPass::livingCount();
        auto temporary = rectangle({16, 16, 24, 24}, {0.8f, 0.3f, 0.2f, 1});
        auto customFilter = std::make_shared<ExampleBrightnessFilter>();
        customFilter->setAmount(0.15);
        std::weak_ptr<ipr::Filter> weakFilter = customFilter;
        temporary->setFilters({customFilter});
        value->root_->addSublayer(temporary);
        check(renderer.renderIfNeeded(), __LINE__);
        check(ExampleBrightnessPass::livingCount() == before + 1, __LINE__);
        temporary->setFilters({});
        temporary->removeFromSuperlayer();
        customFilter.reset();
        check(weakFilter.expired(), __LINE__);
        check(renderer.renderIfNeeded(), __LINE__);
        check(ExampleBrightnessPass::livingCount() == before, __LINE__);

        size_t unregisteredErrors = 0;
        {
            ipr::ScopedDiagnosticSink sink([&](const ipr::Diagnostic &diagnostic) {
                if (diagnostic.level == ipr::DiagnosticLevel::Error) {
                    ++unregisteredErrors;
                }
            });
            auto badLayer = rectangle({16, 16, 16, 16}, {1, 0, 0, 1});
            badLayer->setFilters({std::make_shared<UnregisteredExampleFilter>()});
            value->root_->addSublayer(badLayer);
            check(renderer.renderIfNeeded(), __LINE__);
            check(unregisteredErrors >= 1, __LINE__);
            badLayer->removeFromSuperlayer();
            check(renderer.renderIfNeeded(), __LINE__);
        }
        check(auditClean(renderer), __LINE__);
    } else if (step == 3) {
        const size_t before = ipr::example::externalImageRasterizerCount();
        auto externalContent = std::make_shared<ipr::example::ExternalImageContent>(
            std::make_shared<ExternalImageSource>(1)
        );
        std::weak_ptr<ipr::LayerContent> weakContent = externalContent;
        auto holder = rectangle({8, 8, 16, 16}, {0, 0, 0, 0});
        holder->setContent(externalContent);
        value->root_->addSublayer(holder);
        check(renderer.renderIfNeeded(), __LINE__);
        check(ipr::example::externalImageRasterizerCount() == before + 1, __LINE__);
        holder->setContent(nullptr);
        holder->removeFromSuperlayer();
        holder.reset();
        externalContent.reset();
        check(renderer.renderIfNeeded(), __LINE__);
        check(weakContent.expired(), __LINE__);
        check(ipr::example::externalImageRasterizerCount() == before, __LINE__);
        check(auditClean(renderer), __LINE__);
    } else if (step == 4) {
        size_t filterErrors = 0;
        {
            ipr::ScopedDiagnosticSink sink([&](const ipr::Diagnostic &diagnostic) {
                if (diagnostic.level == ipr::DiagnosticLevel::Error) {
                    ++filterErrors;
                }
            });
            value->variableBlur_->setNormalizesEdges(true);
            value->variableBlur_->setRadius(12.0);
            check(renderer.renderIfNeeded() && filterErrors == 0, __LINE__);
            value->variableBlur_->setNormalizesEdges(false);
            value->variableBlur_->setRadius(2.0);
            check(renderer.renderIfNeeded() && filterErrors == 0, __LINE__);

            value->displacement_->setMap(nullptr);
            check(renderer.renderIfNeeded(), __LINE__);
            value->displacement_->setMap(value->displacementMapLayer_);
            check(renderer.renderIfNeeded(), __LINE__);
        }
        check(auditClean(renderer), __LINE__);
    } else if (step == 5) {
        const auto shape = value->shapes_[0];
        const auto originalSampling = shape->minificationFilter();
        shape->setFillColor({1, 0, 0, 0.6f});
        check(renderer.renderIfNeeded(), __LINE__);
        shape->setMinificationFilter(ipr::ContentFilter::Trilinear);
        check(renderer.renderIfNeeded(), __LINE__);
        auto shared = std::make_shared<ipr::Layer>();
        shared->setFrame({0, 0, 12, 12});
        shared->setContent(shape->content());
        shared->setMinificationFilter(ipr::ContentFilter::Trilinear);
        value->root_->addSublayer(shared);
        check(renderer.renderIfNeeded(), __LINE__);
        shared->removeFromSuperlayer();
        shape->setMinificationFilter(originalSampling);
        shape->setFillColor({1, 1, 1, 1});
        check(renderer.renderIfNeeded(), __LINE__);
        check(auditClean(renderer), __LINE__);
    } else if (step == 6) {
        const auto source = std::static_pointer_cast<const TestImageSource>(
            value->imageContent_->source()
        );
        const size_t rasterCalls = source->rasterizations();
        renderer.setNeedsRedraw();
        check(renderer.renderIfNeeded() && source->rasterizations() == rasterCalls, __LINE__);
        value->imageContent_->didChange();
        check(renderer.renderIfNeeded() && source->rasterizations() == rasterCalls + 1, __LINE__);

        size_t portalErrors = 0;
        {
            ipr::ScopedDiagnosticSink sink([&](const ipr::Diagnostic &diagnostic) {
                if (diagnostic.level == ipr::DiagnosticLevel::Error) {
                    ++portalErrors;
                }
            });
            value->portal_->setSourceLayer(value->root_);
            (void)renderer.renderIfNeeded();
            check(portalErrors >= 1, __LINE__);
            value->portal_->setSourceLayer(value->portalSource_);
            check(renderer.renderIfNeeded(), __LINE__);
        }
        check(auditClean(renderer), __LINE__);
    } else if (step == 7) {
        value->shadowLayer_->setShadowRadius(0.0);
        check(renderer.renderIfNeeded(), __LINE__);
        value->shadowLayer_->setShadowPathIsBounds(false);
        value->shadowLayer_->setShadowRadius(5.0);
        check(renderer.renderIfNeeded(), __LINE__);
        value->shadowLayer_->setShadowPathIsBounds(true);
        value->shadowLayer_->setShadowRadius(6.0);
        check(renderer.renderIfNeeded(), __LINE__);
        check(auditClean(renderer), __LINE__);
    } else if (step == 8) {
        renderer.releaseTransientResources();
        check(renderer.needsRedraw() && renderer.renderIfNeeded(), __LINE__);
        check(auditClean(renderer), __LINE__);
    } else if (step == 9) {
        check(value->windowOutput_->refreshSize(true), __LINE__);
        check(value->windowOutput_->refreshSize(true), __LINE__);
        for (size_t frame = 0; frame < 6; ++frame) {
            renderer.setNeedsRedraw();
            check(renderer.renderIfNeeded(), __LINE__);
        }
        check(auditClean(renderer), __LINE__);
        renderer.frameEncoder().setAuditsDeclarations(false);
    }

    if (passed && step == 9) {
        IPR_TRACE(
            kLogCategory,
            "Android contracts passed: audits, damage, external registries, filters, shapes, images, portals, shadows, transient purge and swapchain retirement"
        );
    } else if (!passed) {
        for (const int line : failedLines) {
            IPR_TRACE(kLogCategory, "Contract failed at line ", line);
        }
        IPR_REPORT_ERROR(kLogCategory, "Android contract checks failed");
    }
    return passed;
}

extern "C" JNIEXPORT jboolean JNICALL Java_me_ktiays_ipr_example_BitmapFixtures_setBitmap(
    JNIEnv *environment,
    jclass,
    jlong handle,
    jobject bitmap,
    jint slot
) {
    auto *value = exampleFromHandle(handle);
    if (!value || slot < 0 || static_cast<size_t>(slot) >= value->bitmaps_.size()) {
        return false;
    }
    ipr::DiagnosticGate gate;
    auto source = ipr::android::copyBitmapImageSource(environment, bitmap, gate);
    if (!source) {
        return false;
    }
    const bool verified = std::async(std::launch::async, [source, slot] {
        std::vector<uint8_t> pixels;
        const auto size = source->pixelSize();
        bool ok = source->rasterize(
            static_cast<size_t>(size.width),
            static_cast<size_t>(size.height),
            size,
            pixels
        );
        ok &= !source->rasterizesOnOwningThread();
        if (slot < 2) {
            ok &= size == ipr::Size{8, 4} && !source->isOpaque();
            ok &= source->rasterizeRegion({0, 2, 1, 1}, pixels);
            ok &= pixels == std::vector<uint8_t>{112, 32, 16, 128};
            ok &= source->rasterizeRegion({4, 2, 1, 1}, pixels);
            ok &= pixels == std::vector<uint8_t>{0, 0, 0, 0};
        } else if (slot == 3) {
            ok &= size == ipr::Size{3, 2} && !source->isOpaque();
            ok &= source->rasterizeRegion({0, 0, 3, 2}, pixels);
            ok &= pixels == std::vector<uint8_t>{
                0, 0, 0, 0,
                0, 0, 0, 128,
                0, 0, 0, 255,
                0, 0, 0, 255,
                0, 0, 0, 64,
                0, 0, 0, 0,
            };
        } else {
            ok &= size == ipr::Size{3, 2} && source->isOpaque();
            ok &= source->rasterizeRegion({0, 1, 1, 1}, pixels);
            ok &= pixels == std::vector<uint8_t>{255, 0, 0, 255};
        }
        ok &= !source->rasterizeRegion({-1, 0, 1, 1}, pixels) && pixels.empty();
        ok &= !source->rasterizeRegion({0.5, 0, 1, 1}, pixels);
        ok &= !source->rasterizeRegion({size.width, 0, 1, 1}, pixels);
        ok &= !source->rasterizeRegion({0, 0, 0, 1}, pixels);
        ipr::ImageContent content(source);
        ok &= content.copyPixels(
            static_cast<size_t>(size.width) + 1,
            static_cast<size_t>(size.height) + 1,
            pixels
        );
        const size_t stride = (static_cast<size_t>(size.width) + 1) * 4;
        if (ok) {
            ok &= std::equal(
                pixels.end() - static_cast<std::ptrdiff_t>(stride),
                pixels.end(),
                pixels.end() - static_cast<std::ptrdiff_t>(stride * 2)
            );
        }
        return ok;
    }).get();
    if (!verified) {
        IPR_REPORT_ERROR(kLogCategory, "Bitmap pixel, region or threading contracts failed");
        return false;
    }
    auto content = std::make_shared<ipr::ImageContent>(std::move(source));
    value->bitmaps_[slot]->setContent(content);
    if (slot == 0) {
        value->filteredImage_->setContent(content);
        value->roundedImage_->setContent(content);
    }
    IPR_TRACE(kLogCategory, "Bitmap source contracts passed for slot ", slot);
    return true;
}

extern "C" JNIEXPORT jboolean JNICALL Java_me_ktiays_ipr_example_BitmapFixtures_verifyRejectedBitmap(
    JNIEnv *environment,
    jclass,
    jobject bitmap
) {
    size_t errors = 0;
    ipr::ScopedDiagnosticSink capture([&](const ipr::Diagnostic &diagnostic) {
        if (diagnostic.level == ipr::DiagnosticLevel::Error) {
            ++errors;
        }
    });
    ipr::DiagnosticGate gate;
    const auto first = ipr::android::copyBitmapImageSource(environment, bitmap, gate);
    const auto second = ipr::android::copyBitmapImageSource(environment, bitmap, gate);
    return !first && !second && errors == 1 && !environment->ExceptionCheck();
}
