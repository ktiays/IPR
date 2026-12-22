# Created by ktiays on 2026/11/24.
# Copyright (c) 2026 ktiays. All rights reserved.

# The WebGL 2.0 executor of Core's frame description.
# GLSL ES 3.00 shaders under `Shaders/` are embedded as strings (`WebGL/ShaderSources.h`);
# non-Debug builds strip comments and redundant whitespace while preserving preprocessor lines.

find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(ipr_webgl_shader_embedder "${PROJECT_SOURCE_DIR}/Scripts/embed-shaders.py")
set(ipr_webgl_shader_inputs "")
set(ipr_webgl_shader_pairs "")
foreach(shader Common RoundedClipCoverage Sampling AnalyticImage ColorOperation Composite ShadowComposite CompositeColorMatrix CompositeGradient CompositeMask SDFElement SDFEffect CompositeSDFEffect SDFField Projection MeshDraw CornerMask Filters Blur BackdropCopy BackdropLuma VariableBlur Glass Mipmap)
    set(path "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/${shader}.glsl")
    list(APPEND ipr_webgl_shader_inputs "${path}")
    list(APPEND ipr_webgl_shader_pairs "k${shader}Shader=${path}")
endforeach()
set(ipr_webgl_shader_sources "${CMAKE_CURRENT_BINARY_DIR}/ShaderSources.cpp")
add_custom_command(OUTPUT "${ipr_webgl_shader_sources}"
    COMMAND "${Python3_EXECUTABLE}" "${ipr_webgl_shader_embedder}"
        --header "WebGL/ShaderSources.h"
        --namespace "ipr::webgl"
        --output "${ipr_webgl_shader_sources}"
        $<$<NOT:$<CONFIG:Debug>>:--strip>
        ${ipr_webgl_shader_pairs}
    DEPENDS "${ipr_webgl_shader_embedder}" ${ipr_webgl_shader_inputs}
    COMMAND_EXPAND_LISTS
    VERBATIM
)

add_library(IPRWebGL STATIC
    "${ipr_webgl_shader_sources}"
    Device.cpp
    StateCache.cpp
    Program.cpp
    PixelFormat.cpp
    Texture.cpp
    TexturePool.cpp
    SurfaceTable.cpp
    UploadArena.cpp
    RenderOutput.cpp
    Readback.cpp
    MipmapGenerator.cpp
    FrameEncoder.cpp
    Composite.cpp
    Projection.cpp
    MeshDraw.cpp
    CornerMask.cpp
    BackdropCopy.cpp
    BackdropLuma.cpp
    PathField.cpp
    LayerRenderer.cpp
    Filters/FilterPrograms.cpp
    Filters/FilterRegistry.cpp
    Filters/BlurPassEncoder.cpp
    Filters/VariableBlur.cpp
    Filters/Glass.cpp
    SDF/SDFFieldPass.cpp
    Contents/ContentRegistry.cpp
    Contents/ContentEncoder.cpp
    Contents/EncodedContent.cpp
)
# Platform headers are spelled from `Source/Platform`: "WebGL/Device.h".
target_include_directories(IPRWebGL PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(IPRWebGL PUBLIC IPRCore)
target_link_options(IPRWebGL PUBLIC -sUSE_WEBGL2=1 -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2)
set_target_properties(IPRWebGL PROPERTIES
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE OFF
)
