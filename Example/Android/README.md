# IPR on Android

Android JNI host and verification app (`Example/Android`) driving `ipr::vulkan::LayerRenderer`
(`IPRVulkan`) and `ipr::vulkan::WindowOutput` over the shared portable C++ `IPRCore` engine.

Java (`MainActivity.java`) owns only the Activity, immersive `SurfaceView`, `Choreographer` frame
callbacks and test intent extras; a single dedicated `HandlerThread` serializes all JNI calls, C++
layer mutations, bitmap captures, Vulkan frame execution and teardown (`Example.cpp`).

## Architecture

`IPRVulkan` (`Source/Platform/Vulkan/CMakeLists.txt`) links `IPRCore` and `IPRVulkanResources`
(`Source/Platform/Vulkan/Resources.cmake`), while `IPRAndroid` (`Source/Platform/Android`) provides the
Android `logcat` diagnostic sink (`IPR` tag) and immutable software `Bitmap` capture
(`ipr::android::copyBitmapImageSource`).

- **Shared frame construction.** Core (`FrameBuilder`, `FrameRecorder`, `FrameSchedule`) owns scene
  composition, damage, surface admission, pass ordering, `ContentAtlases` placement, raster-cache
  policy, corner-mask routing, backdrop group domains and effect pass sequences. `vulkan::LayerRenderer`
  executes those recorded operations, synthesizes `VkImageMemoryBarrier` transitions from
  `ScheduledPass::transitions`, and retires pooled textures, staging pages, upload buffers and
  descriptor pools only after their submission fence signals.
- **Contents and extensibility.** `ShapeContent` paths rasterize on the GPU via `PathField.comp` into
  Core's content atlases; `ImageContent` uploads premultiplied BGRA8 source regions through
  `StagingUploads` and lazily prepares standalone mip chains when trilinear minification or downscaled
  projection requests them. External `LayerContent` (`ExternalImageContent`) and external `Filter`
  subtypes register native execution factories through `registerContentRasterizerFactory` and
  `registerFilterPassFactory`.
- **Presentation and pre-rotation.** `vulkan::WindowOutput` manages the `ANativeWindow` swapchain. When
  the display surface reports a non-identity `VkSurfaceTransformFlagBitsKHR` (90°, 180° or 270°), Core
  renders in logical window coordinates into a sampleable staging target and `WindowOutput` rotates into
  the physical swapchain image during presentation. In Debug builds, `--ez capturerender true` reads back
  the logical presentation image (`files/gpu-WIDTHxHEIGHT-VARIANT.rgba`) before rotation so attachment
  probes match logical screen coordinates across all four orientations.
- **Diagnostics and validation.** `LayerRenderer` accepts a `validationEnabled` flag (`--ez validation
  true`), enabling `VK_LAYER_KHRONOS_validation`, `VK_EXT_debug_utils` and synchronization validation
  features and counting any validation warning or error via `validationIssueCount()`.

## Scenarios

Launch `me.ktiays.ipr.example/.MainActivity` interactively to view the default gallery; tap anywhere to
toggle between variants `0` and `1`. Optional intent extras select targeted scenarios (`--ez <scenario> true`):

| Scenario extra | Coverage |
| --- | --- |
| *(omitted)* | Multi-panel gallery covering `ShapeLayer` fills/strokes, `ImageContent` sampling & gravity, circular/continuous rounded clips, group opacity, Gaussian blur, `BackdropLayer` vibrancy & glass, `SDFLayer` unions/highlights/foreground glass, layer shadows, 3D perspective projection, corner masks, `PortalLayer` replay, `LayerOutput` references, raster cache reuse, and registered external filters |
| `batching` | 48 overlapping solid layers over an opaque root exercising solid composite draw batching |
| `texturebatches` | Overlapping textured layers sharing two immutable images across cropped content UVs, nearest/linear magnification, linear/trilinear minification, and source revisions |
| `externalcontent` | Registered `ExternalImageContent` subtype shared across affine, clipped, and rotated placements with ordinary and trilinear mipmapped sampling |
| `orientation` | Asymmetric corner markers, rotated rounded center, nearest-sampled texture, and Gaussian blur across display rotations |

Additional intent extras:
- `--ez validation true`: enables `VK_LAYER_KHRONOS_validation` with synchronization validation.
- `--ez portrait true`: locks the Activity to portrait.
- `--ez capturerender true` (Debug only): writes premultiplied RGBA8 readback files to `files/gpu-WIDTHxHEIGHT-VARIANT.rgba`.
- `--ez capturebuffer true`: captures `SurfaceView` buffers via Android `PixelCopy` to `files/buffer-WIDTHxHEIGHT-VARIANT.png`.

## Build and run

Requirements: JDK 17 or newer, Gradle 8.14.4, Android SDK platform 36, CMake 3.22.1+ and Android NDK
29.0.14206865. Configure `ANDROID_HOME` (or `sdk.dir` in gitignored `Example/Android/local.properties`)
and `JAVA_HOME`.

To package Khronos validation layers into the Debug APK, download the Android binaries from
[Vulkan-ValidationLayers releases](https://github.com/KhronosGroup/Vulkan-ValidationLayers/releases)
into ignored local storage (for example `.build/vulkan-validation/android-binaries-1.4.363.0`) and pass
`-PiprValidationLayers`:

```sh
gradle -p Example/Android :app:assembleDebug \
  -PiprValidationLayers="$PWD/.build/vulkan-validation/android-binaries-1.4.363.0"
adb -s DEVICE_SERIAL install -r Example/Android/app/build/outputs/apk/debug/app-debug.apk
adb -s DEVICE_SERIAL shell am start -W -n me.ktiays.ipr.example/.MainActivity
```

Build the unsigned Release APK (`arm64-v8a` and `x86_64`, without validation layers or debug readback):

```sh
gradle -p Example/Android :app:assembleRelease
```

## Native and GPU CTest suites on Android

Cross-compile the portable `Tests/Native` tests and the 6 `Tests/VulkanGPU` hardware suites (`64` CTest
targets total) and execute them on a USB device:

```sh
cmake -S . -B .build/android-arm64-debug \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_HOME/ndk/29.0.14206865/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_static \
  -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build .build/android-arm64-debug -j 8
python3 Scripts/Android/run-native-tests.py .build/android-arm64-debug \
  --adb "$ANDROID_HOME/platform-tools/adb" --serial DEVICE_SERIAL
```

The standalone `IPRVulkanResources` suite (`Tests/Vulkan`, `9` CTest targets on Android) builds without
`IPRCore`:

```sh
cmake -S Tests/Vulkan -B .build/android-resource-tests-debug \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_HOME/ndk/29.0.14206865/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_static \
  -DCMAKE_BUILD_TYPE=Debug
cmake --build .build/android-resource-tests-debug -j 8
python3 Scripts/Android/run-native-tests.py .build/android-resource-tests-debug \
  --adb "$ANDROID_HOME/platform-tools/adb" --serial DEVICE_SERIAL
```
