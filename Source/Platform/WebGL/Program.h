//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "WebGL/Device.h"
#include "WebGL/GL.h"
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ipr::webgl {

/// One sampler uniform's texture unit, or one uniform block's binding point.
struct ProgramBinding {
    const char *name = nullptr;
    uint32_t index = 0;
};

/// What a program is made from: GLSL ES 3.00 sources without their `#version` line, and the units and
/// binding points of its samplers and uniform blocks (GLSL ES 3.00 has no `layout(binding)`).
struct ProgramDescription {
    std::string label;
    std::string vertex;
    std::string fragment;
    std::vector<ProgramBinding> samplers;
    std::vector<ProgramBinding> blocks;
};

/// The source of one stage: the version and precision header, `defines` (each `NAME` or `NAME VALUE`),
/// then `parts` in order. Variants that WGSL selects with override constants are `#define`s here.
std::string shaderSource(bool fragment, std::initializer_list<std::string_view> defines, std::initializer_list<const char *> parts);

/// A linked GL program. Compilation and linking start when it is created and are not waited for: a
/// context with `KHR_parallel_shader_compile` finishes them in the background, and `isComplete` asks
/// without blocking. The first use (`ready`) waits for the result, reports a failure with the logs, and
/// binds the program's sampler units and block binding points.
class Program {
public:
    static std::shared_ptr<Program> create(const ProgramDescription &description);
    ~Program();
    Program(const Program &) = delete;
    Program &operator=(const Program &) = delete;

    /// Whether linking has finished, without waiting (true without the extension).
    bool isComplete(const DeviceCapabilities &capabilities) const;
    /// Waits for linking; whether the program can draw.
    bool ready();
    /// Whether `ready` has run.
    bool isFinished() const { return finished_; }
    GLuint name() const { return program_; }
    const std::string &label() const { return description_.label; }
    /// The location of a plain uniform, -1 when the program has none of that name.
    GLint uniformLocation(const char *name);

private:
    Program() = default;

    ProgramDescription description_;
    GLuint program_ = 0;
    GLuint vertex_ = 0;
    GLuint fragment_ = 0;
    bool finished_ = false;
    bool valid_ = false;
    std::unordered_map<std::string, GLint> locations_;
};

/// Programs of one family, keyed by variant: made on first use, or ahead of it (`prepare`).
class ProgramCache {
public:
    using Builder = std::function<ProgramDescription()>;

    /// The ready program of `key`, built by `build` on first use; null when it cannot link (reported once).
    Program *program(uint64_t key, const Builder &build);
    /// Starts building `key` without waiting, adding it to `pending` when it was not built yet.
    void prepare(uint64_t key, const Builder &build, std::vector<std::shared_ptr<Program>> &pending);
    void clear() { programs_.clear(); }

private:
    std::unordered_map<uint64_t, std::shared_ptr<Program>> programs_;
};

/// Programs started ahead of the first frame (`LayerRenderer::prepareAsync`): `finish` calls its completion
/// from `Device::processEvents` once every program has linked, so links run in the background where the
/// context has `KHR_parallel_shader_compile`, and spread over frames where it has not.
class ProgramPreparation {
public:
    using Completion = std::function<void(bool succeeded)>;

    explicit ProgramPreparation(Device &device, std::shared_ptr<const bool> alive = nullptr);

    std::vector<std::shared_ptr<Program>> &pending() { return pending_; }
    void noteFailure() { failed_ = true; }
    /// Queues the completion; returns at once.
    void finish(Completion completion);

private:
    Device &device_;
    std::shared_ptr<const bool> alive_;
    std::vector<std::shared_ptr<Program>> pending_;
    bool failed_ = false;
};

} // namespace ipr::webgl
