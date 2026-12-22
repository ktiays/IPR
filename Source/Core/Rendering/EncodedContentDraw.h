//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SurfaceRegistry.h"
#include "Scene/ColorMatrix.h"
#include "Scene/EncodedContent.h"
#include <cstdint>
#include <memory>
#include <optional>

namespace ipr::rendering {


/// The render task of one encoded content: what the backend's draw operation writes and what its encoder
/// is handed. The task clears `target` and stores it.
struct EncodedContentDraw {
    /// The content (a render copy on a render thread), kept for the frame.
    std::shared_ptr<const EncodedContent> content;
    /// A pooled surface of at least `width` × `height` texels of `format`; the encoder draws into its
    /// `width` × `height` texels at the origin.
    SurfaceRef target;
    uint32_t width = 0;
    uint32_t height = 0;
    PixelFormat format = PixelFormat::Invalid;
    /// The block the encoder draws with, and its revision.
    std::shared_ptr<const EncodedContentParameters> parameters;
    uint64_t parametersRevision = 0;
};

std::optional<ColorMatrix> encodedContentColorMatrix(const EncodedContent &content);

} // namespace ipr::rendering
