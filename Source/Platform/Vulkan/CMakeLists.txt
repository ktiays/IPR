# Created by ktiays on 2026/10/3.
# Copyright (c) 2026 ktiays. All rights reserved.

# The Vulkan native resource layer (Resources.cmake) and the Vulkan backend (IPRVulkan) that
# executes Core's frame description on it.
if(NOT ANDROID)
    message(FATAL_ERROR "IPRVulkan currently requires the Android window system")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/Resources.cmake")

find_program(IPR_GLSLC NAMES glslc HINTS
    "${ANDROID_NDK}/shader-tools/${ANDROID_HOST_TAG}"
    "${CMAKE_ANDROID_NDK}/shader-tools/darwin-x86_64"
    "${CMAKE_ANDROID_NDK}/shader-tools/darwin-arm64"
    "${CMAKE_ANDROID_NDK}/shader-tools/linux-x86_64"
    "${CMAKE_ANDROID_NDK}/shader-tools/windows-x86_64"
    REQUIRED
)

set(IPR_VULKAN_SHADER_DIR "${CMAKE_CURRENT_LIST_DIR}/Shaders")
set(IPR_VULKAN_SHADER_INCLUDES
    "${IPR_VULKAN_SHADER_DIR}/AnalyticImage.glsl"
    "${IPR_VULKAN_SHADER_DIR}/ColorOperation.glsl"
    "${IPR_VULKAN_SHADER_DIR}/Common.glsl"
    "${IPR_VULKAN_SHADER_DIR}/CompositeCommon.glsl"
    "${IPR_VULKAN_SHADER_DIR}/RoundedClipCoverage.glsl"
    "${IPR_VULKAN_SHADER_DIR}/Sampling.glsl"
    "${IPR_VULKAN_SHADER_DIR}/SDFEffect.glsl"
    "${IPR_VULKAN_SHADER_DIR}/SDFElement.glsl"
)
set(IPR_VULKAN_GENERATED_SHADERS)

function(ipr_compile_vulkan_shader output_name source_name)
    set(output_path "${CMAKE_CURRENT_BINARY_DIR}/Shaders/${output_name}")
    set(source_path "${IPR_VULKAN_SHADER_DIR}/${source_name}")
    add_custom_command(
        OUTPUT "${output_path}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/Shaders"
        COMMAND "${IPR_GLSLC}" --target-env=vulkan1.0 -O -mfmt=c
            "-I${IPR_VULKAN_SHADER_DIR}"
            ${ARGN}
            "${source_path}"
            -o "${output_path}"
        DEPENDS "${source_path}" ${IPR_VULKAN_SHADER_INCLUDES}
        VERBATIM
    )
    set(IPR_VULKAN_GENERATED_SHADERS ${IPR_VULKAN_GENERATED_SHADERS} "${output_path}" PARENT_SCOPE)
endfunction()

ipr_compile_vulkan_shader(Mipmap.vert.inc Mipmap.vert)
ipr_compile_vulkan_shader(Mipmap.frag.inc Mipmap.frag)
ipr_compile_vulkan_shader(PresentRotate.vert.inc PresentRotate.vert)
ipr_compile_vulkan_shader(PresentRotate.frag.inc PresentRotate.frag)
ipr_compile_vulkan_shader(Composite.vert.inc Composite.vert)
ipr_compile_vulkan_shader(Composite.frag.inc Composite.frag)
ipr_compile_vulkan_shader(ShadowMesh.vert.inc ShadowMesh.vert)
ipr_compile_vulkan_shader(ShadowComposite.frag.inc ShadowComposite.frag)
ipr_compile_vulkan_shader(ShadowMeshComposite.frag.inc ShadowMeshComposite.frag)
ipr_compile_vulkan_shader(CompositeColorMatrix.frag.inc CompositeColorMatrix.frag)
ipr_compile_vulkan_shader(CompositeGradient.frag.inc CompositeGradient.frag)
ipr_compile_vulkan_shader(CompositeMask.frag.inc CompositeMask.frag)
ipr_compile_vulkan_shader(CompositeSDFEffect0.frag.inc CompositeSDFEffect.frag -DIPR_SDF_EFFECT_KIND=0)
ipr_compile_vulkan_shader(CompositeSDFEffect1.frag.inc CompositeSDFEffect.frag -DIPR_SDF_EFFECT_KIND=1)
ipr_compile_vulkan_shader(CompositeSDFEffect2.frag.inc CompositeSDFEffect.frag -DIPR_SDF_EFFECT_KIND=2)
ipr_compile_vulkan_shader(CompositeSDFEffect3.frag.inc CompositeSDFEffect.frag -DIPR_SDF_EFFECT_KIND=3)
ipr_compile_vulkan_shader(SDFElement.vert.inc SDFElement.vert)
ipr_compile_vulkan_shader(SDFElementWrite.frag.inc SDFElement.frag -DIPR_SDF_READS_DESTINATION=0)
ipr_compile_vulkan_shader(SDFElementBlend.frag.inc SDFElement.frag -DIPR_SDF_READS_DESTINATION=1)
ipr_compile_vulkan_shader(SDFElementInput.frag.inc SDFElement.frag -DIPR_SDF_READS_DESTINATION=2)
ipr_compile_vulkan_shader(SDFEffect.vert.inc SDFEffect.vert)
ipr_compile_vulkan_shader(SDFEffect0.frag.inc SDFEffect.frag -DIPR_SDF_EFFECT_KIND=0)
ipr_compile_vulkan_shader(SDFEffect1.frag.inc SDFEffect.frag -DIPR_SDF_EFFECT_KIND=1)
ipr_compile_vulkan_shader(SDFEffect2.frag.inc SDFEffect.frag -DIPR_SDF_EFFECT_KIND=2)
ipr_compile_vulkan_shader(SDFEffect3.frag.inc SDFEffect.frag -DIPR_SDF_EFFECT_KIND=3)
ipr_compile_vulkan_shader(PathField.comp.inc PathField.comp)
ipr_compile_vulkan_shader(Projection.vert.inc Projection.vert)
ipr_compile_vulkan_shader(Projection.frag.inc Projection.frag)
ipr_compile_vulkan_shader(MeshDraw.vert.inc MeshDraw.vert)
ipr_compile_vulkan_shader(MeshDraw.frag.inc MeshDraw.frag)
ipr_compile_vulkan_shader(CornerMaskSave.vert.inc CornerMaskSave.vert)
ipr_compile_vulkan_shader(CornerMaskSave.frag.inc CornerMaskSave.frag)
ipr_compile_vulkan_shader(CornerMask.vert.inc CornerMask.vert)
ipr_compile_vulkan_shader(CornerMaskMultiply.frag.inc CornerMaskMultiply.frag)
ipr_compile_vulkan_shader(CornerMaskAdd.frag.inc CornerMaskAdd.frag)
ipr_compile_vulkan_shader(CornerMaskCopy.frag.inc CornerMaskCopy.frag)
ipr_compile_vulkan_shader(CornerMaskAttachment.frag.inc CornerMaskAttachment.frag)
ipr_compile_vulkan_shader(CornerMaskTexture.frag.inc CornerMaskTexture.frag)
ipr_compile_vulkan_shader(BackdropCopy.vert.inc BackdropCopy.vert)
ipr_compile_vulkan_shader(BackdropCopy.frag.inc BackdropCopy.frag)
ipr_compile_vulkan_shader(BackdropLumaAverage.comp.inc BackdropLuma.comp -DIPR_LUMA_PASS=0)
ipr_compile_vulkan_shader(BackdropLumaSum.comp.inc BackdropLuma.comp -DIPR_LUMA_PASS=1)
ipr_compile_vulkan_shader(Filter.vert.inc Filter.vert)
ipr_compile_vulkan_shader(Filter0.frag.inc Filter.frag -DIPR_FILTER_KIND=0)
ipr_compile_vulkan_shader(Filter1.frag.inc Filter.frag -DIPR_FILTER_KIND=1)
ipr_compile_vulkan_shader(Filter2.frag.inc Filter.frag -DIPR_FILTER_KIND=2)
ipr_compile_vulkan_shader(Filter3.frag.inc Filter.frag -DIPR_FILTER_KIND=3)
ipr_compile_vulkan_shader(Filter4.frag.inc Filter.frag -DIPR_FILTER_KIND=4)
ipr_compile_vulkan_shader(Filter5.frag.inc Filter.frag -DIPR_FILTER_KIND=5)
ipr_compile_vulkan_shader(Filter6.frag.inc Filter.frag -DIPR_FILTER_KIND=6)
ipr_compile_vulkan_shader(Filter7.frag.inc Filter.frag -DIPR_FILTER_KIND=7)
ipr_compile_vulkan_shader(Filter8.frag.inc Filter.frag -DIPR_FILTER_KIND=8)
ipr_compile_vulkan_shader(Filter9.frag.inc Filter.frag -DIPR_FILTER_KIND=9)
ipr_compile_vulkan_shader(VibrantComposite.frag.inc VibrantComposite.frag)
ipr_compile_vulkan_shader(BlurPass.vert.inc BlurPass.vert)
ipr_compile_vulkan_shader(BlurPass.frag.inc BlurPass.frag)
ipr_compile_vulkan_shader(BlurSource.vert.inc BlurSource.vert)
ipr_compile_vulkan_shader(BlurSource.frag.inc BlurSource.frag)
ipr_compile_vulkan_shader(VariableBlurCopy8.comp.inc VariableBlurCopy.comp -DIPR_STORAGE_FORMAT=rgba8 -DIPR_MIRROR_COPY=0)
ipr_compile_vulkan_shader(VariableBlurCopy16F.comp.inc VariableBlurCopy.comp -DIPR_STORAGE_FORMAT=rgba16f -DIPR_MIRROR_COPY=0)
ipr_compile_vulkan_shader(VariableBlurMirrorCopy8.comp.inc VariableBlurCopy.comp -DIPR_STORAGE_FORMAT=rgba8 -DIPR_MIRROR_COPY=1)
ipr_compile_vulkan_shader(VariableBlurMirrorCopy16F.comp.inc VariableBlurCopy.comp -DIPR_STORAGE_FORMAT=rgba16f -DIPR_MIRROR_COPY=1)
ipr_compile_vulkan_shader(VariableBlurDownsample8.comp.inc VariableBlurDownsample.comp -DIPR_STORAGE_FORMAT=rgba8)
ipr_compile_vulkan_shader(VariableBlurDownsample16F.comp.inc VariableBlurDownsample.comp -DIPR_STORAGE_FORMAT=rgba16f)
ipr_compile_vulkan_shader(VariableBlur.vert.inc VariableBlur.vert)
ipr_compile_vulkan_shader(VariableBlur.frag.inc VariableBlur.frag)
ipr_compile_vulkan_shader(Glass.vert.inc Glass.vert)
ipr_compile_vulkan_shader(GlassBackground.frag.inc Glass.frag -DIPR_GLASS_KIND=0)
ipr_compile_vulkan_shader(GlassBackgroundSDF.frag.inc Glass.frag -DIPR_GLASS_KIND=1)
ipr_compile_vulkan_shader(GlassForeground.frag.inc Glass.frag -DIPR_GLASS_KIND=2)
ipr_compile_vulkan_shader(GlassForegroundSDF.frag.inc Glass.frag -DIPR_GLASS_KIND=3)

add_library(IPRVulkan STATIC
    "${CMAKE_CURRENT_LIST_DIR}/Device.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/ImageMemoryAllocator.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/PixelFormat.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Image.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/SurfaceTable.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/TexturePool.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/UploadArena.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/DescriptorArena.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/StagingUploads.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/MipmapGenerator.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Readback.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/FrameEncoder.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/RenderOutput.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Composite.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/PathField.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Projection.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/MeshDraw.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/CornerMask.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/BackdropCopy.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/BackdropLuma.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/SDF/SDFFieldPass.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Filters/FilterPipelines.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Filters/FilterRegistry.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Filters/BlurPassEncoder.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Filters/VariableBlur.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Filters/Glass.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Contents/ContentEncoder.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Contents/EncodedContent.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Contents/ContentRegistry.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/LayerRenderer.cpp"
    ${IPR_VULKAN_GENERATED_SHADERS}
)
target_include_directories(IPRVulkan
    PUBLIC "${IPR_VULKAN_PLATFORM_ROOT}"
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}"
)
target_link_libraries(IPRVulkan PUBLIC IPRCore IPRVulkanResources)
if(ANDROID)
    target_link_libraries(IPRVulkan PRIVATE android)
    target_compile_definitions(IPRVulkan PRIVATE VK_USE_PLATFORM_ANDROID_KHR=1)
endif()
target_compile_features(IPRVulkan PUBLIC cxx_std_20)
target_compile_definitions(IPRVulkan PRIVATE $<$<CONFIG:Debug>:IPR_DEBUG=1>)
set_target_properties(IPRVulkan PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_EXTENSIONS OFF)
