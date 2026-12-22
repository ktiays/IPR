//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Contents/ContentRegistry.h"
#include "Diagnostics/Diagnostics.h"
#include "Scene/EncodedContent.h"
#include "Scene/ImageContent.h"
#include "Scene/LayerOutput.h"
#include "Scene/ShapeContent.h"
#include "Scene/ShapeLayer.h"
#include "Vulkan/Contents/EncodedContent.h"
#include "Vulkan/PixelFormat.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <string>
#include <typeinfo>
#include <vector>

namespace ipr::vulkan {

namespace {

constexpr double kMinificationThreshold = 0.5;

std::array<float, 4> premultiplied(Color color) {
    return {
        color.red * color.alpha,
        color.green * color.alpha,
        color.blue * color.alpha,
        color.alpha,
    };
}

bool allPixelsOpaque(const std::vector<uint8_t> &pixels) {
    for (size_t index = 3; index < pixels.size(); index += 4) {
        if (pixels[index] != 255) {
            return false;
        }
    }
    return !pixels.empty();
}

class UnsupportedContent final : public ContentRasterizer {
public:
    explicit UnsupportedContent(LayerContent &content)
        : content_(content) {
        IPR_REPORT_ERROR("Vulkan", "content has no Vulkan implementation; content not drawn");
        content_.setPreparationState(RenderState::Failed);
    }

    LayerContent &model() const override {
        return content_;
    }

private:
    LayerContent &content_;
};

/// Shape content (`ipr::ShapeContent`, `Metal/Contents/ShapeContent.mm`): solid bounds fills draw
/// directly from their color, while general fills and strokes evaluate through `PathFieldRasterizer`.
class ShapeContent final : public ContentRasterizer {
public:
    explicit ShapeContent(ipr::ShapeContent &content)
        : content_(content) {}

    LayerContent &model() const override {
        return content_;
    }

    bool overwritesFullAtlasSlot() const override {
        return true;
    }

    Size preparedSize(double scale) override {
        const Size size = content_.contentSize(scale);
        if (size.width <= 0 || size.height <= 0) {
            content_.setPreparationState(RenderState::Empty);
        }
        return size;
    }

    std::optional<Color> prepareSolidFill() override {
        const auto layer = content_.layer();
        if (!layer || !layer->pathData()) {
            return std::nullopt;
        }
        updateGeometry(*layer);
        const auto color = layer->uniformFillColor();
        if (color) {
            content_.setPreparationState(RenderState::Ready);
            gate_.reset();
        }
        return color;
    }

    bool preparePathField(double renderScale, PathFieldInput &input) override {
        const auto layer = content_.layer();
        if (!layer || !layer->pathData()) {
            return false;
        }
        updateGeometry(*layer);
        const std::shared_ptr<const path::PathTopology> topology = layer->topology(renderScale);
        if (!topology || !topology->ok) {
            content_.setPreparationState(RenderState::Failed);
            report(topology ? topology->diagnostic : std::string("path topology is unavailable"));
            return false;
        }
        const Point origin = layer->bounds().origin;
        auto entry = segments_.entryForTopology(
            topology,
            {origin.x * renderScale, origin.y * renderScale},
            false
        );
        if (entry->diagnostic) {
            content_.setPreparationState(RenderState::Failed);
            report(*entry->diagnostic);
            return false;
        }
        input.segments = entry;
        input.fillColor = layer->fills() ? premultiplied(layer->fillColor()) : std::array<float, 4>{0, 0, 0, 0};
        input.strokeColor = layer->stroke() ? premultiplied(layer->strokeColor()) : std::array<float, 4>{0, 0, 0, 0};
        content_.setPreparationState(RenderState::Ready);
        gate_.reset();
        return true;
    }

    void releaseTransientResources() override {
        segments_.clear();
    }

private:
    void updateGeometry(const ShapeLayer &layer) {
        if (geometryRevision_ != layer.geometryRevision()) {
            segments_.clear();
            gate_.reset();
            geometryRevision_ = layer.geometryRevision();
        }
    }

    void report(const std::string &diagnostic) {
        gate_.report(
            DiagnosticLevel::Error,
            "ShapeContent",
            diagnostics::message(static_cast<const void *>(content_.layer().get()), ": ", diagnostic)
        );
    }

    ipr::ShapeContent &content_;
    path::PathSegmentCache<> segments_;
    uint64_t geometryRevision_ = 0;
    DiagnosticGate gate_;
};

/// Image content (`ipr::ImageContent`, `Metal/Contents/ImageContent.mm`): host premultiplied BGRA8
/// rasters into atlas slots, and standalone mipmapped 8-bit textures for trilinear minification at or
/// below half native resolution.
class ImageContent final : public ContentRasterizer {
public:
    explicit ImageContent(ipr::ImageContent &content)
        : content_(content) {}

    LayerContent &model() const override {
        return content_;
    }

    bool rendersRegions() const override {
        return content_.rasterizesRegions();
    }

    bool rendersOpaque() const override {
        return opaque_;
    }

    bool overwritesFullAtlasSlot() const override {
        return true;
    }

    bool rasterizePixels(
        size_t width,
        size_t height,
        const std::optional<Rect> &region,
        std::vector<uint8_t> &pixels
    ) override {
        refreshRevision();
        opaque_ = false;
        if (width == 0 || height == 0 || !content_.source()) {
            return false;
        }
        if (region) {
            if (region->size.width != width || region->size.height != height) {
                return false;
            }
            return content_.copyRegionPixels(*region, pixels) && pixels.size() >= width * height * 4;
        }
        const Size sourceSize = content_.source()->pixelSize();
        if (sourceSize.width <= 0 || sourceSize.height <= 0) {
            return false;
        }
        if (!makeNativeBitmap(width, height)) {
            return false;
        }
        opaque_ = nativeBitmapOpaque_;
        pixels = nativeBitmap_;
        return pixels.size() >= width * height * 4;
    }

    rendering::SurfaceRef standaloneSurface(Size targetPixelSize, ContentContext &context) override {
        refreshRevision();
        if (!content_.source()) {
            return nullptr;
        }
        if (mipmappedSurface_) {
            return mipmappedSurface_;
        }
        const Size sourceSize = content_.source()->pixelSize();
        if (sourceSize.width <= 0 || sourceSize.height <= 0) {
            return nullptr;
        }
        const double scaleX = targetPixelSize.width / sourceSize.width;
        const double scaleY = targetPixelSize.height / sourceSize.height;
        if (scaleX > kMinificationThreshold && scaleY > kMinificationThreshold) {
            return nullptr;
        }

        const size_t width = static_cast<size_t>(sourceSize.width);
        const size_t height = static_cast<size_t>(sourceSize.height);
        if (width == 0 || height == 0 || !makeNativeBitmap(width, height)) {
            content_.setPreparationState(RenderState::Failed);
            return nullptr;
        }

        const DeviceCapabilities &capabilities = context.device.capabilities();
        const VkFormat format = cpuBGRAImageFormat(capabilities);
        const VkImageUsageFlags usage = imageUsageFlags(
            TextureUsage::ShaderRead | TextureUsage::RenderTarget,
            format,
            capabilities
        );
        if (format == VK_FORMAT_UNDEFINED || usage == 0) {
            content_.setPreparationState(RenderState::Failed);
            return nullptr;
        }

        Image::Descriptor descriptor;
        descriptor.width = static_cast<uint32_t>(width);
        descriptor.height = static_cast<uint32_t>(height);
        descriptor.format = format;
        descriptor.usage = usage;
        descriptor.mipLevelCount = mipLevelCountForSize(descriptor.width, descriptor.height);
        auto mipImage = Image::create(context.device, descriptor);
        if (!mipImage) {
            content_.setPreparationState(RenderState::Failed);
            return nullptr;
        }
        if (context.frameMetrics) {
            ++context.frameMetrics->textureAllocations;
        }

        rendering::SurfaceRef surface = context.surfaces.surface(mipImage);
        if (!surface) {
            content_.setPreparationState(RenderState::Failed);
            return nullptr;
        }

        const uint8_t *uploadData = nativeBitmap_.data();
        std::vector<uint8_t> swapped;
        if (format == VK_FORMAT_R8G8B8A8_UNORM) {
            swapped = nativeBitmap_;
            swapBGRA8AndRGBA8(swapped);
            uploadData = swapped.data();
        }

        auto staged = context.staging.stage(
            uploadData,
            descriptor.width,
            descriptor.height,
            4,
            surface,
            0,
            0,
            0
        );
        if (!staged) {
            content_.setPreparationState(RenderState::Failed);
            return nullptr;
        }

        const rendering::AttributionScope attribution(
            &context.encoder.frameRecorder(),
            RenderPassReason::content,
            nullptr
        );
        StagingUploads::recordCopies(context.encoder, {std::move(*staged)});
        if (descriptor.mipLevelCount > 1) {
            context.encoder.appendBlit({rendering::BlitStep::generateMipmaps(surface)});
        }

        opaque_ = nativeBitmapOpaque_;
        content_.setPreparationState(RenderState::Ready);
        mipmappedImage_ = std::move(mipImage);
        mipmappedSurface_ = std::move(surface);
        return mipmappedSurface_;
    }

    void releaseTransientResources() override {
        mipmappedSurface_.reset();
        mipmappedImage_.reset();
        nativeBitmap_.clear();
        nativeBitmap_.shrink_to_fit();
        nativeBitmapOpaque_ = false;
    }

    void discardUnrenderedTextures() override {
        mipmappedSurface_.reset();
        mipmappedImage_.reset();
    }

    uint64_t retainedTextureBytes() const override {
        return mipmappedImage_ ? mipmappedImage_->allocatedBytes() : 0;
    }

private:
    void refreshRevision() {
        if (revision_ != content_.revision()) {
            mipmappedSurface_.reset();
            mipmappedImage_.reset();
            nativeBitmap_.clear();
            nativeBitmapOpaque_ = false;
            revision_ = content_.revision();
        }
    }

    bool makeNativeBitmap(size_t width, size_t height) {
        if (!nativeBitmap_.empty() && nativeBitmapWidth_ == width && nativeBitmapHeight_ == height) {
            return true;
        }
        nativeBitmap_.clear();
        if (!content_.copyPixels(width, height, nativeBitmap_) || nativeBitmap_.size() < width * height * 4) {
            nativeBitmap_.clear();
            nativeBitmapOpaque_ = false;
            return false;
        }
        nativeBitmapWidth_ = width;
        nativeBitmapHeight_ = height;
        nativeBitmapOpaque_ = content_.source()->isOpaque() && allPixelsOpaque(nativeBitmap_);
        return true;
    }

    ipr::ImageContent &content_;
    uint64_t revision_ = std::numeric_limits<uint64_t>::max();
    std::vector<uint8_t> nativeBitmap_;
    size_t nativeBitmapWidth_ = 0;
    size_t nativeBitmapHeight_ = 0;
    bool nativeBitmapOpaque_ = false;
    bool opaque_ = false;
    std::shared_ptr<Image> mipmappedImage_;
    rendering::SurfaceRef mipmappedSurface_;
};

template <typename Model>
bool matchesExactContent(const ipr::LayerContent &content) {
    return typeid(content) == typeid(Model);
}

template <typename Model, typename Rasterizer>
std::shared_ptr<ContentRasterizer> createBuiltInRasterizer(const std::shared_ptr<ipr::LayerContent> &content) {
    return std::make_shared<Rasterizer>(static_cast<Model &>(*content));
}

/// Built-in rows match exact Core types (`typeid`) so external C++ subclasses of built-in models
/// fall through to registered factories.
const ContentRasterizerFactory kBuiltInFactories[] = {
    {
        matchesContent<ipr::LayerOutputContent>,
        [](const std::shared_ptr<ipr::LayerContent> &) -> std::shared_ptr<ContentRasterizer> {
            return nullptr;
        },
        true,
    },
    {
        matchesExactContent<ipr::ImageContent>,
        createBuiltInRasterizer<ipr::ImageContent, ImageContent>,
        true,
    },
    {
        matchesExactContent<ipr::ShapeContent>,
        createBuiltInRasterizer<ipr::ShapeContent, ShapeContent>,
        true,
    },
    {
        matchesExactContent<ipr::EncodedContent>,
        createBuiltInRasterizer<ipr::EncodedContent, EncodedContent>,
        true,
    },
};

struct RegisteredFactories {
    std::mutex mutex;
    std::vector<ContentRasterizerFactory> factories;
};

RegisteredFactories &registeredFactories() {
    static RegisteredFactories registered;
    return registered;
}

} // namespace

std::shared_ptr<ContentRasterizer> rasterizerForContent(const std::shared_ptr<ipr::LayerContent> &content) {
    if (!content) {
        return nullptr;
    }
    for (const ContentRasterizerFactory &factory : kBuiltInFactories) {
        if (factory.matches(*content)) {
            return factory.create(content);
        }
    }
    std::vector<ContentRasterizerFactory> factories;
    {
        RegisteredFactories &registered = registeredFactories();
        std::lock_guard<std::mutex> lock(registered.mutex);
        factories = registered.factories;
    }
    for (const ContentRasterizerFactory &factory : factories) {
        if (factory.matches(*content)) {
            return factory.create(content);
        }
    }
    return std::make_shared<UnsupportedContent>(*content);
}

void registerContentRasterizerFactory(ContentRasterizerFactory factory) {
    if (!factory.matches || !factory.create) {
        return;
    }
    RegisteredFactories &registered = registeredFactories();
    std::lock_guard<std::mutex> lock(registered.mutex);
    registered.factories.push_back(factory);
}

bool registeredContentRasterizerFactoriesAcceptFrozenInput() {
    RegisteredFactories &registered = registeredFactories();
    std::lock_guard<std::mutex> lock(registered.mutex);
    return std::all_of(
        registered.factories.begin(),
        registered.factories.end(),
        [](const ContentRasterizerFactory &factory) {
            return factory.frozenInput;
        }
    );
}

} // namespace ipr::vulkan
