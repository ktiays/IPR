//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/SDF/SDFFieldPass.h"
#include "WebGL/SDF/SDFUniforms.h"
#include "WebGL/ShaderSources.h"
#include "WebGL/Texture.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <type_traits>
#include <variant>

namespace ipr::webgl {

using rendering::SurfaceRef;

namespace {

constexpr uint32_t kFieldUnit = 0;
constexpr uint32_t kParameterBinding = 0;
constexpr uint64_t kEffectKey = 10;

template <typename Data>
std::vector<uint8_t> bytesOf(const Data &data) {
    const auto *begin = reinterpret_cast<const uint8_t *>(&data);
    return std::vector<uint8_t>(begin, begin + sizeof(data));
}

ProgramCache::Builder elementBuilder(uint32_t fragment) {
    return [fragment]() {
        std::string variant = "IPR_SDF_ELEMENT_WRITE";
        if (fragment == 1) {
            variant = "IPR_SDF_ELEMENT_UNION";
        } else if (fragment == 2) {
            variant = "IPR_SDF_ELEMENT_SUBTRACTION";
        }
        ProgramDescription description;
        description.label = "SDF element " + variant;
        description.vertex = shaderSource(false, {"IPR_SDF_ELEMENT", variant}, {kCommonShader, kSDFElementShader, kSDFEffectShader, kSDFFieldShader});
        description.fragment = shaderSource(true, {"IPR_SDF_ELEMENT", variant}, {kCommonShader, kSDFElementShader, kSDFEffectShader, kSDFFieldShader});
        description.samplers = {{"destination", kFieldUnit}};
        description.blocks = {{"SDFElementUniforms", kParameterBinding}};
        return description;
    };
}

ProgramCache::Builder effectBuilder(uint32_t kind) {
    return [kind]() {
        const std::string kindDefine = "IPR_SDF_EFFECT_KIND " + std::to_string(kind);
        ProgramDescription description;
        description.label = "SDF effect " + std::to_string(kind);
        description.vertex = shaderSource(false, {kindDefine}, {kCommonShader, kSDFElementShader, kSDFEffectShader, kSDFFieldShader});
        description.fragment = shaderSource(true, {kindDefine}, {kCommonShader, kSDFElementShader, kSDFEffectShader, kSDFFieldShader});
        description.samplers = {{"surface", kFieldUnit}};
        description.blocks = {{"SDFEffectParameters", kParameterBinding}};
        return description;
    };
}

} // namespace

std::vector<SDFEffectOperationData> sdfEffectOperations(const rendering::SDFEffectDraws &draws) {
    std::vector<SDFEffectOperationData> operations;
    operations.reserve(draws.operations.size());
    for (const auto &operation : draws.operations) {
        operations.push_back(std::visit(
            [&](const auto &values) -> SDFEffectOperationData {
                using Values = std::decay_t<decltype(values)>;
                if constexpr (std::is_same_v<Values, rendering::SDFGlassDisplacementDraw>) {
                    return {0, bytesOf(sdfGlassDisplacementData(draws.field, values))};
                } else if constexpr (std::is_same_v<Values, rendering::SDFKeyFillHighlightDraw>) {
                    return {1, bytesOf(sdfKeyFillHighlightData(draws.field, values))};
                } else if constexpr (std::is_same_v<Values, rendering::SDFDiffuseKeyFillHighlightDraw>) {
                    return {2, bytesOf(sdfDiffuseKeyFillHighlightData(draws.field, values))};
                } else {
                    return {3, bytesOf(sdfVisualizationData(draws.field, values))};
                }
            },
            operation
        ));
    }
    return operations;
}

SDFFieldPrograms::SDFFieldPrograms(Device &device) : device_(device) {
    glGenVertexArrays(1, &vertexArray_);
    device_.state().bindVertexArray(vertexArray_);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    device_.state().bindVertexArray(0);
}

SDFFieldPrograms::~SDFFieldPrograms() {
    if (vertexArray_) {
        if (StateCache *state = StateCache::current()) {
            state->forgetVertexArray(vertexArray_);
        }
        glDeleteVertexArrays(1, &vertexArray_);
    }
}

Program *SDFFieldPrograms::elementProgram(ElementFragment fragment) {
    const uint32_t index = static_cast<uint32_t>(fragment);
    return programs_.program(index, elementBuilder(index));
}

Program *SDFFieldPrograms::effectProgram(uint32_t kind) {
    if (kind >= 4) {
        return nullptr;
    }
    return programs_.program(kEffectKey + kind, effectBuilder(kind));
}

void SDFFieldPrograms::prepareAsync(ProgramPreparation &preparation) {
    for (uint32_t fragment = 0; fragment < 3; ++fragment) {
        programs_.prepare(fragment, elementBuilder(fragment), preparation.pending());
    }
    for (uint32_t kind = 0; kind < 4; ++kind) {
        programs_.prepare(kEffectKey + kind, effectBuilder(kind), preparation.pending());
    }
}

bool SDFFieldPrograms::drawField(BlurContext &context, const rendering::SDFFieldDraw &draw, const SurfaceRef &target, std::string &failure) {
    const Texture *targetTexture = texture(target);
    if (!targetTexture) {
        failure = "the field surface is missing";
        return false;
    }
    if (!isRenderable(targetTexture->format(), context.capabilities)) {
        failure = "the context cannot render into the field's float16 surface";
        return false;
    }
    const uint32_t scissorWidth = std::min(draw.scissorWidth, targetTexture->width());
    const uint32_t scissorHeight = std::min(draw.scissorHeight, targetTexture->height());
    rendering::SDFFieldDraw clampedDraw = draw;
    clampedDraw.scissorWidth = scissorWidth;
    clampedDraw.scissorHeight = scissorHeight;
    const std::vector<rendering::SDFFieldPassBatch> batches = rendering::sdfFieldPassBatches(clampedDraw);

    std::vector<bool> elementReads(draw.elements.size(), false);
    for (const rendering::SDFFieldPassBatch &batch : batches) {
        for (const rendering::SDFFieldElementStep &step : batch.steps) {
            elementReads[step.elementIndex] = step.readsCopy;
        }
    }

    // Each element's two draws: its corner function over `vertices`, the box function over `boxVertices`.
    struct ElementDraw {
        Program *program = nullptr;
        bool reads = false;
        std::array<uint32_t, 2> counts{};
        std::array<UploadAllocation, 2> vertices;
        std::array<UploadAllocation, 2> uniforms;
    };
    std::vector<ElementDraw> draws;
    draws.reserve(draw.elements.size());
    for (size_t index = 0; index < draw.elements.size(); ++index) {
        const rendering::SDFElementDraw &element = draw.elements[index];
        ElementDraw item;
        const bool readsCopy = elementReads[index];
        const ElementFragment kind = !readsCopy                                               ? ElementFragment::write
            : element.blendMode == rendering::SDFElementBlend::Subtraction                    ? ElementFragment::subtractionTexture
                                                                                              : ElementFragment::unionTexture;
        item.program = elementProgram(kind);
        item.reads = readsCopy;
        if (!item.program) {
            failure = "an SDF element program is missing";
            return false;
        }
        for (size_t box = 0; box < 2; ++box) {
            const auto &vertices = box ? element.boxVertices : element.vertices;
            if (vertices.empty()) {
                continue;
            }
            const SDFElementData uniforms = sdfElementData(element, box != 0);
            const size_t vertexBytes = vertices.size() * sizeof(rendering::SDFElementVertex);
            item.vertices[box] = context.uploads.allocate(vertexBytes, 4);
            item.uniforms[box] = uploadUniforms(context.uploads, context.capabilities, &uniforms, sizeof(uniforms));
            if (!item.vertices[box] || !item.uniforms[box]) {
                failure = "upload memory is exhausted";
                return false;
            }
            std::memcpy(item.vertices[box].bytes, vertices.data(), vertexBytes);
            item.counts[box] = static_cast<uint32_t>(vertices.size());
        }
        draws.push_back(std::move(item));
    }

    FrameEncoder &encoder = context.encoder;
    const GLuint vertexArray = vertexArray_;
    const GLuint nearest = context.device.nearestSampler();
    const auto openPass = [&](rendering::LoadAction load) {
        return encoder.beginDraw({target, load, rendering::StoreAction::store, {0, 0, 0, 0}});
    };
    const auto encodeElement = [&](size_t operation, ElementDraw &item, const SurfaceRef &copy) {
        for (size_t box = 0; box < 2; ++box) {
            if (item.counts[box] == 0) {
                continue;
            }
            Program *program = item.program;
            const UploadAllocation vertices = item.vertices[box];
            const UploadAllocation uniforms = item.uniforms[box];
            const uint32_t count = item.counts[box];
            const SurfaceRef read = item.reads ? copy : nullptr;
            encoder.addDraw(operation, {copy}, [program, vertices, uniforms, count, read, vertexArray, nearest, scissorWidth, scissorHeight](
                StateCache &state,
                const DrawTarget &
            ) {
                state.setScissor(0, 0, static_cast<GLsizei>(scissorWidth), static_cast<GLsizei>(scissorHeight));
                state.useProgram(program->name());
                state.setBlend(BlendState::disabled());
                if (Texture *copyTexture = texture(read)) {
                    copyTexture->bindForSampling(kFieldUnit);
                    state.bindSampler(kFieldUnit, nearest);
                }
                state.bindUniformBuffer(kParameterBinding, uniforms.buffer, static_cast<GLintptr>(uniforms.offset),
                    static_cast<GLsizeiptr>(uniforms.size));
                state.bindVertexArray(vertexArray);
                state.bindArrayBuffer(vertices.buffer);
                constexpr GLsizei stride = sizeof(rendering::SDFElementVertex);
                glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(static_cast<uintptr_t>(vertices.offset)));
                glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride,
                    reinterpret_cast<const void *>(static_cast<uintptr_t>(vertices.offset + offsetof(rendering::SDFElementVertex, coordinate))));
                glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(count));
            });
        }
    };
    SurfaceRef copy;
    for (size_t batchIndex = 0; batchIndex < batches.size(); ++batchIndex) {
        const rendering::SDFFieldPassBatch &batch = batches[batchIndex];
        if (batchIndex > 0 && batch.needsCopy && scissorWidth > 0 && scissorHeight > 0 && !batch.copyRects.empty()) {
            if (!copy) {
                copy = context.acquire(scissorWidth, scissorHeight, TextureFormat::RGBA16Float, TextureUsage::RenderTarget | TextureUsage::ShaderRead);
                if (!copy) {
                    failure = "the field's copy could not be allocated";
                    return false;
                }
            }
            std::vector<rendering::BlitStep> blitSteps;
            blitSteps.reserve(batch.copyRects.size());
            for (const rendering::PixelBounds &rect : batch.copyRects) {
                blitSteps.push_back(rendering::BlitStep::copy(
                    target,
                    static_cast<uint32_t>(rect.x),
                    static_cast<uint32_t>(rect.y),
                    static_cast<uint32_t>(rect.width),
                    static_cast<uint32_t>(rect.height),
                    copy,
                    static_cast<uint32_t>(rect.x),
                    static_cast<uint32_t>(rect.y)
                ));
            }
            encoder.appendBlit(std::move(blitSteps));
        }
        const size_t operation = openPass(batchIndex == 0 ? rendering::LoadAction::clear : rendering::LoadAction::load);
        if (scissorWidth > 0 && scissorHeight > 0) {
            for (const rendering::SDFFieldElementStep &step : batch.steps) {
                ElementDraw &item = draws[step.elementIndex];
                encodeElement(operation, item, item.reads ? copy : nullptr);
            }
        }
        encoder.endDraw(operation);
    }
    if (copy) {
        context.release(copy);
    }
    return true;
}

SurfaceRef SDFFieldPrograms::drawEffect(
    BlurContext &context,
    const rendering::SDFEffectDraws &draws,
    const rendering::RenderContent &field,
    const std::array<uint32_t, 4> &scissor,
    size_t width,
    size_t height,
    GLuint placeholder,
    std::string &failure
) {
    const TextureFormat format = textureFormat(draws.format, context.capabilities);
    if (format == TextureFormat::Undefined || width == 0 || height == 0 || !isRenderable(format, context.capabilities)) {
        failure = "the effect's format or size is invalid";
        return nullptr;
    }
    if (draws.blends && !supportsBlending(format, context.capabilities)) {
        failure = "the effect's format cannot blend";
        return nullptr;
    }
    struct EffectDraw {
        Program *program = nullptr;
        UploadAllocation uniforms;
    };
    std::vector<EffectDraw> encoded;
    for (const SDFEffectOperationData &operation : sdfEffectOperations(draws)) {
        EffectDraw item;
        item.program = effectProgram(operation.kind);
        if (!item.program) {
            failure = "an SDF effect program is missing";
            return nullptr;
        }
        item.uniforms = uploadUniforms(context.uploads, context.capabilities, operation.uniforms.data(), operation.uniforms.size());
        if (!item.uniforms) {
            failure = "upload memory is exhausted";
            return nullptr;
        }
        encoded.push_back(item);
    }
    const SurfaceRef output = context.acquire(width, height, format, TextureUsage::RenderTarget | TextureUsage::ShaderRead);
    if (!output) {
        failure = "the effect's surface could not be allocated";
        return nullptr;
    }
    // The scissor, within the output.
    const uint32_t x = std::min<uint32_t>(scissor[0], static_cast<uint32_t>(width));
    const uint32_t y = std::min<uint32_t>(scissor[1], static_cast<uint32_t>(height));
    const uint32_t w = std::min<uint32_t>(scissor[2], static_cast<uint32_t>(width) - x);
    const uint32_t h = std::min<uint32_t>(scissor[3], static_cast<uint32_t>(height) - y);
    // Premultiplied source-over for the key-fill highlight's second draw over its first.
    const BlendState blend = draws.blends ? BlendState::factors(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA)
                                          : BlendState::disabled();
    const SurfaceRef fieldSurface = field.surface;
    const GLuint nearest = context.device.nearestSampler();
    const GLuint vertexArray = context.device.emptyVertexArray();
    const size_t operation = context.encoder.beginDraw({output, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 0, 0, 0}});
    if (w > 0 && h > 0) {
        for (const EffectDraw &item : encoded) {
            context.encoder.addDraw(operation, {field.surface}, [item, x, y, w, h, blend, fieldSurface, placeholder, nearest, vertexArray](
                StateCache &state,
                const DrawTarget &
            ) {
                state.setScissor(static_cast<GLint>(x), static_cast<GLint>(y), static_cast<GLsizei>(w), static_cast<GLsizei>(h));
                state.useProgram(item.program->name());
                state.setBlend(blend);
                if (Texture *fieldTexture = texture(fieldSurface)) {
                    fieldTexture->bindForSampling(kFieldUnit);
                } else {
                    state.bindTexture(kFieldUnit, placeholder);
                }
                state.bindSampler(kFieldUnit, nearest);
                state.bindUniformBuffer(kParameterBinding, item.uniforms.buffer, static_cast<GLintptr>(item.uniforms.offset),
                    static_cast<GLsizeiptr>(item.uniforms.size));
                state.bindVertexArray(vertexArray);
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            });
        }
    }
    context.encoder.endDraw(operation);
    return output;
}

} // namespace ipr::webgl
