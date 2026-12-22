# Vulkan native resource checks

These standalone tests link the same `IPRVulkanResources` static library as the Android executor,
without building Core or scene traversal. The concrete resource target is declared in
`Source/Platform/Vulkan/Resources.cmake`. Run commands from the repository root.

## Host contracts

Set `IPR_NDK` to an installed Android NDK. Only its Vulkan headers are copied into the host build;
Android C library headers are not placed on the host include path. Vulkan-Headers/include can also
be supplied directly through `IPR_VULKAN_HEADERS`.

```sh
IPR_NDK="$ANDROID_HOME/ndk/29.0.14206865"
cmake -S Tests/Vulkan -B .build/vulkan-resources-debug \
  -DCMAKE_BUILD_TYPE=Debug \
  -DIPR_VULKAN_HEADERS="$IPR_NDK/toolchains/llvm/prebuilt/darwin-x86_64/sysroot/usr/include"
cmake --build .build/vulkan-resources-debug -j 2
ctest --test-dir .build/vulkan-resources-debug --output-on-failure
```

Use a separate build directory and `-DCMAKE_BUILD_TYPE=Release` for Release checks. On other hosts,
substitute the NDK toolchain's host directory for `darwin-x86_64`.

- `MappedBufferTests` checks allocation, binding and mapping failures, repeated initialization,
  coherent storage access and unmap/buffer/memory destruction order. Failed mappings never
  publish a CPU pointer or trigger an invalid unmap.
- `FrameCommandsTests` injects failure at command-pool, buffer, fence and semaphore creation.
  Failed output handles are never published; partial cleanup frees only successful creations.
  This follows the [Vulkan error output contract](https://docs.vulkan.org/refpages/latest/refpages/source/VkResult.html).
- `ShaderModuleTests` checks failed creation with overwritten output handles, retry, repeated
  initialization, empty code, partial shader-pair creation and stack unwinding. Only successful
  native modules become owned. The GPU coverage case uses the same module owner as the executor.
- `TextureTests` supplies instrumented Vulkan destruction functions. It checks pending-upload
  storage retention, repeated staging cleanup, and destruction dependencies for every combination
  of partially owned handles. Upload command checks cover per-mip layouts, access dependencies,
  odd and one-dimensional extents, and retained staging after recording. These instrumented checks
  do not establish GPU completion; the executor must wait before
  releasing submitted resources. Descriptor checks cover pool/set allocation failures, partial
  cleanup, and nearest-only sampler bindings for float32 fields. Image creation checks cover
  format-specific extent/mip/sample limits and failures at each native ownership step. Repeated
  image or descriptor initialization preserves existing handles, including partially created
  resources; failures before obtaining ownership remain retryable. Staging
  checks inject buffer/allocation/bind/map failures, verify unaligned BGRA8/BGRA16 conversion,
  reject incomplete input and repeated initialization, and retain bytes until GPU completion.
  Framebuffer checks retain only successful handles and reject missing, multi-level or non-attachment
  views. Sampling and upload checks reject images missing the required usage before native calls.
- `TextureSamplingTests` checks every partial sampler/layout creation failure, repeated creation
  and all six minification/magnification/mipmap combinations without optional device features.
- `DeviceMemoryTests` supplies allocation results and physical memory properties. It checks type
  compatibility, heap capacity, disabled optional features, retry after device-memory exhaustion,
  and preservation of failure results without publishing an allocation handle.

- `SurfaceTests` checks native-window extent selection, all explicit rotation/mirror axis mappings,
  image-space limits, invalid/minimized surfaces, bounded image counts and normalized color-format
  selection. Mirrored presentations require separate device coverage; these are parameter checks.
  The constraints follow [Vulkan swapchain creation](https://docs.vulkan.org/refpages/latest/refpages/source/VkSwapchainCreateInfoKHR.html).

- `EnumerationTests` checks changing count/data lists, empty results, native errors and allocation
  failures. Retries are bounded, and failed or incomplete queries never publish partial handles.

## Android driver check

```sh
cmake -S Tests/Vulkan -B .build/android-resource-tests/cmake \
  -DCMAKE_TOOLCHAIN_FILE="$IPR_NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 \
  -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Debug
cmake --build .build/android-resource-tests/cmake -j 2
```

Select a connected device explicitly and run the CTest inventory through the device runner:

```sh
python3 Scripts/Android/run-native-tests.py .build/android-resource-tests/cmake \
  --serial DEVICE_SERIAL --output .build/android-resource-tests/device-results.json
```

The optional JSON file records device/Android/ABI metadata, each executable's SHA-256,
arguments, exit status, duration, and output. An empty inventory or missing executable fails before
uploading. The runner stops after a timeout because device work may still be running; its elapsed
values are test execution observations, not rendering performance results.

The Android-only `DeviceMemoryDeviceTests` links the system Vulkan loader. It creates a device and
repeatedly allocates, binds and releases host-coherent staging buffers and device-local sampled
images. Staging memory is mapped and checked on the CPU. A second case records the production upload
texture creation path, sampler/descriptor resources and upload encoder, generates mipmaps for an odd-sized image, and verifies every level through GPU readback
through the production coherent mapped-buffer owner in RGBA8 and RGBA16 normalized formats, including BGRA8 expansion to RGBA16 staging. A spatial affine-color fixture separately checks every
channel of every mip for 9×5, 1×9 and 9×1 images against texel-center values, so uniform colors
cannot hide row, axis or reduction-coordinate errors. The original constant-color checks remain.
It uses a graphics queue and a completion fence, with no
Surface or swapchain. A separate case records and submits through the production frame-command
owner sixteen times, consuming a binary semaphore and resetting the completed buffer and fence
on every iteration. A framebuffer case executes render-pass load clears and rectangular attachment
clears into normalized 16-bit, float16 and float32 storage, then checks all pixels by GPU readback.
Four submissions reuse each target with alternating colors; floating-point channels retain negative
and over-one values, while normalized storage clamps them. This case also rejects an image created
without color-attachment usage. These checks establish native allocation, attachment-clear and
transfer behavior on the tested device. Presentation, validation layers and performance still
require their separate application checks.
