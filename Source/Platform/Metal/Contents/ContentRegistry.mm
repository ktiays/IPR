//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Contents/ContentRegistry.h"
#include "Metal/Contents/ShapeContent.h"
#include "Metal/Contents/ImageContent.h"
#include "Metal/Contents/EncodedContent.h"
#include "Metal/FrozenInput.h"
#include <algorithm>
#include <mutex>
#include <vector>
#include "Scene/LayerOutput.h"

namespace ipr::metal {

namespace {

class UnsupportedContent : public ContentRasterizer {
public:
    explicit UnsupportedContent(ipr::LayerContent &content) : content_(content) {
        IPR_REPORT_ERROR("Renderer", "content has no Metal implementation; content not drawn");
        content_.setPreparationState(ipr::RenderState::Failed);
    }
    ipr::LayerContent &model() const override { return content_; }
    bool render(id<MTLTexture>, CGRect, RenderContext &) override { return false; }
private:
    ipr::LayerContent &content_;
};

template <typename Model, typename Rasterizer>
std::shared_ptr<ContentRasterizer> createRasterizer(const std::shared_ptr<ipr::LayerContent> &content) {
    return std::make_shared<Rasterizer>(static_cast<Model &>(*content));
}

/// Adding a built-in content: its Core header, one row here, and its Objective-C wrapper.
const ContentRasterizerFactory builtInFactories[] = {
    // Output references are scheduled resources; they never occupy an atlas slot.
    {matchesContent<ipr::LayerOutputContent>, [](const std::shared_ptr<ipr::LayerContent> &) -> std::shared_ptr<ContentRasterizer> { return nullptr; }},
    {matchesContent<ipr::ImageContent>, createRasterizer<ipr::ImageContent, ImageContent>},
    {matchesContent<ipr::ShapeContent>, createRasterizer<ipr::ShapeContent, ShapeContent>},
    // Drawn by a client encoder from the render copy's parameter block (`ContentEncoder`).
    {matchesContent<ipr::EncodedContent>, createRasterizer<ipr::EncodedContent, EncodedContent>},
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
    for (const auto &factory : builtInFactories) {
        if (factory.matches(*content)) {
            return factory.create(content);
        }
    }
    auto &registered = registeredFactories();
    std::vector<ContentRasterizerFactory> factories;
    {
        std::lock_guard lock(registered.mutex);
        factories = registered.factories;
    }
    const bool frozenOnly = requiresFrozenInput();
    for (const auto &factory : factories) {
        if (factory.matches(*content) && (factory.frozenInput || !frozenOnly)) {
            return factory.create(content);
        }
    }
    return std::make_shared<UnsupportedContent>(*content);
}

void registerContentRasterizerFactory(ContentRasterizerFactory factory) {
    checkFactoryRegistration(factory.frozenInput, "content rasterizer");
    auto &registered = registeredFactories();
    std::lock_guard lock(registered.mutex);
    registered.factories.push_back(factory);
}

bool registeredContentRasterizerFactoriesAcceptFrozenInput() {
    auto &registered = registeredFactories();
    std::lock_guard lock(registered.mutex);
    return std::all_of(registered.factories.begin(), registered.factories.end(), [](const auto &factory) {
        return factory.frozenInput;
    });
}

} // namespace ipr::metal
