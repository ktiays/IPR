//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Support/TestSupport.h"
#include "WebGPU/Device.h"
#include "WebGPU/Readback.h"
#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>

namespace iprtest {

/// Calls `processEvents` until `finished` holds. The backend never blocks (its main target is the
/// browser's event loop); a native test process stands in for that loop here.
template <typename ProcessEvents, typename Finished>
void processEventsUntil(ProcessEvents processEvents, Finished finished) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!finished()) {
        processEvents();
        if (std::chrono::steady_clock::now() > deadline) {
            throw std::runtime_error("a WebGPU operation did not complete within 10 seconds");
        }
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
}

/// One device for every case of a test process. A machine without a WebGPU adapter fails the case
/// that asks for it: these tests run on the GPU.
inline ipr::webgpu::Device &sharedDevice() {
    static std::unique_ptr<ipr::webgpu::Device> device = [] {
        std::unique_ptr<ipr::webgpu::Device> result;
        bool finished = false;
        auto request = ipr::webgpu::DeviceRequest::start([&](std::unique_ptr<ipr::webgpu::Device> created) {
            result = std::move(created);
            finished = true;
        });
        if (request) {
            processEventsUntil([&] { request->processEvents(); }, [&] { return finished; });
        }
        return result;
    }();
    if (!device) {
        throw std::runtime_error("no WebGPU device");
    }
    return *device;
}

/// Fails the case if the device reported an error since `baseline`.
inline void requireNoDeviceErrors(uint64_t baseline) {
    require(sharedDevice().errorCount() == baseline, "the WebGPU device reported an error");
}

/// Waits for every submission so far.
inline bool waitForSubmittedWork(ipr::webgpu::Device &device) {
    bool finished = false;
    bool succeeded = false;
    device.onSubmittedWorkDone([&](bool done) {
        succeeded = done;
        finished = true;
    });
    processEventsUntil([&] { device.processEvents(); }, [&] { return finished; });
    return succeeded;
}

/// Reads back `level` of `texture`, waiting for the map.
inline std::optional<ipr::webgpu::TextureContents> readTexture(
    ipr::webgpu::Device &device,
    const ipr::webgpu::Texture &texture,
    uint32_t level = 0
) {
    std::optional<ipr::webgpu::TextureContents> result;
    bool finished = false;
    ipr::webgpu::readTexture(device, texture, level, [&](std::optional<ipr::webgpu::TextureContents> contents) {
        result = std::move(contents);
        finished = true;
    });
    processEventsUntil([&] { device.processEvents(); }, [&] { return finished; });
    return result;
}

} // namespace iprtest
