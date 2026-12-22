//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

// The OpenGL ES 3.0 API WebGL 2 exposes (Emscripten's `<GLES3/gl3.h>`), and the extension enumerants
// the backend uses that the core header does not declare.
#include <GLES3/gl3.h>
#ifdef __EMSCRIPTEN__
#include <webgl/webgl2.h>
#endif

#ifndef GL_COMPLETION_STATUS_KHR
    #define GL_COMPLETION_STATUS_KHR 0x91B1
#endif
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
    #define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif
