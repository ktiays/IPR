//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/TextureDescriptor.h"
#include "Scene/LayerContent.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ipr {

/// How an encoded content's alpha channel is read where it is composited.
enum class EncodedContentAlpha : uint8_t {
    /// The encoder writes premultiplied colour and its alpha.
    Premultiplied,
    /// Every pixel is opaque: alpha is read as one.
    Opaque,
};

/// The immutable parameters an encoded content is drawn with: bytes the client lays out for its own
/// shaders. A block is never changed once made; the client replaces it.
using EncodedContentParameters = std::vector<uint8_t>;

/// Layer content whose pixels a client draws directly with the backend GPU API.
///
/// Because IPR renders in-process without a drawable queue, each frame schedules the content as a
/// render task (`rendering::EncodedContentDraw`) that clears a pooled surface of the content's pixel
/// size and format and invokes the backend encoder registered for `encoder()` with the immutable
/// parameter block; the surface is then composited like any standalone content surface.
///
/// The parameter block is the content's only per-frame input. A renderer on another thread reads the
/// block from the committed render copy (`makeCopy`), never client state, so an encoder must draw
/// only from the block and its own resources. Replacing the block reports a content change and
/// damages what the layer draws.
class EncodedContent final : public LayerContent {
public:
    /// Content drawn by the encoder registered as `encoder`.
    explicit EncodedContent(std::string encoder);

    /// The identifier of the encoder that draws the content (`ContentEncoder` registrations).
    const std::string &encoder() const { return encoder_; }

    PixelFormat pixelFormat() const { return pixelFormat_; }
    /// False, and nothing changes, for a format `pixelFormat` does not list.
    bool setPixelFormat(PixelFormat format);

    EncodedContentAlpha alpha() const { return alpha_; }
    void setAlpha(EncodedContentAlpha alpha);

    /// Whether the content is drawn opaque: alpha `Opaque`, or `RGB10A2Unorm` (treated as opaque).
    bool isOpaque() const;

    const std::optional<Size> &pixelSize() const { return pixelSize_; }
    bool setPixelSize(std::optional<Size> size);

    /// The content's pixels per point, as `ImageContent::scale`: an explicit pixel size covers
    /// `pixelSize / scale` points where the layer's gravity places the content by its size. Default 1.
    double scale() const { return scale_; }
    bool setScale(double scale);

    /// The block the next frame draws with; null until one is set.
    const std::shared_ptr<const EncodedContentParameters> &parameters() const { return parameters_; }
    /// Advances each time the block is replaced.
    uint64_t parametersRevision() const { return parametersRevision_; }
    /// Replaces the block and reports a content change.
    void setParameters(EncodedContentParameters parameters);
    void setParameters(const void *bytes, size_t size);

    /// The pixel size the content is drawn at in a layer of `boundsSize` points at `renderScale` pixels per
    /// point: the explicit size, or else `floor(bounds * renderScale)` truncated to whole pixels. Zero on
    /// an axis with no whole pixel.
    std::array<uint32_t, 2> drawnPixelSize(Size boundsSize, double renderScale) const;

    /// The content's size in pixels at `renderScale` for its layer's gravity: the explicit size at the
    /// content's scale; without one, `emptyContentSize`, because the size follows the layer's bounds
    /// (`drawnPixelSize`), which Core reads from the layer.
    Size contentSize(double renderScale) override;

    std::shared_ptr<LayerContent> makeCopy() const override { return std::make_shared<EncodedContent>(*this); }
    void copyParameters(const LayerContent &source) override { *this = static_cast<const EncodedContent &>(source); }

    EncodedContent(const EncodedContent &) = default;
    EncodedContent &operator=(const EncodedContent &) = default;

private:
    std::string encoder_;
    PixelFormat pixelFormat_ = PixelFormat::BGRA8Unorm;
    EncodedContentAlpha alpha_ = EncodedContentAlpha::Premultiplied;
    std::optional<Size> pixelSize_;
    double scale_ = 1;
    std::shared_ptr<const EncodedContentParameters> parameters_;
    uint64_t parametersRevision_ = 0;
};

} // namespace ipr
