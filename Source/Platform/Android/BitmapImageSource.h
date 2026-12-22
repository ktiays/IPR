//
//  Created by ktiays on 2026/10/3.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/ImageContent.h"
#include "Diagnostics/Diagnostics.h"
#include <jni.h>

namespace ipr::android {

/// Copies a software sRGB ARGB_8888/RGB_565 or colorless ALPHA_8 Bitmap into an immutable Core image source.
/// Call on a thread attached to the JVM, with no concurrent mutation or recycling of the Bitmap.
/// No Java reference or pixel lock survives the call; the resulting source can render on any thread.
/// ALPHA_8 becomes black with its stored alpha. Straight RGB alpha is premultiplied during capture. Unsupported formats/color spaces fail explicitly.
/// Pending Java exceptions remain pending. The caller owns the gate for repeated input failures.
std::shared_ptr<const ImageSource> copyBitmapImageSource(JNIEnv *environment, jobject bitmap, DiagnosticGate &gate);

} // namespace ipr::android
