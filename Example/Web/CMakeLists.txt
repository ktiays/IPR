# Created by ktiays on 2026/11/9.
# Copyright (c) 2026 ktiays. All rights reserved.

# Browser demo host for IPR's WebGPU and WebGL 2 backends (`Example/Web/README.md`).
# Each backend builds its own separate `.js` + `.wasm` artifact (`IPRWebGPUDemo` or `IPRWebGLDemo`)
# so WebGL 2 clients never download WebGPU bindings, and `IPRWebDemo.html` probes `navigator.gpu`
# and `requestAdapter()` to load the appropriate artifact (`?backend=webgl` or `?backend=webgpu`
# overrides selection).

if(IPR_WEBGL)
    set(ipr_web_demo_target IPRWebGLDemo)
    set(IPR_HAS_WEBGPU_ARTIFACT "false")
    set(IPR_HAS_WEBGL_ARTIFACT "true")
else()
    set(ipr_web_demo_target IPRWebGPUDemo)
    set(IPR_HAS_WEBGPU_ARTIFACT "true")
    set(IPR_HAS_WEBGL_ARTIFACT "false")
endif()

add_executable(${ipr_web_demo_target} main.cpp)
set_target_properties(${ipr_web_demo_target} PROPERTIES SUFFIX ".js" CXX_EXTENSIONS OFF)

if(IPR_WEBGL)
    target_compile_definitions(${ipr_web_demo_target} PRIVATE IPR_DEMO_WEBGL=1)
    target_link_libraries(${ipr_web_demo_target} PRIVATE IPRWebGL)
    target_link_options(${ipr_web_demo_target} PRIVATE
        -sENVIRONMENT=web
        -sALLOW_MEMORY_GROWTH=1
        -sSTACK_SIZE=1048576
    )
else()
    target_link_libraries(${ipr_web_demo_target} PRIVATE IPRWebGPU)
    target_link_options(${ipr_web_demo_target} PRIVATE
        -sENVIRONMENT=web
        -sALLOW_MEMORY_GROWTH=1
        -sSTACK_SIZE=1048576
        # The port's guidance for release links: Closure shrinks the WebGPU bindings.
        $<$<CONFIG:Release>:--closure=1>
    )
endif()

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/shell.html"
    "${CMAKE_CURRENT_BINARY_DIR}/IPRWebDemo.html"
    @ONLY
)
