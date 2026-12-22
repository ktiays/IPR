//
//  Created by ktiays on 2026/10/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "ExternalImageContent.h"
#include "Diagnostics/Diagnostics.h"
#include "Vulkan/Contents/ContentRegistry.h"
#include "Vulkan/PixelFormat.h"
#include <atomic>
#include <cmath>
#include <limits>
#include <mutex>
#include <typeinfo>
#include <vector>

namespace ipr::example {

namespace {

struct Statistics {
    std::atomic<size_t> living_{0};
};

Statistics &statistics() {
    static Statistics value;
    return value;
}

bool allPixelsOpaque(const std::vector<uint8_t> &pixels) {
    for (size_t index = 3; index < pixels.size(); index += 4) {
        if (pixels[index] != 255) {
            return false;
        }
    }
    return !pixels.empty();
}

class ExternalImageRasterizer final : public vulkan::ContentRasterizer {
public:
    explicit ExternalImageRasterizer(ExternalImageContent &content)
        : content_(content) {
        ++statistics().living_;
    }

    ~ExternalImageRasterizer() override {
        --statistics().living_;
    }

    LayerContent &model() const override {
        return content_;
    }

    bool rendersRegions() const override {
        return content_.rasterizesRegions();
    }

    bool rendersOpaque() const override {
        return opaque_;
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
        if (sourceSize.width <= 0 || sourceSize.height <= 0 || !makeNativeBitmap(width, height)) {
            return false;
        }
        opaque_ = nativeBitmapOpaque_;
        pixels = nativeBitmap_;
        content_.setPreparationState(RenderState::Ready);
        gate_.reset();
        return pixels.size() >= width * height * 4;
    }

    rendering::SurfaceRef standaloneSurface(Size targetPixelSize, vulkan::ContentContext &context) override {
        (void)targetPixelSize;
        refreshRevision();
        if (!content_.source()) {
            return nullptr;
        }
        if (mipmappedSurface_) {
            return mipmappedSurface_;
        }
        const Size sourceSize = content_.source()->pixelSize();
        if (!std::isfinite(sourceSize.width) || !std::isfinite(sourceSize.height) ||
            sourceSize.width < 1 || sourceSize.height < 1) {
            return fail("External image has an invalid raster extent");
        }
        const size_t width = static_cast<size_t>(std::ceil(sourceSize.width));
        const size_t height = static_cast<size_t>(std::ceil(sourceSize.height));
        if (!makeNativeBitmap(width, height)) {
            return fail("External mipmapped image rasterization failed");
        }

        const vulkan::DeviceCapabilities &capabilities = context.device.capabilities();
        const VkFormat format = vulkan::imageFormat(PixelFormat::BGRA8Unorm, capabilities);
        const VkImageUsageFlags usage = vulkan::imageUsageFlags(
            TextureUsage::ShaderRead | TextureUsage::RenderTarget,
            format,
            capabilities
        );
        if (format == VK_FORMAT_UNDEFINED || usage == 0) {
            return fail("External image format is unsupported");
        }

        vulkan::Image::Descriptor descriptor;
        descriptor.width = static_cast<uint32_t>(width);
        descriptor.height = static_cast<uint32_t>(height);
        descriptor.format = format;
        descriptor.usage = usage;
        descriptor.mipLevelCount = vulkan::mipLevelCountForSize(descriptor.width, descriptor.height);
        auto mipImage = vulkan::Image::create(context.device, descriptor);
        if (!mipImage) {
            return fail("External mipmapped image allocation failed");
        }
        if (context.frameMetrics) {
            ++context.frameMetrics->textureAllocations;
        }

        rendering::SurfaceRef surface = context.surfaces.surface(mipImage);
        if (!surface) {
            return fail("External mipmapped surface registration failed");
        }

        const uint8_t *uploadData = nativeBitmap_.data();
        std::vector<uint8_t> swapped;
        if (format == VK_FORMAT_R8G8B8A8_UNORM) {
            swapped = nativeBitmap_;
            vulkan::swapBGRA8AndRGBA8(swapped);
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
            return fail("External mipmapped image staging failed");
        }

        const rendering::AttributionScope attribution(
            &context.encoder.frameRecorder(),
            RenderPassReason::content,
            nullptr
        );
        vulkan::StagingUploads::recordCopies(context.encoder, {std::move(*staged)});
        if (descriptor.mipLevelCount > 1) {
            context.encoder.appendBlit({rendering::BlitStep::generateMipmaps(surface)});
        }

        opaque_ = nativeBitmapOpaque_;
        content_.setPreparationState(RenderState::Ready);
        gate_.reset();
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
    rendering::SurfaceRef fail(const char *message) {
        content_.setPreparationState(RenderState::Failed);
        gate_.report(DiagnosticLevel::Error, "ExternalImageContent", message);
        return nullptr;
    }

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

    ExternalImageContent &content_;
    uint64_t revision_ = std::numeric_limits<uint64_t>::max();
    std::vector<uint8_t> nativeBitmap_;
    size_t nativeBitmapWidth_ = 0;
    size_t nativeBitmapHeight_ = 0;
    bool nativeBitmapOpaque_ = false;
    bool opaque_ = false;
    std::shared_ptr<vulkan::Image> mipmappedImage_;
    rendering::SurfaceRef mipmappedSurface_;
    DiagnosticGate gate_;
};

bool matchesExternalImage(const LayerContent &model) {
    return typeid(model) == typeid(ExternalImageContent);
}

std::shared_ptr<vulkan::ContentRasterizer> createExternalImage(const std::shared_ptr<LayerContent> &model) {
    return std::make_shared<ExternalImageRasterizer>(static_cast<ExternalImageContent &>(*model));
}

} // namespace

void registerExternalImageContentFactory() {
    static std::once_flag once;
    std::call_once(once, [] {
        vulkan::registerContentRasterizerFactory({matchesExternalImage, createExternalImage, true});
    });
}

size_t externalImageRasterizerCount() {
    return statistics().living_.load();
}

} // namespace ipr::example
