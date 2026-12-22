//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/BackdropLuma.h"
#include "WebGL/Filters/BlurPassEncoder.h"
#include "WebGL/ShaderSources.h"
#include "WebGL/Texture.h"
#include <algorithm>
#include <cmath>

namespace ipr::webgl {

namespace {

constexpr uint32_t kSourceUnit = 0;
constexpr uint32_t kParameterBinding = 0;
constexpr uint32_t kBlock = 8;

struct BackdropLumaUniforms {
    std::array<int32_t, 2> origin{};
    std::array<int32_t, 2> bounds{};
};
static_assert(sizeof(BackdropLumaUniforms) == 16, "std140's layout of BackdropLumaUniforms");

ProgramCache::Builder lumaBuilder() {
    return []() {
        ProgramDescription description;
        description.label = "backdrop luma";
        description.vertex = shaderSource(false, {}, {kCommonShader, kBackdropLumaShader});
        description.fragment = shaderSource(true, {}, {kCommonShader, kBackdropLumaShader});
        description.samplers = {{"source", kSourceUnit}};
        description.blocks = {{"BackdropLumaUniforms", kParameterBinding}};
        return description;
    };
}

/// Rec. 709 luminance of the summed colour over the summed alpha; negative when alpha is not positive.
float luminance(const float *sums) {
    const float alpha = sums[3];
    if (alpha <= 0.0f || !std::isfinite(alpha)) {
        return -1.0f;
    }
    const double weighted =
        0.2126 * static_cast<double>(sums[0]) +
        0.7152 * static_cast<double>(sums[1]) +
        0.0722 * static_cast<double>(sums[2]);
    return static_cast<float>(weighted / static_cast<double>(alpha));
}

} // namespace

BackdropLumaPrograms::BackdropLumaPrograms(Device &device) : device_(device) {}

BackdropLumaPrograms::~BackdropLumaPrograms() {
    discardPending();
    for (GLuint buffer : *buffers_) {
        glDeleteBuffers(1, &buffer);
    }
    buffers_->clear();
}

Program *BackdropLumaPrograms::program() {
    return programs_.program(0, lumaBuilder());
}

void BackdropLumaPrograms::prepareAsync(ProgramPreparation &preparation) {
    programs_.prepare(0, lumaBuilder(), preparation.pending());
}

void BackdropLumaPrograms::record(
    FrameEncoder &encoder,
    UploadArena &uploads,
    BackdropLumaSurfaces &surfaces,
    const rendering::SurfaceRef &surface,
    const rendering::PixelBounds &region,
    std::function<void(float)> completion
) {
    const Texture *sourceTexture = texture(surface);
    if (!sourceTexture || region.width <= 0 || region.height <= 0 || !completion) {
        return;
    }
    if (!device_.capabilities().renderableFloat32()) {
        if (!reportedMissingFloat_) {
            reportedMissingFloat_ = true;
            IPR_REPORT_ERROR("WebGL", "backdrop luminance is not measured: the context cannot render into RGBA32F");
        }
        return;
    }
    Program *reduce = program();
    if (!reduce) {
        return;
    }
    const int32_t originX = std::max<int32_t>(region.x, 0);
    const int32_t originY = std::max<int32_t>(region.y, 0);
    const int32_t boundsX = std::min<int32_t>(std::max<int32_t>(region.x + region.width, 0), static_cast<int32_t>(sourceTexture->width()));
    const int32_t boundsY = std::min<int32_t>(std::max<int32_t>(region.y + region.height, 0), static_cast<int32_t>(sourceTexture->height()));
    if (boundsX <= originX || boundsY <= originY) {
        return;
    }
    const GLuint nearest = device_.nearestSampler();
    const GLuint vertexArray = device_.emptyVertexArray();
    rendering::SurfaceRef read = surface;
    std::array<int32_t, 2> origin{originX, originY};
    std::array<int32_t, 2> bounds{boundsX, boundsY};
    std::vector<rendering::SurfaceRef> acquired;
    while (true) {
        const uint32_t width = (static_cast<uint32_t>(bounds[0] - origin[0]) + kBlock - 1) / kBlock;
        const uint32_t height = (static_cast<uint32_t>(bounds[1] - origin[1]) + kBlock - 1) / kBlock;
        const rendering::SurfaceRef sums = surfaces.acquire(width, height);
        const BackdropLumaUniforms uniforms{origin, bounds};
        const UploadAllocation uniformData = uploadUniforms(uploads, device_.capabilities(), &uniforms, sizeof(uniforms));
        if (!sums || !uniformData) {
            for (const auto &level : acquired) {
                surfaces.release(level);
            }
            if (sums) {
                surfaces.release(sums);
            }
            return;
        }
        acquired.push_back(sums);
        const size_t operation = encoder.beginDraw({sums, rendering::LoadAction::clear, rendering::StoreAction::store, {}, width, height});
        encoder.addDraw(operation, {read}, [reduce, read, uniformData, nearest, vertexArray, width, height](StateCache &state, const DrawTarget &) {
            state.useProgram(reduce->name());
            state.setBlend(BlendState::disabled());
            state.setViewport(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
            state.setScissor(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
            texture(read)->bindForSampling(kSourceUnit);
            state.bindSampler(kSourceUnit, nearest);
            state.bindUniformBuffer(kParameterBinding, uniformData.buffer, static_cast<GLintptr>(uniformData.offset),
                static_cast<GLsizeiptr>(uniformData.size));
            state.bindVertexArray(vertexArray);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        });
        encoder.endDraw(operation);
        read = sums;
        origin = {0, 0};
        bounds = {static_cast<int32_t>(width), static_cast<int32_t>(height)};
        if (width == 1 && height == 1) {
            break;
        }
    }
    auto readback = std::make_shared<Readback>();
    readback->completion = std::move(completion);
    if (!buffers_->empty()) {
        readback->buffer = buffers_->back();
        buffers_->pop_back();
    } else {
        glGenBuffers(1, &readback->buffer);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, readback->buffer);
        // GL_STREAM_COPY rather than GL_STREAM_READ: Chromium's ReadbackBufferShadowTracker attaches
        // an unused shadow copy to *_READ buffers that WebGL 2's getBufferSubData no longer consumes,
        // discarding it with a console performance warning on every pooled reuse (Chromium issue
        // 573671133). The buffer holds a single 16-byte RGBA32F sum read asynchronously after its fence.
        glBufferData(GL_PIXEL_PACK_BUFFER, 16, nullptr, GL_STREAM_COPY);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    }
    pending_.push_back(readback);
    const rendering::SurfaceRef result = read;
    encoder.appendNativeBlit({result}, {}, [readback, result](StateCache &state) {
        texture(result)->recordRead();
        state.bindReadFramebuffer(texture(result)->framebuffer(0));
        glBindBuffer(GL_PIXEL_PACK_BUFFER, readback->buffer);
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, nullptr);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        readback->fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    });
    for (const auto &level : acquired) {
        surfaces.release(level);
    }
}

void BackdropLumaPrograms::submitPending() {
    std::vector<std::shared_ptr<Readback>> submitted;
    submitted.swap(pending_);
    for (auto &readback : submitted) {
        if (!readback->fence) {
            buffers_->push_back(readback->buffer);
            continue;
        }
        ++*inFlight_;
        auto inFlight = inFlight_;
        auto buffers = buffers_;
        device_.addPendingWork([readback, inFlight, buffers]() {
            // WebGL resolves a fence no earlier than a later task; a zero timeout never blocks.
            const GLenum status = glClientWaitSync(readback->fence, 0, 0);
            if (status == GL_TIMEOUT_EXPIRED) {
                return false;
            }
            glDeleteSync(readback->fence);
            readback->fence = nullptr;
            --*inFlight;
            float sums[4] = {0, 0, 0, 0};
            float luma = -1.0f;
            if (status != GL_WAIT_FAILED) {
                glBindBuffer(GL_PIXEL_PACK_BUFFER, readback->buffer);
                glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, sizeof(sums), sums);
                glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
                luma = luminance(sums);
            }
            buffers->push_back(readback->buffer);
            if (readback->completion) {
                readback->completion(luma);
            }
            return true;
        });
    }
}

void BackdropLumaPrograms::discardPending() {
    for (auto &readback : pending_) {
        if (readback->fence) {
            glDeleteSync(readback->fence);
            readback->fence = nullptr;
        }
        buffers_->push_back(readback->buffer);
    }
    pending_.clear();
}

} // namespace ipr::webgl
