//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/RenderOutput.h"
#include "WebGPU/PixelFormat.h"

namespace ipr::webgpu {

namespace {

constexpr const char *kCategory = "WebGPU";

/// Every usage a frame may ask of its drawable: drawn into, copied into from a frame target, sampled
/// when a backdrop or corner mask reads it, copied from for a readback.
constexpr WGPUTextureUsage kDrawableUsage =
    WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst;

/// Minimal swapchain usage when the renderer composites into an internal retained frame target
/// and only copies or clears into the presented drawable.
constexpr WGPUTextureUsage kPresentOnlyUsage =
    WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopyDst;

} // namespace

TextureOutput::TextureOutput(Device &device, uint32_t width, uint32_t height, WGPUTextureFormat format) {
    Texture::Descriptor descriptor;
    descriptor.width = width;
    descriptor.height = height;
    descriptor.format = format;
    descriptor.usage = kDrawableUsage;
    descriptor.label = "IPR texture output";
    texture_ = Texture::create(device.device(), descriptor);
}

SurfaceOutput::SurfaceOutput(Device &device, WGPUSurface surface) : device_(device), surface_(surface) {
    if (surface_) {
        wgpuSurfaceAddRef(surface_);
        WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
        if (wgpuSurfaceGetCapabilities(surface_, device_.adapter(), &capabilities) == WGPUStatus_Success) {
            for (size_t index = 0; index < capabilities.formatCount; ++index) {
                if (destinationPrecision(capabilities.formats[index]) != DestinationPrecision::Unknown) {
                    format_ = capabilities.formats[index];
                    break;
                }
            }
            wgpuSurfaceCapabilitiesFreeMembers(capabilities);
        }
    }
}

SurfaceOutput::~SurfaceOutput() {
    if (surface_) {
        wgpuSurfaceRelease(surface_);
    }
}

bool SurfaceOutput::configure(uint32_t width, uint32_t height, SurfaceOutputOptions options) {
    configured_ = false;
    if (!surface_ || width == 0 || height == 0) {
        return false;
    }
    WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
    if (wgpuSurfaceGetCapabilities(surface_, device_.adapter(), &capabilities) != WGPUStatus_Success) {
        IPR_REPORT_ERROR(kCategory, "could not read the surface's capabilities");
        return false;
    }
    // The first format is the surface's preferred one. Core's intermediates follow the destination's
    // precision (`destinationPrecision`), so any 8-bit or float16 format serves.
    format_ = WGPUTextureFormat_Undefined;
    for (size_t index = 0; index < capabilities.formatCount; ++index) {
        if (destinationPrecision(capabilities.formats[index]) != DestinationPrecision::Unknown) {
            format_ = capabilities.formats[index];
            break;
        }
    }
    // Sampling the drawable lets backdrops read it in place (`FrameBuildBackend::isSampleable`);
    // without it Core asks for a frame target. Copying into it is the frame target's final copy.
    // emdawnwebgpu reports no usages (its `wgpuSurfaceGetCapabilities` leaves them zero); a canvas
    // accepts these usages for supported formats and validates them when it is configured.
    const WGPUTextureUsage desiredUsage = options.sampleable ? kDrawableUsage : kPresentOnlyUsage;
    const WGPUTextureUsage offered = capabilities.usages != WGPUTextureUsage_None ? capabilities.usages : desiredUsage;
    const WGPUTextureUsage usage = offered & desiredUsage;
    const WGPUCompositeAlphaMode preferredAlpha =
        options.opaque ? WGPUCompositeAlphaMode_Opaque : WGPUCompositeAlphaMode_Premultiplied;
    WGPUCompositeAlphaMode alphaMode = WGPUCompositeAlphaMode_Auto;
    if (capabilities.alphaModeCount == 0 && options.opaque) {
        alphaMode = WGPUCompositeAlphaMode_Opaque;
    } else {
        for (size_t index = 0; index < capabilities.alphaModeCount; ++index) {
            if (capabilities.alphaModes[index] == preferredAlpha) {
                alphaMode = preferredAlpha;
                break;
            }
        }
    }
    const size_t formatCount = capabilities.formatCount;
    const int firstFormat = formatCount ? static_cast<int>(capabilities.formats[0]) : 0;
    wgpuSurfaceCapabilitiesFreeMembers(capabilities);
    if (format_ == WGPUTextureFormat_Undefined || (usage & WGPUTextureUsage_RenderAttachment) == 0) {
        IPR_REPORT_ERROR(kCategory, "the surface offers no format or usage the renderer can draw into (", formatCount,
            " formats, the first ", firstFormat, "; usages ", static_cast<uint64_t>(offered), ")");
        return false;
    }
    WGPUSurfaceConfiguration configuration = WGPU_SURFACE_CONFIGURATION_INIT;
    configuration.device = device_.device();
    configuration.format = format_;
    configuration.usage = usage;
    configuration.width = width;
    configuration.height = height;
    configuration.alphaMode = alphaMode;
    configuration.presentMode = WGPUPresentMode_Fifo;
    wgpuSurfaceConfigure(surface_, &configuration);
    width_ = width;
    height_ = height;
    options_ = options;
    configured_ = true;
    return true;
}

std::shared_ptr<Texture> SurfaceOutput::acquireTexture() {
    if (!configured_) {
        return nullptr;
    }
    WGPUSurfaceTexture current = WGPU_SURFACE_TEXTURE_INIT;
    wgpuSurfaceGetCurrentTexture(surface_, &current);
    const bool usable = current.status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal ||
        current.status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
    if (!usable || !current.texture) {
        if (current.texture) {
            wgpuTextureRelease(current.texture);
        }
        if (current.status == WGPUSurfaceGetCurrentTextureStatus_Outdated) {
            // The canvas or window changed size: configure again at the size it had.
            configure(width_, height_, options_);
        } else {
            gate_.report(DiagnosticLevel::Error, kCategory, diagnostics::message("the surface provided no texture (status ",
                static_cast<int>(current.status), "); frame not drawn"));
        }
        return nullptr;
    }
    gate_.reset();
    auto texture = Texture::wrap(current.texture);
    // `wrap` took its own reference.
    wgpuTextureRelease(current.texture);
    acquired_ = true;
    return texture;
}

void SurfaceOutput::present() {
    if (!acquired_) {
        return;
    }
    acquired_ = false;
    #if defined(__EMSCRIPTEN__)
    // The browser presents the canvas when the task that drew it returns to the event loop;
    // `wgpuSurfacePresent` does not exist there.
    #else
    wgpuSurfacePresent(surface_);
    #endif
}

} // namespace ipr::webgpu
