# Created by ktiays on 2026/11/9.
# Copyright (c) 2026 ktiays. All rights reserved.

# The WebGPU executor of Core's frame description. It codes against the standard `webgpu.h` C API
# only: the browser build uses Dawn's emdawnwebgpu port, and the native build links Dawn.

# The WGSL shaders are kept as files and embedded as strings (`WebGPU/ShaderSources.h`); non-Debug
# builds strip comments and redundant whitespace.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(ipr_webgpu_shader_embedder "${PROJECT_SOURCE_DIR}/Scripts/embed-shaders.py")
set(ipr_webgpu_shader_inputs "")
set(ipr_webgpu_shader_pairs "")
foreach(shader RoundedClipCoverage Sampling AnalyticImage ColorOperation Composite ShadowComposite CompositeColorMatrix CompositeGradient CompositeMask Projection MeshDraw CornerMask Filters Blur BackdropCopy BackdropLuma VariableBlur SDFElement Glass SDFEffect SDFField CompositeSDFEffect PathField Mipmap)
    set(path "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/${shader}.wgsl")
    list(APPEND ipr_webgpu_shader_inputs "${path}")
    list(APPEND ipr_webgpu_shader_pairs "k${shader}Shader=${path}")
endforeach()
set(ipr_webgpu_shader_sources "${CMAKE_CURRENT_BINARY_DIR}/ShaderSources.cpp")
add_custom_command(OUTPUT "${ipr_webgpu_shader_sources}"
    COMMAND "${Python3_EXECUTABLE}" "${ipr_webgpu_shader_embedder}"
        --header "WebGPU/ShaderSources.h"
        --namespace "ipr::webgpu"
        --output "${ipr_webgpu_shader_sources}"
        $<$<NOT:$<CONFIG:Debug>>:--strip>
        ${ipr_webgpu_shader_pairs}
    DEPENDS "${ipr_webgpu_shader_embedder}" ${ipr_webgpu_shader_inputs}
    COMMAND_EXPAND_LISTS
    VERBATIM)

add_library(IPRWebGPU STATIC
    "${ipr_webgpu_shader_sources}"
    Composite.cpp
    UploadArena.cpp
    StagingUploads.cpp
    PathField.cpp
    Projection.cpp
    MeshDraw.cpp
    CornerMask.cpp
    BackdropCopy.cpp
    BackdropLuma.cpp
    Filters/FilterPipelines.cpp
    Filters/FilterRegistry.cpp
    Filters/BlurPassEncoder.cpp
    Filters/VariableBlur.cpp
    Filters/Glass.cpp
    SDF/SDFFieldPass.cpp
    Device.cpp
    PipelinePreparation.cpp
    PixelFormat.cpp
    Texture.cpp
    TexturePool.cpp
    SurfaceTable.cpp
    MipmapGenerator.cpp
    FrameEncoder.cpp
    Readback.cpp
    RenderOutput.cpp
    LayerRenderer.cpp
    Contents/ContentRegistry.cpp
    Contents/ContentEncoder.cpp
    Contents/EncodedContent.cpp
)
# Platform headers are spelled from `Source/Platform`: "WebGPU/Device.h".
target_include_directories(IPRWebGPU PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
if(EMSCRIPTEN)
    # The port supplies `webgpu.h` and its JavaScript implementation, at compilation and at the final
    # link. Only the C API is used. Release links should add `--closure=1` (the port's guidance).
    set(port "--use-port=${IPR_EMDAWNWEBGPU_PORT}:cpp_bindings=false")
    target_compile_options(IPRWebGPU PUBLIC "${port}")
    target_link_options(IPRWebGPU PUBLIC "${port}")
    target_link_libraries(IPRWebGPU PUBLIC IPRCore)
else()
    target_link_libraries(IPRWebGPU PUBLIC IPRCore dawn::webgpu_dawn)
endif()
set_target_properties(IPRWebGPU PROPERTIES
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE $<NOT:$<BOOL:${EMSCRIPTEN}>>
)
