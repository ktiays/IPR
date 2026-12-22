//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Contents/ContentEncoder.h"
#include <map>
#include <mutex>
#include <utility>

namespace ipr::metal {

namespace {

/// The registrations, by device and identifier. A device is kept by its registrations.
struct ContentEncoders {
    std::mutex mutex;
    std::map<std::pair<const void *, std::string>, std::shared_ptr<const ContentEncoder>> encoders;
    std::map<const void *, id<MTLDevice>> devices;
};

ContentEncoders &contentEncoders() {
    static ContentEncoders *encoders = new ContentEncoders();
    return *encoders;
}

} // namespace

void registerContentEncoder(id<MTLDevice> device, std::string identifier, ContentEncoder encoder) {
    if (!device || !encoder.encode) {
        return;
    }
    auto &registry = contentEncoders();
    std::lock_guard lock(registry.mutex);
    const void *key = (__bridge const void *)device;
    registry.devices[key] = device;
    registry.encoders[{key, std::move(identifier)}] = std::make_shared<const ContentEncoder>(std::move(encoder));
}

void unregisterContentEncoder(id<MTLDevice> device, const std::string &identifier) {
    if (!device) {
        return;
    }
    auto &registry = contentEncoders();
    std::lock_guard lock(registry.mutex);
    const void *key = (__bridge const void *)device;
    registry.encoders.erase({key, identifier});
    for (const auto &entry : registry.encoders) {
        if (entry.first.first == key) {
            return;
        }
    }
    registry.devices.erase(key);
}

std::shared_ptr<const ContentEncoder> contentEncoder(id<MTLDevice> device, const std::string &identifier) {
    if (!device) {
        return nullptr;
    }
    auto &registry = contentEncoders();
    std::lock_guard lock(registry.mutex);
    const auto found = registry.encoders.find({(__bridge const void *)device, identifier});
    return found != registry.encoders.end() ? found->second : nullptr;
}

} // namespace ipr::metal
