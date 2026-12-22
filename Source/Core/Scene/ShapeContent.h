//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/LayerContent.h"
#include "Scene/ShapeLayer.h"

namespace ipr {
class ShapeContent : public LayerContent {
public:
    explicit ShapeContent(std::shared_ptr<ShapeLayer> layer) : layer_(std::move(layer)) {}
    std::shared_ptr<ShapeLayer> layer() const { return layer_.lock(); }
    Size contentSize(double scale) override;
    /// A translucent fill or stroke color is stored with 16 bits per channel so it is not quantized
    /// to 8 bits prior to blending; opaque colors are exact in 8 bits.
    bool requiresHighPrecisionTexture() const override;
private:
    std::weak_ptr<ShapeLayer> layer_;
};
} // namespace ipr
