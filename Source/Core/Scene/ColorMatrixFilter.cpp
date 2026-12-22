//
//  Created by ktiays on 2026/9/22.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/ColorMatrixFilter.h"

namespace ipr {
bool ColorMatrixFilter::setColorMatrix(ColorMatrix value) {
    return value.isFinite() && assign(colorMatrix_, value);
}
} // namespace ipr
