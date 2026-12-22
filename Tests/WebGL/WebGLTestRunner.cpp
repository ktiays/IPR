//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/WebGLTestSupport.h"
#include "Scene/BackdropLayer.h"
#include "Scene/LuminanceColorMapFilter.h"
#include "Scene/ImageContent.h"
#include "WebGL/LayerRenderer.h"
#include "WebGL/RenderOutput.h"
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#include <algorithm>
#include <cmath>
#include <exception>
#include <string>

namespace iprtest {

std::shared_ptr<ipr::webgl::Device> sharedDevicePtr() {
    static std::shared_ptr<ipr::webgl::Device> instance = []() {
        emscripten_set_canvas_element_size("#canvas", 128, 128);
        auto created = ipr::webgl::Device::create("#canvas");
        require(created != nullptr, "could not create a WebGL 2 device on #canvas");
        return std::shared_ptr<ipr::webgl::Device>(std::move(created));
    }();
    instance->makeCurrent();
    return instance;
}

} // namespace iprtest

namespace {

void beginTest(const char *suite, const char *name) {
    EM_ASM(
        { window['iprBeginTest'](UTF8ToString($0), UTF8ToString($1)); },
        suite,
        name
    );
}

void recordResult(const char *suite, const char *name, bool passed, const char *message) {
    EM_ASM(
        { window['iprRecordTestResult'](UTF8ToString($0), UTF8ToString($1), $2 !== 0, UTF8ToString($3)); },
        suite,
        name,
        passed ? 1 : 0,
        message ? message : ""
    );
}

class SolidColorMap final : public ipr::ImageSource {
public:
    ipr::Size pixelSize() const override {
        return {256, 1};
    }

    bool rasterize(size_t width, size_t height, ipr::Size, std::vector<uint8_t> &pixels) const override {
        pixels.assign(width * height * 4, 180);
        for (size_t i = 3; i < pixels.size(); i += 4) {
            pixels[i] = 255;
        }
        return true;
    }
};

struct AsyncLumaProbe {
    std::shared_ptr<ipr::webgl::Device> device;
    std::shared_ptr<ipr::webgl::TextureOutput> output;
    std::unique_ptr<ipr::webgl::LayerRenderer> renderer;
    std::shared_ptr<ipr::BackdropLayer> backdrop;
    uint64_t baselineErrors = 0;
    float measuredLuma = -2.0f;
    bool lumaRequired = false;
    bool callbackInvoked = false;
    bool prepareFinished = false;
    bool prepareSucceeded = false;
    int ticks = 0;
};

AsyncLumaProbe gLumaProbe;

bool pollAsyncLuma(double, void *) {
    for (int step = 0; step < 4; ++step) {
        gLumaProbe.device->processEvents();
    }
    ++gLumaProbe.ticks;
    const bool allDone = gLumaProbe.prepareFinished && (!gLumaProbe.lumaRequired || gLumaProbe.callbackInvoked);
    if (!allDone && gLumaProbe.ticks < 240) {
        return true;
    }

    if (!gLumaProbe.prepareFinished) {
        recordResult("AsyncShaderCompile", "PrepareAsyncAllPrograms", false, "timed out waiting for prepareAsync");
    } else if (!gLumaProbe.prepareSucceeded) {
        recordResult("AsyncShaderCompile", "PrepareAsyncAllPrograms", false, "prepareAsync reported a shader link failure");
    } else {
        recordResult("AsyncShaderCompile", "PrepareAsyncAllPrograms", true, "");
    }

    if (!gLumaProbe.lumaRequired) {
        recordResult("AsyncLuma", "BackdropLumaFenceReadback", true, "");
    } else if (!gLumaProbe.callbackInvoked) {
        recordResult("AsyncLuma", "BackdropLumaFenceReadback", false, "timed out waiting for glFenceSync readback");
    } else if (std::fabs(gLumaProbe.measuredLuma - 0.7152f) > 0.03f) {
        const std::string msg = "unexpected Rec.709 luma for pure green: " + std::to_string(gLumaProbe.measuredLuma);
        recordResult("AsyncLuma", "BackdropLumaFenceReadback", false, msg.c_str());
    } else if (!gLumaProbe.device->checkErrors("after async backdrop luma readback") ||
               gLumaProbe.device->errorCount() != gLumaProbe.baselineErrors) {
        recordResult("AsyncLuma", "BackdropLumaFenceReadback", false, "GL error during async luma readback");
    } else {
        recordResult("AsyncLuma", "BackdropLumaFenceReadback", true, "");
    }
    const std::string adapter = gLumaProbe.device->adapterDescription();
    gLumaProbe = {};
    EM_ASM({ window['iprFinishTests'](UTF8ToString($0)); }, adapter.c_str());
    return false;
}

void startAsyncLumaTest() {
    auto device = iprtest::sharedDevicePtr();
    gLumaProbe.device = device;
    gLumaProbe.baselineErrors = device->errorCount();
    gLumaProbe.output = std::make_shared<ipr::webgl::TextureOutput>(*device, 64, 64);
    gLumaProbe.renderer = std::make_unique<ipr::webgl::LayerRenderer>(device);
    gLumaProbe.renderer->setRenderScale(1);
    gLumaProbe.renderer->prepareAsync(ipr::webgl::TextureFormat::RGBA8, [](bool ok) {
        gLumaProbe.prepareFinished = true;
        gLumaProbe.prepareSucceeded = ok;
    });

    gLumaProbe.lumaRequired = device->capabilities().renderableFloat32();
    if (gLumaProbe.lumaRequired) {
        auto root = std::make_shared<ipr::Layer>();
        root->setFrame(ipr::Rect(0, 0, 64, 64));
        // Pure green background: Rec. 709 luminance is 0.7152.
        root->setBackgroundColor({0.0f, 1.0f, 0.0f, 1.0f});

        gLumaProbe.backdrop = std::make_shared<ipr::BackdropLayer>();
        gLumaProbe.backdrop->setFrame(ipr::Rect(8, 8, 48, 48));
        gLumaProbe.backdrop->setTracksLuma(true);
        gLumaProbe.backdrop->setLumaChangedHandler([](double luma) {
            gLumaProbe.measuredLuma = static_cast<float>(luma);
            gLumaProbe.callbackInvoked = true;
        });
        auto colorMap = std::make_shared<ipr::LuminanceColorMapFilter>();
        colorMap->setColorMap(std::make_shared<SolidColorMap>());
        colorMap->setAmount(1.0);
        gLumaProbe.backdrop->setFilters({colorMap});
        root->addSublayer(gLumaProbe.backdrop);

        gLumaProbe.renderer->setLayer(root);
        gLumaProbe.renderer->setOutput(gLumaProbe.output);
        if (!gLumaProbe.renderer->renderIfNeeded()) {
            recordResult("AsyncLuma", "BackdropLumaFenceReadback", false, "renderIfNeeded returned false");
            EM_ASM({ window['iprFinishTests'](UTF8ToString($0)); }, device->adapterDescription().c_str());
            return;
        }
    }
    emscripten_request_animation_frame_loop(pollAsyncLuma, nullptr);
}

} // namespace

int main() {
    ipr::setDiagnosticSink([](const ipr::Diagnostic &diagnostic) {
        if (diagnostic.level == ipr::DiagnosticLevel::Trace) {
            return;
        }
        const std::string line = std::string(diagnostic.category ? diagnostic.category : "IPR") + ": " + std::string(diagnostic.message);
        EM_ASM({ window['iprLogDiagnostic'](UTF8ToString($0)); }, line.c_str());
    });

    std::vector<iprtest::NamedSuiteCase> cases;
    iprtest::registerDeviceAndStateCacheTests(cases);
    iprtest::registerTextureAndPoolTests(cases);
    iprtest::registerFrameEncoderTests(cases);
    iprtest::registerDeclarationAuditTests(cases);
    iprtest::registerRendererTests(cases);
    iprtest::registerEncodedContentTests(cases);

    for (const iprtest::NamedSuiteCase &test : cases) {
        beginTest(test.suite, test.name);
        try {
            test.run();
            recordResult(test.suite, test.name, true, "");
        } catch (const std::exception &error) {
            recordResult(test.suite, test.name, false, error.what());
        }
    }

    beginTest("AsyncLuma", "BackdropLumaFenceReadback");
    startAsyncLumaTest();
    return 0;
}
