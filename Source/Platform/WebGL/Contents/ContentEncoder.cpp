//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/Contents/ContentEncoder.h"
#include <map>
#include <mutex>
#include <utility>

namespace ipr::webgl {

namespace {

struct ContentEncoders {
    std::mutex mutex;
    std::map<std::pair<Device *, std::string>, std::shared_ptr<const ContentEncoder>> encoders;
};

ContentEncoders &contentEncoders() {
    static ContentEncoders *encoders = new ContentEncoders();
    return *encoders;
}

} // namespace

void registerContentEncoder(Device &device, std::string identifier, ContentEncoder encoder) {
    if (!encoder.encode) {
        return;
    }
    auto &registry = contentEncoders();
    std::lock_guard lock(registry.mutex);
    registry.encoders[{&device, std::move(identifier)}] = std::make_shared<const ContentEncoder>(std::move(encoder));
}

void unregisterContentEncoder(Device &device, const std::string &identifier) {
    auto &registry = contentEncoders();
    std::lock_guard lock(registry.mutex);
    registry.encoders.erase({&device, identifier});
}

void unregisterContentEncoders(Device &device) {
    auto &registry = contentEncoders();
    std::lock_guard lock(registry.mutex);
    for (auto it = registry.encoders.begin(); it != registry.encoders.end();) {
        if (it->first.first == &device) {
            it = registry.encoders.erase(it);
        } else {
            ++it;
        }
    }
}

std::shared_ptr<const ContentEncoder> contentEncoder(Device &device, const std::string &identifier) {
    auto &registry = contentEncoders();
    std::lock_guard lock(registry.mutex);
    const auto found = registry.encoders.find({&device, identifier});
    return found != registry.encoders.end() ? found->second : nullptr;
}

} // namespace ipr::webgl
