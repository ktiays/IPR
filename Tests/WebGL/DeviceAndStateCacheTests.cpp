//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/WebGLTestSupport.h"
#include "Path/Path.h"
#include "Path/PathSegmentCache.h"
#include "Rendering/HalfPrecision.h"
#include "WebGL/PathField.h"
#include "WebGL/PixelFormat.h"
#include "WebGL/StateCache.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

using namespace ipr;
using namespace ipr::webgl;
using iprtest::requireNoDeviceErrors;
using iprtest::sharedDevice;

namespace {

void testDeviceCapabilitiesAndContextLimits() {
    Device &device = sharedDevice();
    const uint64_t baseline = device.errorCount();
    const DeviceCapabilities &caps = device.capabilities();
    CHECK_FALSE(device.isLost());
    CHECK_FALSE(device.adapterDescription().empty());
    CHECK_GREATER_EQUAL(caps.maxTextureDimension2D, 2048u);
    CHECK_GREATER_EQUAL(caps.maxUniformBlockSize, 16384u);
    CHECK_GREATER_EQUAL(caps.maxCombinedTextureImageUnits, kTextureUnitCount);
    CHECK_GREATER_EQUAL(caps.maxVertexAttributes, 14u);
    CHECK(caps.renderableFloat16());
    CHECK_FALSE(caps.supportsImageBlocks());
    CHECK_FALSE(caps.supportsProgrammableBlending());
    CHECK_FALSE(caps.supportsCornerMaskAttachment());
    CHECK(device.emptyVertexArray() != 0u);
    CHECK(device.nearestSampler() != 0u);
    requireNoDeviceErrors(baseline);
}

void testStateCacheSuppressesRedundantCallsAndInvalidates() {
    Device &device = sharedDevice();
    const uint64_t baseline = device.errorCount();
    StateCache &state = device.state();

    const GLuint vao = device.emptyVertexArray();
    const GLuint sampler = device.nearestSampler();
    state.invalidate();
    const uint64_t before = state.suppressedCalls();

    state.bindVertexArray(vao);
    const uint64_t afterFirstVAO = state.suppressedCalls();
    state.bindVertexArray(vao);
    CHECK_EQUAL(state.suppressedCalls(), afterFirstVAO + 1);

    state.bindSampler(0, sampler);
    const uint64_t afterFirstSampler = state.suppressedCalls();
    state.bindSampler(0, sampler);
    CHECK_EQUAL(state.suppressedCalls(), afterFirstSampler + 1);

    state.setViewport(0, 0, 64, 64);
    const uint64_t afterFirstViewport = state.suppressedCalls();
    state.setViewport(0, 0, 64, 64);
    CHECK_EQUAL(state.suppressedCalls(), afterFirstViewport + 1);

    state.setScissorTest(true);
    state.setScissor(4, 8, 32, 16);
    const uint64_t afterFirstScissor = state.suppressedCalls();
    state.setScissorTest(true);
    state.setScissor(4, 8, 32, 16);
    CHECK_EQUAL(state.suppressedCalls(), afterFirstScissor + 2);

    const BlendState blend = BlendState::factors(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    state.setBlend(blend);
    const uint64_t afterFirstBlend = state.suppressedCalls();
    state.setBlend(blend);
    CHECK_EQUAL(state.suppressedCalls(), afterFirstBlend + 1);

    state.setColorMask(true, false, true, true);
    const uint64_t afterFirstMask = state.suppressedCalls();
    state.setColorMask(true, false, true, true);
    CHECK_EQUAL(state.suppressedCalls(), afterFirstMask + 1);

    // After invalidate, the next call must re-issue to GL rather than being suppressed, including blend
    // factors even if an unblended draw runs between invalidate() and the next blended draw.
    glBlendFunc(GL_ZERO, GL_ZERO);
    state.invalidate();
    const uint64_t afterInvalidate = state.suppressedCalls();
    state.bindVertexArray(vao);
    state.setColorMask(true, true, true, true);
    state.setBlend(BlendState::disabled());
    state.setBlend(blend);
    CHECK_EQUAL(state.suppressedCalls(), afterInvalidate);
    GLint srcRGB = 0;
    glGetIntegerv(GL_BLEND_SRC_RGB, &srcRGB);
    CHECK_EQUAL(srcRGB, GL_ONE);
    CHECK_GREATER(afterInvalidate, before);

    requireNoDeviceErrors(baseline);
}

void testBGRA8SwizzleMatchesScalarAcrossAllLengths() {
    for (const size_t count : {size_t{0}, size_t{1}, size_t{3}, size_t{4}, size_t{7}, size_t{16}, size_t{35}}) {
        std::vector<uint8_t> source(count * 4);
        for (size_t i = 0; i < count; ++i) {
            source[i * 4 + 0] = static_cast<uint8_t>((i * 17 + 3) & 0xff);
            source[i * 4 + 1] = static_cast<uint8_t>((i * 31 + 9) & 0xff);
            source[i * 4 + 2] = static_cast<uint8_t>((i * 53 + 21) & 0xff);
            source[i * 4 + 3] = static_cast<uint8_t>((i * 71 + 200) & 0xff);
        }
        std::vector<uint8_t> actual(count * 4, 0);
        swizzleBGRA8(source.data(), actual.data(), count);
        for (size_t i = 0; i < count; ++i) {
            CHECK_EQUAL(actual[i * 4 + 0], source[i * 4 + 2]);
            CHECK_EQUAL(actual[i * 4 + 1], source[i * 4 + 1]);
            CHECK_EQUAL(actual[i * 4 + 2], source[i * 4 + 0]);
            CHECK_EQUAL(actual[i * 4 + 3], source[i * 4 + 3]);
        }
    }
}

void testPathFieldRasterizerProducesExactCoverageInRGBA8AndFloat16() {
    Path outer = Path::rectangle(Rect(4, 4, 40, 40));
    path::TopologyRequest request;
    request.fill = true;
    request.fillRule = path::FillRule::NonZero;
    request.unionSet = false;
    request.separateSets = true;
    const auto topology = path::prepareTopology(outer.data(), 1.0, request, {});
    CHECK(topology != nullptr && topology->ok);

    path::PathSegmentCache<> cache;
    const auto entry = cache.entryForTopology(topology, {0, 0}, false);
    CHECK_FALSE(entry->diagnostic.has_value());

    PathFieldParameters params;
    params.width = 48;
    params.height = 48;
    params.fillColor = {0.25f, 0.5f, 0.75f, 1.0f};

    std::vector<uint8_t> rgba8;
    CHECK(rasterizePathField(entry->segments.segments, params, TextureFormat::RGBA8, rgba8));
    CHECK_EQUAL(rgba8.size(), size_t{48 * 48 * 4});

    const auto pixel8 = [&](uint32_t x, uint32_t y) -> std::array<uint8_t, 4> {
        const size_t offset = (static_cast<size_t>(y) * 48 + x) * 4;
        return {rgba8[offset], rgba8[offset + 1], rgba8[offset + 2], rgba8[offset + 3]};
    };
    CHECK(pixel8(1, 1) == (std::array<uint8_t, 4>{0, 0, 0, 0}));
    // Crosses multiple 16x16 tiles seamlessly.
    CHECK(pixel8(10, 10) == (std::array<uint8_t, 4>{64, 128, 191, 255}));
    CHECK(pixel8(24, 24) == (std::array<uint8_t, 4>{64, 128, 191, 255}));
    CHECK(pixel8(38, 38) == (std::array<uint8_t, 4>{64, 128, 191, 255}));
    CHECK(pixel8(46, 46) == (std::array<uint8_t, 4>{0, 0, 0, 0}));

    std::vector<uint8_t> rgba16f;
    CHECK(rasterizePathField(entry->segments.segments, params, TextureFormat::RGBA16Float, rgba16f));
    CHECK_EQUAL(rgba16f.size(), size_t{48 * 48 * 8});
    uint16_t centerHalf[4] = {};
    std::memcpy(centerHalf, rgba16f.data() + (size_t{24} * 48 + 24) * 8, 8);
    CHECK_NEAR(rendering::halfValue(centerHalf[0]), 0.25f, 1e-3f);
    CHECK_NEAR(rendering::halfValue(centerHalf[1]), 0.50f, 1e-3f);
    CHECK_NEAR(rendering::halfValue(centerHalf[2]), 0.75f, 1e-3f);
    CHECK_NEAR(rendering::halfValue(centerHalf[3]), 1.00f, 1e-3f);
}

} // namespace

namespace iprtest {

void registerDeviceAndStateCacheTests(std::vector<NamedSuiteCase> &cases) {
    cases.push_back({"DeviceAndStateCache", "DeviceCapabilitiesAndContextLimits", testDeviceCapabilitiesAndContextLimits});
    cases.push_back({"DeviceAndStateCache", "StateCacheSuppressesRedundantCallsAndInvalidates", testStateCacheSuppressesRedundantCallsAndInvalidates});
    cases.push_back({"DeviceAndStateCache", "BGRA8SwizzleMatchesScalarAcrossAllLengths", testBGRA8SwizzleMatchesScalarAcrossAllLengths});
    cases.push_back({"DeviceAndStateCache", "PathFieldRasterizerProducesExactCoverageInRGBA8AndFloat16", testPathFieldRasterizerProducesExactCoverageInRGBA8AndFloat16});
}

} // namespace iprtest
