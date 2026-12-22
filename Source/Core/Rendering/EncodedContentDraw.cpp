//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/EncodedContentDraw.h"

namespace ipr::rendering {

std::optional<ColorMatrix> encodedContentColorMatrix(const EncodedContent &content) {
    if (content.pixelFormat() == PixelFormat::RG16Float) {
        ColorMatrix matrix;
        matrix.m11 = 1;
        matrix.m21 = 1;
        matrix.m22 = 0;
        matrix.m31 = 1;
        matrix.m33 = 0;
        matrix.m42 = 1;
        matrix.m44 = 0;
        return matrix;
    }
    if (content.isOpaque()) {
        ColorMatrix matrix;
        matrix.m44 = 0;
        matrix.m45 = 1;
        return matrix;
    }
    return std::nullopt;
}

} // namespace ipr::rendering
