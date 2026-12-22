//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Metal/Contents/ContentRasterizer.h"
#include "Scene/ImageContent.h"

namespace ipr::metal {
class ImageContent : public ContentRasterizer {
public:
    explicit ImageContent(ipr::ImageContent &content) : content_(content) {}
    ipr::LayerContent &model() const override { return content_; }
    bool rendersRegions() const override { return content_.rasterizesRegions(); }
    RasterStaging rasterStaging() const override { return RasterStaging::upload; }
    bool rasterize(const StagingTarget &target, const std::optional<ipr::Rect> &region, RenderContext &context) override;
    id<MTLTexture> standaloneTexture(CGSize targetPixelSize, RenderContext &context) override;
    void releaseTransientResources() override;
    void discardUnrenderedTextures() override;
    uint64_t retainedTextureBytes() const override;
    bool rendersOpaque() const override { return opaque_; }
    std::optional<RasterInputs> rasterInputs() const override { return RasterInputs{content_.revision()}; }
private:
    CGSize pixelSize() const;
    /// Makes the image's bitmap once, with whether every pixel of it has alpha 255.
    bool makeNativeBitmap(size_t width, size_t height);
    /// Writes the target's BGRA8 pixels into its region of the CPU-writable staging texture.
    static bool upload(const std::vector<uint8_t> &pixels, const StagingTarget &target);
    ipr::ImageContent &content_;
    std::vector<std::pair<id<MTLDevice>, id<MTLTexture>>> mipmappedTextures_;
    std::vector<uint8_t> nativeBitmap_;
    /// Every pixel of `nativeBitmap_` has alpha 255 and the source can be opaque.
    bool nativeBitmapOpaque_ = false;
    /// Whether the last whole-image rasterization had alpha 255 in every pixel; a region
    /// rasterization clears it.
    bool opaque_ = false;
};
} // namespace ipr::metal
