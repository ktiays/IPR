//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/Program.h"
#include "Diagnostics/Diagnostics.h"
#include "WebGL/StateCache.h"

namespace ipr::webgl {

namespace {

constexpr const char *kCategory = "WebGL";

GLuint compileShader(GLenum stage, const std::string &source) {
    const GLuint shader = glCreateShader(stage);
    if (!shader) {
        return 0;
    }
    const char *text = source.c_str();
    const GLint length = static_cast<GLint>(source.size());
    glShaderSource(shader, 1, &text, &length);
    glCompileShader(shader);
    return shader;
}

std::string shaderLog(GLuint shader) {
    GLint length = 0;
    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
    if (length <= 1) {
        return "";
    }
    std::string log(static_cast<size_t>(length), '\0');
    glGetShaderInfoLog(shader, length, nullptr, log.data());
    log.resize(log.find('\0') == std::string::npos ? log.size() : log.find('\0'));
    return log;
}

std::string programLog(GLuint program) {
    GLint length = 0;
    glGetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
    if (length <= 1) {
        return "";
    }
    std::string log(static_cast<size_t>(length), '\0');
    glGetProgramInfoLog(program, length, nullptr, log.data());
    log.resize(log.find('\0') == std::string::npos ? log.size() : log.find('\0'));
    return log;
}

} // namespace

std::string shaderSource(bool fragment, std::initializer_list<std::string_view> defines, std::initializer_list<const char *> parts) {
    std::string source = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n";
    source += fragment ? "#define IPR_FRAGMENT 1\n" : "#define IPR_VERTEX 1\n";
    for (const std::string_view define : defines) {
        source += "#define ";
        source += define;
        source += '\n';
    }
    for (const char *part : parts) {
        source += part;
        source += '\n';
    }
    return source;
}

std::shared_ptr<Program> Program::create(const ProgramDescription &description) {
    std::shared_ptr<Program> program(new Program());
    program->description_ = description;
    program->vertex_ = compileShader(GL_VERTEX_SHADER, description.vertex);
    program->fragment_ = compileShader(GL_FRAGMENT_SHADER, description.fragment);
    program->program_ = glCreateProgram();
    if (!program->vertex_ || !program->fragment_ || !program->program_) {
        program->finished_ = true;
        IPR_REPORT_ERROR(kCategory, "could not create the shaders of ", description.label);
        return program;
    }
    glAttachShader(program->program_, program->vertex_);
    glAttachShader(program->program_, program->fragment_);
    glLinkProgram(program->program_);
    return program;
}

Program::~Program() {
    if (program_) {
        if (StateCache *state = StateCache::current()) {
            state->forgetProgram(program_);
        }
        glDeleteProgram(program_);
    }
    if (vertex_) {
        glDeleteShader(vertex_);
    }
    if (fragment_) {
        glDeleteShader(fragment_);
    }
}

bool Program::isComplete(const DeviceCapabilities &capabilities) const {
    if (finished_ || !capabilities.parallelShaderCompile || !program_) {
        return true;
    }
    GLint complete = GL_FALSE;
    glGetProgramiv(program_, GL_COMPLETION_STATUS_KHR, &complete);
    return complete == GL_TRUE;
}

bool Program::ready() {
    if (finished_) {
        return valid_;
    }
    finished_ = true;
    GLint linked = GL_FALSE;
    glGetProgramiv(program_, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE) {
        IPR_REPORT_ERROR(kCategory, "the program ", description_.label, " did not link: ", programLog(program_), " vertex: ",
            shaderLog(vertex_), " fragment: ", shaderLog(fragment_));
        return false;
    }
    // The shaders are kept by the program; their objects are not needed any more.
    glDetachShader(program_, vertex_);
    glDetachShader(program_, fragment_);
    glDeleteShader(vertex_);
    glDeleteShader(fragment_);
    vertex_ = 0;
    fragment_ = 0;
    StateCache *state = StateCache::current();
    if (state) {
        state->useProgram(program_);
    } else {
        glUseProgram(program_);
    }
    for (const ProgramBinding &sampler : description_.samplers) {
        const GLint location = glGetUniformLocation(program_, sampler.name);
        if (location >= 0) {
            glUniform1i(location, static_cast<GLint>(sampler.index));
        }
    }
    for (const ProgramBinding &block : description_.blocks) {
        const GLuint index = glGetUniformBlockIndex(program_, block.name);
        if (index != GL_INVALID_INDEX) {
            glUniformBlockBinding(program_, index, block.index);
        }
    }
    valid_ = true;
    return true;
}

GLint Program::uniformLocation(const char *name) {
    const auto found = locations_.find(name);
    if (found != locations_.end()) {
        return found->second;
    }
    const GLint location = glGetUniformLocation(program_, name);
    locations_.emplace(name, location);
    return location;
}

Program *ProgramCache::program(uint64_t key, const Builder &build) {
    auto found = programs_.find(key);
    if (found == programs_.end()) {
        found = programs_.emplace(key, Program::create(build())).first;
    }
    Program *program = found->second.get();
    return program && program->ready() ? program : nullptr;
}

void ProgramCache::prepare(uint64_t key, const Builder &build, std::vector<std::shared_ptr<Program>> &pending) {
    if (programs_.contains(key)) {
        return;
    }
    auto created = Program::create(build());
    programs_.emplace(key, created);
    pending.push_back(std::move(created));
}

ProgramPreparation::ProgramPreparation(Device &device, std::shared_ptr<const bool> alive) : device_(device), alive_(std::move(alive)) {}

void ProgramPreparation::finish(Completion completion) {
    auto programs = std::make_shared<std::vector<std::shared_ptr<Program>>>(std::move(pending_));
    pending_.clear();
    const bool failed = failed_;
    Device *device = &device_;
    std::shared_ptr<const bool> alive = alive_;
    device_.addPendingWork([programs, failed, device, alive, completion = std::move(completion)]() {
        if (alive && !*alive) {
            return true;
        }
        // Without the extension one program links per turn, so the page keeps its frame rate.
        const bool parallel = device->capabilities().parallelShaderCompile;
        bool succeeded = !failed;
        size_t finishedThisTurn = 0;
        for (const auto &program : *programs) {
            if (!program->isComplete(device->capabilities())) {
                return false;
            }
        }
        for (const auto &program : *programs) {
            if (program->isFinished()) {
                succeeded = program->ready() && succeeded;
                continue;
            }
            if (!parallel && finishedThisTurn > 0) {
                return false;
            }
            succeeded = program->ready() && succeeded;
            ++finishedThisTurn;
        }
        if (completion) {
            completion(succeeded);
        }
        return true;
    });
}

} // namespace ipr::webgl
