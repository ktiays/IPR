cmake_minimum_required(VERSION 3.20)
project(IPRCore LANGUAGES CXX)

# The portable core has no Apple SDK or graphics backend dependency.
# SwiftPM builds the Apple platform layer (Metal execution and the Objective-C API) as IPRPlatform.
add_library(IPRClipper2 STATIC
    Source/Clipper2/src/clipper.engine.cpp
    Source/Clipper2/src/clipper.offset.cpp
    Source/Clipper2/src/clipper.rectclip.cpp
    Source/Clipper2/src/clipper.triangulation.cpp
)
target_include_directories(IPRClipper2 PUBLIC Source/Clipper2/include)
target_compile_features(IPRClipper2 PUBLIC cxx_std_20)

add_library(IPRCore STATIC
    Source/Core/Diagnostics/Diagnostics.cpp
    Source/Core/Rendering/FrameMetrics.cpp
    Source/Core/Rendering/AttachmentAccessLog.cpp
    Source/Core/Rendering/AtlasPolicy.cpp
    Source/Core/Rendering/CompositeVariant.cpp
    Source/Core/Rendering/Occlusion.cpp
    Source/Core/Rendering/RenderDependencies.cpp
    Source/Core/Rendering/ResourceBudget.cpp
    Source/Core/Rendering/SceneCommit.cpp
    Source/Core/Rendering/SceneComposition.cpp
    Source/Core/Rendering/BackdropGroup.cpp
    Source/Core/Rendering/BackdropUpdate.cpp
    Source/Core/Rendering/BackdropCapture.cpp
    Source/Core/Rendering/PortalReplay.cpp
    Source/Core/Rendering/SceneSnapshot.cpp
    Source/Core/Rendering/DamageRegion.cpp
    Source/Core/Rendering/CompositeBatcher.cpp
    Source/Core/Rendering/BlurKernel.cpp
    Source/Core/Rendering/BlurPassSequence.cpp
    Source/Core/Rendering/GaussianBlurRender.cpp
    Source/Core/Rendering/VariableBlurRender.cpp
    Source/Core/Rendering/RenderContentRegion.cpp
    Source/Core/Rendering/GlassDraw.cpp
    Source/Core/Rendering/GradientDraw.cpp
    Source/Core/Rendering/PointwiseFilterRender.cpp
    Source/Core/Rendering/SDFDraw.cpp
    Source/Core/Rendering/SurfaceRegistry.cpp
    Source/Core/Rendering/FrameBuilder.cpp
    Source/Core/Rendering/FrameTraversal.cpp
    Source/Core/Rendering/DrawList.cpp
    Source/Core/Rendering/FrameBuild.cpp
    Source/Core/Rendering/FrameFilters.cpp
    Source/Core/Rendering/FrameRasterCache.cpp
    Source/Core/Rendering/FrameShadows.cpp
    Source/Core/Rendering/FrameGradients.cpp
    Source/Core/Rendering/FrameCornerMasks.cpp
    Source/Core/Rendering/FrameSDF.cpp
    Source/Core/Rendering/FrameBackdrops.cpp
    Source/Core/Rendering/FrameMesh.cpp
    Source/Core/Rendering/FrameMasks.cpp
    Source/Core/Rendering/LayerMask.cpp
    Source/Core/Rendering/FrameProjection.cpp
    Source/Core/Rendering/FrameContents.cpp
    Source/Core/Rendering/EncodedContentDraw.cpp
    Source/Core/Rendering/ContentAtlases.cpp
    Source/Core/Rendering/FrameDescription.cpp
    Source/Core/Rendering/FrameSchedule.cpp
    Source/Core/Rendering/LayerGeometry.cpp
    Source/Core/Rendering/MeshDraw.cpp
    Source/Core/Rendering/SDFField.cpp
    Source/Core/Rendering/SDFState.cpp
    Source/Core/Rendering/Shadow/PathShadow.cpp
    Source/Core/Rendering/Shadow/PathShadowMask.cpp
    Source/Core/Rendering/Shadow/ShadowPart.cpp
    Source/Core/Rendering/Shadow/ShadowCache.cpp
    Source/Core/Rendering/Shadow/ShadowGeometry.cpp
    Source/Core/Rendering/CornerMask/MaskCorners.cpp
    Source/Core/Rendering/FilterChain.cpp
    Source/Core/Rendering/FilterNode.cpp
    Source/Core/Rendering/GlassBackgroundRender.cpp
    Source/Core/Rendering/GlassForegroundRender.cpp
    Source/Core/Rendering/RenderContext.cpp
    Source/Core/Rendering/LayerRenderer.cpp
    Source/Core/Scene/Layer.cpp
    Source/Core/Scene/Transform3D.cpp
    Source/Core/Scene/LayerPropertyMatching.cpp
    Source/Core/Scene/AlphaSmoothThresholdFilter.cpp
    Source/Core/Scene/BackdropLayer.cpp
    Source/Core/Scene/AlphaThresholdFilter.cpp
    Source/Core/Scene/BlurFilter.cpp
    Source/Core/Scene/ColorAddFilter.cpp
    Source/Core/Scene/ColorBrightnessFilter.cpp
    Source/Core/Scene/ColorMatrix.cpp
    Source/Core/Scene/ChromaticAberrationFilter.cpp
    Source/Core/Scene/ColorMatrixFilter.cpp
    Source/Core/Scene/DisplacementMapFilter.cpp
    Source/Core/Scene/GlassBackgroundFilter.cpp
    Source/Core/Scene/GradientLayer.cpp
    Source/Core/Scene/LuminanceColorMapFilter.cpp
    Source/Core/Scene/LuminanceCurveMapFilter.cpp
    Source/Core/Scene/MeshTransform.cpp
    Source/Core/Scene/MultiplyColorFilter.cpp
    Source/Core/Scene/OpacityPairFilter.cpp
    Source/Core/Scene/VariableBlurFilter.cpp
    Source/Core/Scene/VibrantColorMatrixFilter.cpp
    Source/Core/Scene/LayerContent.cpp
    Source/Core/Scene/EncodedContent.cpp
    Source/Core/Scene/InterpolatedContent.cpp
    Source/Core/Path/Path.cpp
    Source/Core/Path/PathGeometry.cpp
    Source/Core/Path/PathStroke.cpp
    Source/Core/Path/PathTopology.cpp
    Source/Core/Path/PathValidity.cpp
    Source/Core/Path/PathCache.cpp
    Source/Core/MaxRects/MaxRectsBinPack.cc
    Source/Core/MaxRects/Rect.cc
)
# One include root: headers are spelled "Scene/Layer.h", "Rendering/RenderContext.h", ...
target_include_directories(IPRCore PUBLIC Source/Core)
# Debug configurations compile misuse reports, tracing and assertions in; release builds keep only error reports.
target_compile_definitions(IPRCore PUBLIC $<$<CONFIG:Debug>:IPR_DEBUG=1>)
target_link_libraries(IPRCore PUBLIC IPRClipper2)
target_compile_features(IPRCore PUBLIC cxx_std_20)
if(EMSCRIPTEN)
    set(IPR_POSITION_INDEPENDENT_CODE OFF)
else()
    set(IPR_POSITION_INDEPENDENT_CODE ON)
endif()
set_target_properties(IPRCore IPRClipper2 PROPERTIES
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ${IPR_POSITION_INDEPENDENT_CODE}
)
if(EMSCRIPTEN)
    # Core recovers from failures it signals with exceptions (path stroking's `StrokeFailure`), which
    # Emscripten does not catch by default. WebAssembly's native exceptions and 128-bit SIMD are in every
    # browser with WebGPU, at compilation and at the final link. Non-Debug builds compile and link with LTO,
    # hidden symbol visibility and stripped Wasm symbol metadata so dead methods and metadata are pruned.
    target_compile_options(IPRClipper2 PUBLIC -fwasm-exceptions -msimd128
        $<$<NOT:$<CONFIG:Debug>>:-flto>
        $<$<NOT:$<CONFIG:Debug>>:-fvisibility=hidden>)
    target_compile_options(IPRCore PUBLIC -fwasm-exceptions -msimd128
        $<$<NOT:$<CONFIG:Debug>>:-flto>
        $<$<NOT:$<CONFIG:Debug>>:-fvisibility=hidden>)
    target_link_options(IPRCore PUBLIC -fwasm-exceptions
        $<$<NOT:$<CONFIG:Debug>>:-flto>
        $<$<NOT:$<CONFIG:Debug>>:-Wl,--strip-all>)
endif()

include(CTest)
if(BUILD_TESTING)
    add_library(IPRTestSupport STATIC Tests/Support/PolygonReference.cpp Tests/Support/StrokeReference.cpp Tests/Support/ImageComparison.cpp)
    target_include_directories(IPRTestSupport PUBLIC Tests)
    target_link_libraries(IPRTestSupport PUBLIC IPRCore)

    function(ipr_add_native_test name source)
        add_executable(${name} ${source})
        target_link_libraries(${name} PRIVATE IPRTestSupport)
        add_test(NAME ${name} COMMAND ${name})
    endfunction()

    ipr_add_native_test(EngineTests Tests/Native/Scene/EngineTests.cpp)
    ipr_add_native_test(LayerPropertyMatchingTests Tests/Native/Scene/LayerPropertyMatchingTests.cpp)
    ipr_add_native_test(LayerTests Tests/Native/Scene/LayerTests.cpp)
    ipr_add_native_test(GlassBackgroundFilterTests Tests/Native/Scene/GlassBackgroundFilterTests.cpp)
    ipr_add_native_test(BackdropLayerTests Tests/Native/Scene/BackdropLayerTests.cpp)
    ipr_add_native_test(FilterInputTests Tests/Native/Scene/FilterInputTests.cpp)
    ipr_add_native_test(BackdropGroupTests Tests/Native/Rendering/BackdropGroupTests.cpp)
    ipr_add_native_test(BackdropUpdateTests Tests/Native/Rendering/BackdropUpdateTests.cpp)
    ipr_add_native_test(BackdropCaptureTests Tests/Native/Rendering/BackdropCaptureTests.cpp)
    ipr_add_native_test(SDFFieldTests Tests/Native/Scene/SDFFieldTests.cpp)
    ipr_add_native_test(InterpolatedContentTests Tests/Native/Scene/InterpolatedContentTests.cpp)
    ipr_add_native_test(MeshTransformTests Tests/Native/Scene/MeshTransformTests.cpp)
    ipr_add_native_test(MeshSubdivisionTests Tests/Native/Scene/MeshSubdivisionTests.cpp)
    ipr_add_native_test(SceneCompositionTests Tests/Native/Rendering/SceneCompositionTests.cpp)
    ipr_add_native_test(MeshDrawTests Tests/Native/Rendering/MeshDrawTests.cpp)
    ipr_add_native_test(GradientDrawTests Tests/Native/Rendering/GradientDrawTests.cpp)
    ipr_add_native_test(LayerMaskTests Tests/Native/Rendering/LayerMaskTests.cpp)
    ipr_add_native_test(FrameGradientsTests Tests/Native/Rendering/FrameGradientsTests.cpp)
    ipr_add_native_test(FrameEncodedContentTests Tests/Native/Rendering/FrameEncodedContentTests.cpp)
    ipr_add_native_test(TexturePoolStorageTests Tests/Native/Rendering/TexturePoolStorageTests.cpp)
    ipr_add_native_test(NotificationTests Tests/Native/Scene/NotificationTests.cpp)
    ipr_add_native_test(AtlasPolicyTests Tests/Native/Rendering/AtlasPolicyTests.cpp)
    ipr_add_native_test(DrawBatcherTests Tests/Native/Rendering/DrawBatcherTests.cpp)
    ipr_add_native_test(CompositeVariantTests Tests/Native/Rendering/CompositeVariantTests.cpp)
    ipr_add_native_test(BlurKernelTests Tests/Native/Rendering/BlurKernelTests.cpp)
    ipr_add_native_test(BlurPassSequenceTests Tests/Native/Rendering/BlurPassSequenceTests.cpp)
    ipr_add_native_test(GaussianBlurRenderTests Tests/Native/Rendering/GaussianBlurRenderTests.cpp)
    ipr_add_native_test(ContentAtlasesTests Tests/Native/Rendering/ContentAtlasesTests.cpp)
    ipr_add_native_test(SurfaceRegistryTests Tests/Native/Rendering/SurfaceRegistryTests.cpp)
    ipr_add_native_test(FrameBuilderTests Tests/Native/Rendering/FrameBuilderTests.cpp)
    ipr_add_native_test(FrameTraversalTests Tests/Native/Rendering/FrameTraversalTests.cpp)
    ipr_add_native_test(FrameBuildTests Tests/Native/Rendering/FrameBuildTests.cpp)
    ipr_add_native_test(FrameFiltersTests Tests/Native/Rendering/FrameFiltersTests.cpp)
    ipr_add_native_test(RenderContentTests Tests/Native/Rendering/RenderContentTests.cpp)
    ipr_add_native_test(FrameDescriptionTests Tests/Native/Rendering/FrameDescriptionTests.cpp)
    ipr_add_native_test(FrameScheduleTests Tests/Native/Rendering/FrameScheduleTests.cpp)
    ipr_add_native_test(CompositeBatcherTests Tests/Native/Rendering/CompositeBatcherTests.cpp)
    ipr_add_native_test(SDFStateTests Tests/Native/Rendering/SDFStateTests.cpp)
    ipr_add_native_test(AttachmentAccessLogTests Tests/Native/Rendering/AttachmentAccessLogTests.cpp)
    ipr_add_native_test(OcclusionTests Tests/Native/Rendering/OcclusionTests.cpp)
    ipr_add_native_test(FilterBindingsTests Tests/Native/Rendering/FilterBindingsTests.cpp)
    ipr_add_native_test(FilterChainTests Tests/Native/Rendering/FilterChainTests.cpp)
    ipr_add_native_test(SceneIncrementalTests Tests/Native/Rendering/SceneIncrementalTests.cpp)
    ipr_add_native_test(PortalReplayTests Tests/Native/Rendering/PortalReplayTests.cpp)
    ipr_add_native_test(DamageTests Tests/Native/Rendering/DamageTests.cpp)
    ipr_add_native_test(SceneCommitTests Tests/Native/Rendering/SceneCommitTests.cpp)
    ipr_add_native_test(ResourceBudgetTests Tests/Native/Rendering/ResourceBudgetTests.cpp)
    ipr_add_native_test(RenderContentGeometryTests Tests/Native/Rendering/RenderContentGeometryTests.cpp)
    ipr_add_native_test(RasterGeometryTests Tests/Native/Rendering/RasterGeometryTests.cpp)
    ipr_add_native_test(SourceSurfaceTests Tests/Native/Rendering/SourceSurfaceTests.cpp)
    ipr_add_native_test(ContentRegionTests Tests/Native/Rendering/ContentRegionTests.cpp)
    ipr_add_native_test(FrameSubmissionStorageTests Tests/Native/Rendering/FrameSubmissionStorageTests.cpp)
    ipr_add_native_test(ImageComparisonTests Tests/Native/Support/ImageComparisonTests.cpp)
    ipr_add_native_test(HalfPrecisionTests Tests/Native/Rendering/HalfPrecisionTests.cpp)
    foreach(topic Geometry Stroke Validity)
        ipr_add_native_test(Path${topic}Tests Tests/Native/Path/${topic}Tests.cpp)
    endforeach()
endif()

# Android builds the Vulkan native resource layer and its platform services without adding
# dependencies to IPRCore. The Vulkan backend (Documentation/Backends.md) is built on them.
if(ANDROID)
    add_subdirectory(Source/Platform/Vulkan)
    add_subdirectory(Source/Platform/Android)
    if(BUILD_TESTING)
        find_program(IPR_GLSLC NAMES glslc HINTS
            "${ANDROID_NDK}/shader-tools/${ANDROID_HOST_TAG}"
            "${CMAKE_ANDROID_NDK}/shader-tools/darwin-x86_64"
            "${CMAKE_ANDROID_NDK}/shader-tools/darwin-arm64"
            "${CMAKE_ANDROID_NDK}/shader-tools/linux-x86_64"
            "${CMAKE_ANDROID_NDK}/shader-tools/windows-x86_64"
            REQUIRED
        )
        set(IPR_VULKAN_TEST_SHADER_OUT "${CMAKE_CURRENT_BINARY_DIR}/VulkanTestShaders")
        add_custom_command(
            OUTPUT
                "${IPR_VULKAN_TEST_SHADER_OUT}/EncodedContentTest.vert.inc"
                "${IPR_VULKAN_TEST_SHADER_OUT}/EncodedContentTest.frag.inc"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${IPR_VULKAN_TEST_SHADER_OUT}"
            COMMAND "${IPR_GLSLC}" --target-env=vulkan1.0 -mfmt=c
                "${CMAKE_CURRENT_SOURCE_DIR}/Tests/VulkanGPU/Shaders/EncodedContentTest.vert"
                -o "${IPR_VULKAN_TEST_SHADER_OUT}/EncodedContentTest.vert.inc"
            COMMAND "${IPR_GLSLC}" --target-env=vulkan1.0 -mfmt=c
                "${CMAKE_CURRENT_SOURCE_DIR}/Tests/VulkanGPU/Shaders/EncodedContentTest.frag"
                -o "${IPR_VULKAN_TEST_SHADER_OUT}/EncodedContentTest.frag.inc"
            DEPENDS
                "${CMAKE_CURRENT_SOURCE_DIR}/Tests/VulkanGPU/Shaders/EncodedContentTest.vert"
                "${CMAKE_CURRENT_SOURCE_DIR}/Tests/VulkanGPU/Shaders/EncodedContentTest.frag"
            VERBATIM
        )
        foreach(topic Device TexturePool FrameEncoder DeclarationAudit Renderer EncodedContent)
            add_executable(Vulkan${topic}Tests Tests/VulkanGPU/${topic}Tests.cpp)
            target_link_libraries(Vulkan${topic}Tests PRIVATE IPRVulkan IPRTestSupport)
            add_test(NAME Vulkan${topic}Tests COMMAND Vulkan${topic}Tests)
        endforeach()
        target_sources(VulkanEncodedContentTests PRIVATE
            "${IPR_VULKAN_TEST_SHADER_OUT}/EncodedContentTest.vert.inc"
            "${IPR_VULKAN_TEST_SHADER_OUT}/EncodedContentTest.frag.inc"
        )
        target_include_directories(VulkanEncodedContentTests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
endif()

# The WebGPU executor (Documentation/Backends.md) builds against `webgpu.h`: in the browser
# (Emscripten, the backend's main target) through Dawn's emdawnwebgpu port, natively through Dawn. Fetch
# both, pinned to one Dawn release, with `python3 Scripts/fetch-dawn.py`; Dawn_DIR and
# IPR_EMDAWNWEBGPU_PORT select others.
option(IPR_WEBGPU "Build the WebGPU backend" OFF)
if(IPR_WEBGPU AND EMSCRIPTEN)
    set(IPR_EMDAWNWEBGPU_PORT "${CMAKE_CURRENT_SOURCE_DIR}/External/emdawnwebgpu/emdawnwebgpu_pkg/emdawnwebgpu.port.py"
        CACHE FILEPATH "The emdawnwebgpu port file the browser build uses")
    if(NOT EXISTS "${IPR_EMDAWNWEBGPU_PORT}")
        message(FATAL_ERROR "No emdawnwebgpu port at ${IPR_EMDAWNWEBGPU_PORT}; run `python3 Scripts/fetch-dawn.py`")
    endif()
    add_subdirectory(Source/Platform/WebGPU)
    add_subdirectory(Example/Web)
elseif(IPR_WEBGPU)
    find_package(Threads REQUIRED)
    find_package(Dawn CONFIG REQUIRED HINTS "${CMAKE_CURRENT_SOURCE_DIR}/External/Dawn/lib/cmake/Dawn")
    add_subdirectory(Source/Platform/WebGPU)
    if(BUILD_TESTING)
        # These tests run on the GPU: they need an adapter (Dawn's Metal, Vulkan or D3D12 backend).
        foreach(topic Device TexturePool FrameEncoder Composite Renderer EncodedContent)
            add_executable(WebGPU${topic}Tests Tests/WebGPU/${topic}Tests.cpp)
            target_link_libraries(WebGPU${topic}Tests PRIVATE IPRWebGPU IPRTestSupport)
            add_test(NAME WebGPU${topic}Tests COMMAND WebGPU${topic}Tests)
        endforeach()
    endif()
endif()

# The WebGL 2.0 executor (Documentation/Backends.md) builds with Emscripten against `<GLES3/gl3.h>`
# and `<emscripten/html5_webgl.h>`, with no Dawn or emdawnwebgpu dependency. Each browser backend builds
# its own Wasm artifact.
option(IPR_WEBGL "Build the WebGL 2 backend" OFF)
if(IPR_WEBGPU AND IPR_WEBGL)
    message(FATAL_ERROR "IPR_WEBGPU and IPR_WEBGL build separate Wasm artifacts; configure one per build directory")
endif()
if(IPR_WEBGL)
    if(NOT EMSCRIPTEN)
        message(FATAL_ERROR "IPR_WEBGL builds for Emscripten; run `python3 Scripts/build-browser.py --backend webgl`")
    endif()
    add_subdirectory(Source/Platform/WebGL)
    add_subdirectory(Example/Web)
    if(BUILD_TESTING)
        add_executable(IPRWebGLTests
            Tests/WebGL/WebGLTestRunner.cpp
            Tests/WebGL/DeviceAndStateCacheTests.cpp
            Tests/WebGL/TextureAndPoolTests.cpp
            Tests/WebGL/FrameEncoderTests.cpp
            Tests/WebGL/DeclarationAuditTests.cpp
            Tests/WebGL/RendererTests.cpp
            Tests/WebGL/EncodedContentTests.cpp
        )
        target_link_libraries(IPRWebGLTests PRIVATE IPRWebGL IPRTestSupport)
        set_target_properties(IPRWebGLTests PROPERTIES SUFFIX ".html" CXX_EXTENSIONS OFF)
        target_link_options(IPRWebGLTests PRIVATE
            "--shell-file=${CMAKE_CURRENT_SOURCE_DIR}/Tests/WebGL/shell.html"
            -sENVIRONMENT=web
            -sALLOW_MEMORY_GROWTH=1
            -sSTACK_SIZE=1048576
        )
        set_property(TARGET IPRWebGLTests APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/WebGL/shell.html")
    endif()
endif()
