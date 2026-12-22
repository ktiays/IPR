# Created by ktiays on 2026/11/9.
# Copyright (c) 2026 ktiays. All rights reserved.

# Android platform services for the engine: the diagnostic sink and bitmap image sources.
add_library(IPRAndroid STATIC
    Diagnostics.cpp
    BitmapImageSource.cpp
)
target_include_directories(IPRAndroid PUBLIC "${PROJECT_SOURCE_DIR}/Source/Platform")
target_compile_features(IPRAndroid PUBLIC cxx_std_20)
target_link_libraries(IPRAndroid PUBLIC IPRCore android log jnigraphics)
set_target_properties(IPRAndroid PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_EXTENSIONS OFF)
