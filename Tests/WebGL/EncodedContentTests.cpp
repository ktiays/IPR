//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/WebGLTestSupport.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/EncodedContent.h"
#include "Scene/MeshTransform.h"
#include "WebGL/Contents/ContentEncoder.h"
#include "WebGL/LayerRenderer.h"
#include <array>
#include <cstring>
#include <memory>
#include <vector>

using namespace ipr;
using namespace ipr::webgl;
using iprtest::nearRGBA;
using iprtest::QuietDiagnostics;
using iprtest::requireNoDeviceErrors;
using iprtest::sharedDevicePtr;

namespace {

const char *const kClientVertexShader = R"(#version 300 es
precision highp float;
void main() {
    vec2 corner = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
)";

const char *const kClientFragmentShader = R"(#version 300 es
precision highp float;
layout(std140) uniform ColorBlock {
    vec4 color;
} blockData;
layout(location = 0) out vec4 fragColor;
void main() {
    fragColor = blockData.color;
}
)";

struct ClientColorEncoder {
    GLuint program = 0;
    GLuint vao = 0;
    GLuint dummyTexture = 0;

    ClientColorEncoder() {
        const GLuint vs = glCreateShader(GL_VERTEX_SHADER);
        glShaderSource(vs, 1, &kClientVertexShader, nullptr);
        glCompileShader(vs);
        const GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(fs, 1, &kClientFragmentShader, nullptr);
        glCompileShader(fs);
        program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glLinkProgram(program);
        glDeleteShader(vs);
        glDeleteShader(fs);
        const GLuint blockIndex = glGetUniformBlockIndex(program, "ColorBlock");
        if (blockIndex != GL_INVALID_INDEX) {
            glUniformBlockBinding(program, blockIndex, 3);
        }
        glGenVertexArrays(1, &vao);
        glGenTextures(1, &dummyTexture);
        glBindTexture(GL_TEXTURE_2D, dummyTexture);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1);
        sharedDevicePtr()->state().invalidate();
    }

    ~ClientColorEncoder() {
        if (dummyTexture) {
            glDeleteTextures(1, &dummyTexture);
        }
        if (vao) {
            glDeleteVertexArrays(1, &vao);
        }
        if (program) {
            glDeleteProgram(program);
        }
    }

    void encode(const ContentEncoderArguments &arguments) const {
        if (!arguments.parameterBuffer || arguments.parameterSize < 16) {
            return;
        }
        // Deliberately mutate raw GL state (program, VAO, blend, active texture unit, color mask, scissor)
        // outside StateCache to verify IPRWebGL's post-callback cache invalidation and restoration.
        glUseProgram(program);
        glBindVertexArray(vao);
        glDisable(GL_BLEND);
        glBindBufferRange(
            GL_UNIFORM_BUFFER,
            3,
            arguments.parameterBuffer,
            static_cast<GLintptr>(arguments.parameterOffset),
            static_cast<GLsizeiptr>(arguments.parameterSize)
        );
        glDrawArrays(GL_TRIANGLES, 0, 3);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, dummyTexture);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ZERO, GL_ZERO);
        glColorMask(GL_TRUE, GL_FALSE, GL_FALSE, GL_TRUE);
        glDisable(GL_SCISSOR_TEST);
    }
};

std::vector<uint8_t> colorBlock(std::array<float, 4> color) {
    std::vector<uint8_t> bytes(sizeof(color));
    std::memcpy(bytes.data(), color.data(), sizeof(color));
    return bytes;
}

struct EncodedFixture {
    std::shared_ptr<Device> device = sharedDevicePtr();
    std::shared_ptr<TextureOutput> output = std::make_shared<TextureOutput>(*device, 32, 32);
    webgl::LayerRenderer renderer{device};
    std::shared_ptr<Layer> root = std::make_shared<Layer>();

    EncodedFixture() {
        static std::shared_ptr<ClientColorEncoder> client = std::make_shared<ClientColorEncoder>();
        ContentEncoder registration;
        registration.encode = [held = client](const ContentEncoderArguments &arguments) {
            held->encode(arguments);
        };
        registerContentEncoder(*device, "color", std::move(registration));

        root->setFrame(Rect(0, 0, 32, 32));
        renderer.setRenderScale(1);
        renderer.setLayer(root);
        renderer.setOutput(output);
    }

    TextureContents render() {
        CHECK(renderer.renderIfNeeded());
        auto contents = readTexture(*device, *output->texture());
        CHECK(contents.has_value());
        return std::move(*contents);
    }
};

void testEncodedContentSharesEncoderAndIsolatesGLStateMutations() {
    EncodedFixture fixture;
    const uint64_t baseline = fixture.device->errorCount();
    fixture.root->setBackgroundColor({1, 1, 1, 1});

    // Two encoded contents sharing the same "color" encoder in one frame keep distinct UBO slices.
    auto leftContent = std::make_shared<ipr::EncodedContent>("color");
    leftContent->setPixelSize(Size{12, 12});
    leftContent->setParameters(colorBlock({1.0f, 0.0f, 0.0f, 1.0f}));
    auto left = std::make_shared<Layer>();
    left->setFrame(Rect(2, 2, 12, 12));
    left->setContent(leftContent);
    fixture.root->addSublayer(left);

    auto rightContent = std::make_shared<ipr::EncodedContent>("color");
    rightContent->setPixelSize(Size{12, 12});
    rightContent->setParameters(colorBlock({0.0f, 0.5f, 1.0f, 1.0f}));
    auto right = std::make_shared<Layer>();
    right->setFrame(Rect(18, 2, 12, 12));
    right->setContent(rightContent);
    auto tint = std::make_shared<ColorMatrixFilter>();
    ColorMatrix matrix;
    matrix.m22 = 2.0f;
    tint->setColorMatrix(matrix);
    right->setFilters({tint});
    fixture.root->addSublayer(right);

    // Subsequent ordinary IPR layer verifies client's mutated blend/colorMask/VAO did not leak.
    auto bottom = std::make_shared<Layer>();
    bottom->setFrame(Rect(2, 18, 28, 12));
    bottom->setBackgroundColor({0.0f, 1.0f, 0.0f, 0.5f});
    fixture.root->addSublayer(bottom);

    const TextureContents first = fixture.render();
    CHECK(nearRGBA(first, 8, 8, {255, 0, 0, 255}));
    CHECK(nearRGBA(first, 24, 8, {0, 255, 255, 255}));
    // Half green over white: (128, 255, 128, 255).
    CHECK(nearRGBA(first, 16, 24, {128, 255, 128, 255}));

    // Updating parameter block updates the next frame.
    leftContent->setParameters(colorBlock({0.0f, 0.0f, 1.0f, 1.0f}));
    const TextureContents second = fixture.render();
    CHECK(nearRGBA(second, 8, 8, {0, 0, 255, 255}));

    requireNoDeviceErrors(baseline);
}

void testEncodedContentTenBitAndUnregisteredEncoder() {
    EncodedFixture fixture;
    const uint64_t baseline = fixture.device->errorCount();
    fixture.root->setBackgroundColor({0, 0, 0, 1});

    auto tenBitContent = std::make_shared<ipr::EncodedContent>("color");
    tenBitContent->setPixelSize(Size{16, 16});
    tenBitContent->setPixelFormat(PixelFormat::RGB10A2Unorm);
    tenBitContent->setParameters(colorBlock({0.25f, 0.75f, 1.0f, 1.0f}));
    auto tenBitLayer = std::make_shared<Layer>();
    tenBitLayer->setFrame(Rect(0, 0, 16, 16));
    tenBitLayer->setContent(tenBitContent);
    fixture.root->addSublayer(tenBitLayer);

    auto missingContent = std::make_shared<ipr::EncodedContent>("missing_encoder");
    missingContent->setPixelSize(Size{16, 16});
    auto missingLayer = std::make_shared<Layer>();
    missingLayer->setFrame(Rect(16, 0, 16, 16));
    missingLayer->setContent(missingContent);
    fixture.root->addSublayer(missingLayer);

    TextureContents out;
    {
        QuietDiagnostics quiet;
        out = fixture.render();
    }
    CHECK(nearRGBA(out, 8, 8, {64, 191, 255, 255}, 3));
    // Missing encoder draws the magenta/black error checkerboard rather than raising GL errors.
    const uint8_t *errPx = out.texel(16, 0);
    CHECK_EQUAL(errPx[3], 255);

    requireNoDeviceErrors(baseline);
}

} // namespace

namespace iprtest {

void registerEncodedContentTests(std::vector<NamedSuiteCase> &cases) {
    cases.push_back({"EncodedContent", "EncodedContentSharesEncoderAndIsolatesGLStateMutations", testEncodedContentSharesEncoderAndIsolatesGLStateMutations});
    cases.push_back({"EncodedContent", "EncodedContentTenBitAndUnregisteredEncoder", testEncodedContentTenBitAndUnregisteredEncoder});
}

} // namespace iprtest
