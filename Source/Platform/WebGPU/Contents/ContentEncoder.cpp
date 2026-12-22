//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/Contents/ContentEncoder.h"
#include <map>
#include <mutex>
#include <utility>

namespace ipr::webgpu {

namespace {

/// The registrations, by device and identifier. The registry does not keep a device alive: a renderer
/// looks encoders up by its own device, which it keeps.
struct ContentEncoders {
    std::mutex mutex;
    std::map<std::pair<WGPUDevice, std::string>, std::shared_ptr<const ContentEncoder>> encoders;
};

ContentEncoders &contentEncoders() {
    static ContentEncoders *encoders = new ContentEncoders();
    return *encoders;
}

} // namespace

void registerContentEncoder(WGPUDevice device, std::string identifier, ContentEncoder encoder) {
    if (!device || !encoder.encode) {
        return;
    }
    auto &registry = contentEncoders();
    std::lock_guard lock(registry.mutex);
    registry.encoders[{device, std::move(identifier)}] = std::make_shared<const ContentEncoder>(std::move(encoder));
}

void unregisterContentEncoder(WGPUDevice device, const std::string &identifier) {
    auto &registry = contentEncoders();
    std::lock_guard lock(registry.mutex);
    registry.encoders.erase({device, identifier});
}

std::shared_ptr<const ContentEncoder> contentEncoder(WGPUDevice device, const std::string &identifier) {
    if (!device) {
        return nullptr;
    }
    auto &registry = contentEncoders();
    std::lock_guard lock(registry.mutex);
    const auto found = registry.encoders.find({device, identifier});
    return found != registry.encoders.end() ? found->second : nullptr;
}

} // namespace ipr::webgpu
