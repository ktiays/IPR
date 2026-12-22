# Created by ktiays on 2026/10/3.
# Copyright (c) 2026 ktiays. All rights reserved.
cmake_minimum_required(VERSION 3.22)
project(IPRAndroidExample LANGUAGES CXX)
get_filename_component(IPR_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../../../.." ABSOLUTE)
add_subdirectory("${IPR_ROOT}" "${CMAKE_CURRENT_BINARY_DIR}/IPR")
add_library(IPRExample SHARED Example.cpp ExternalImageContent.cpp)
target_link_libraries(IPRExample PRIVATE IPRVulkan IPRAndroid)
