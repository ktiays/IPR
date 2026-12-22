# Created by ktiays on 2026/10/4.
# Copyright (c) 2026 ktiays. All rights reserved.

# Concrete Vulkan resource execution, independent of scene models and Core scheduling.
# Android supplies Vulkan headers and the loader. Host contract tests supply headers and
# instrumented Vulkan entry points without requiring a driver.
add_library(IPRVulkanResources STATIC
    "${CMAKE_CURRENT_LIST_DIR}/FrameCommands.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/ShaderModule.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Texture.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/TextureFramebuffer.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/TextureStorage.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/TextureSampling.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/TextureUploadStorage.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/DeviceMemory.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/MappedBuffer.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Surface.cpp"
)
get_filename_component(IPR_VULKAN_PLATFORM_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
target_include_directories(IPRVulkanResources PUBLIC "${IPR_VULKAN_PLATFORM_ROOT}")
target_compile_features(IPRVulkanResources PUBLIC cxx_std_20)
target_compile_definitions(IPRVulkanResources PRIVATE $<$<CONFIG:Debug>:IPR_DEBUG=1>)
set_target_properties(IPRVulkanResources PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_EXTENSIONS OFF)
if(ANDROID)
    target_link_libraries(IPRVulkanResources PUBLIC vulkan)
endif()
