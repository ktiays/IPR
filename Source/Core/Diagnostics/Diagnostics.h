//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <charconv>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>

namespace ipr {

enum class DiagnosticLevel : uint8_t {
    /// A recoverable failure: a resource could not be created or an input is unsupported.
    /// Reported in every build.
    Error,
    /// Programmer misuse of the scene graph. Compiled out unless IPR_DEBUG is defined.
    Misuse,
    /// Per-frame tracing. Compiled out unless IPR_DEBUG is defined.
    Trace,
};

struct Diagnostic {
    DiagnosticLevel level;
    /// A stable category such as "Renderer" or "BlurFilter"; platform sinks map it to a log category.
    const char *category;
    std::string_view message;
};

using DiagnosticSink = std::function<void(const Diagnostic &)>;

/// Replaces the process-wide sink. A null sink restores the default, which writes to stderr.
void setDiagnosticSink(DiagnosticSink sink);
DiagnosticSink diagnosticSink();
void reportDiagnostic(DiagnosticLevel level, const char *category, std::string_view message);
/// Writes one line of an opt-in trace switch (`IPR_ATLAS_TRACE`, `IPR_GROUP_TRACE`, `IPR_CAPTURE`,
/// `IPR_SCENE_VERIFY`) to standard error, unchanged and in every configuration, for the scripts that
/// parse those lines. Diagnostics go through `reportDiagnostic`.
void writeTraceLine(std::string_view line);
/// Reports a failed assertion at the misuse level and aborts.
[[noreturn]] void failAssertion(const char *condition, const char *message, const char *file, int line);

/// Installs a sink for its lifetime and restores the previous one afterwards (tests).
class ScopedDiagnosticSink {
public:
    explicit ScopedDiagnosticSink(DiagnosticSink sink) : previous_(diagnosticSink()) {
        setDiagnosticSink(std::move(sink));
    }
    ~ScopedDiagnosticSink() {
        setDiagnosticSink(std::move(previous_));
    }
    ScopedDiagnosticSink(const ScopedDiagnosticSink &) = delete;
    ScopedDiagnosticSink &operator=(const ScopedDiagnosticSink &) = delete;
private:
    DiagnosticSink previous_;
};

namespace diagnostics {

inline void append(std::string &target, std::string_view value) {
    target.append(value);
}
inline void append(std::string &target, const char *value) {
    target.append(value ? value : "(null)");
}
inline void append(std::string &target, const std::string &value) {
    target.append(value);
}
inline void append(std::string &target, bool value) {
    target.append(value ? "true" : "false");
}
inline void append(std::string &target, const void *value) {
    char buffer[2 + sizeof(void *) * 2 + 1];
    const auto result = std::to_chars(buffer + 2, buffer + sizeof(buffer), reinterpret_cast<uintptr_t>(value), 16);
    buffer[0] = '0';
    buffer[1] = 'x';
    target.append(buffer, result.ptr);
}
template <typename T>
    requires std::is_arithmetic_v<T> && (!std::is_same_v<T, bool>)
inline void append(std::string &target, T value) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    target.append(buffer, result.ptr);
}

/// Concatenates every part into one message: no format string, no variadic arguments.
template <typename... Parts>
std::string message(const Parts &...parts) {
    std::string result;
    (append(result, parts), ...);
    return result;
}

} // namespace diagnostics

/// Suppresses a message while it repeats; one per reporting object.
class DiagnosticGate {
public:
    void report(DiagnosticLevel level, const char *category, std::string message) {
        if (reported_ && lastMessage_ == message) {
            return;
        }
        reported_ = true;
        lastMessage_ = std::move(message);
        reportDiagnostic(level, category, lastMessage_);
    }
    /// Re-arms the gate once the condition has cleared.
    void reset() {
        reported_ = false;
        lastMessage_.clear();
    }
private:
    bool reported_ = false;
    std::string lastMessage_;
};

/// Reports each flag at most once per subject until it is reset or the subject is forgotten.
template <typename Subject, typename Hash = std::hash<Subject>>
class ReportedOnce {
public:
    /// Returns true the first time `flag` is reported for `subject`.
    bool shouldReport(const Subject &subject, unsigned flag) {
        unsigned &reported = reported_[subject];
        if (reported & flag) {
            return false;
        }
        reported |= flag;
        return true;
    }
    void reset(const Subject &subject, unsigned flag) {
        const auto found = reported_.find(subject);
        if (found != reported_.end()) {
            found->second &= ~flag;
        }
    }
    void forget(const Subject &subject) {
        reported_.erase(subject);
    }
private:
    std::unordered_map<Subject, unsigned, Hash> reported_;
};

} // namespace ipr

#define IPR_REPORT_ERROR(category, ...) \
    ::ipr::reportDiagnostic(::ipr::DiagnosticLevel::Error, category, ::ipr::diagnostics::message(__VA_ARGS__))

#if defined(IPR_DEBUG)
    #define IPR_REPORT_MISUSE(category, ...) \
        ::ipr::reportDiagnostic(::ipr::DiagnosticLevel::Misuse, category, ::ipr::diagnostics::message(__VA_ARGS__))
    #define IPR_TRACE(category, ...) \
        ::ipr::reportDiagnostic(::ipr::DiagnosticLevel::Trace, category, ::ipr::diagnostics::message(__VA_ARGS__))
    #define IPR_ASSERT(condition, message) \
        do { \
            if (!(condition)) { \
                ::ipr::failAssertion(#condition, message, __FILE__, __LINE__); \
            } \
        } while (0)
#else
    #define IPR_REPORT_MISUSE(category, ...) ((void)0)
    #define IPR_TRACE(category, ...) ((void)0)
    #define IPR_ASSERT(condition, message) ((void)0)
#endif
