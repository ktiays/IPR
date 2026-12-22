//
//  Created by ktiays on 2026/10/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/ImageContent.h"

namespace ipr::example {

/// An application-defined subtype must use a registered executor, even when its base is built in.
class ExternalImageContent final : public ImageContent {
public:
    using ImageContent::ImageContent;

    std::shared_ptr<LayerContent> makeCopy() const override {
        return std::make_shared<ExternalImageContent>(*this);
    }

    void copyParameters(const LayerContent &source) override {
        *this = static_cast<const ExternalImageContent &>(source);
    }
};

void registerExternalImageContentFactory();
size_t externalImageRasterizerCount();

} // namespace ipr::example
