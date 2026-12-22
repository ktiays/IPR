//
//  Created by ktiays on 2026/10/3.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Android/Diagnostics.h"
#include "Diagnostics/Diagnostics.h"
#include <android/log.h>

namespace ipr::android {

void installDiagnosticSink() {
    setDiagnosticSink([](const Diagnostic &diagnostic) {
        const int priority = diagnostic.level == DiagnosticLevel::Error ? ANDROID_LOG_ERROR :
            diagnostic.level == DiagnosticLevel::Misuse ? ANDROID_LOG_WARN : ANDROID_LOG_DEBUG;
        const auto message = diagnostics::message(diagnostic.category, ": ", diagnostic.message);
        __android_log_write(priority, "IPR", message.c_str());
    });
}

} // namespace ipr::android
