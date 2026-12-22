//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include "WebGL/FrameEncoder.h"
#include "WebGL/Program.h"
#include "WebGL/UploadArena.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace ipr::webgl {

/// The surfaces a measurement reduces through, acquired from and released to the frame's pool.
struct BackdropLumaSurfaces {
    std::function<rendering::SurfaceRef(size_t width, size_t height)> acquire;
    std::function<void(const rendering::SurfaceRef &surface)> release;
};

/// The average luminance of captured backdrops (`FilterChainBackend::encodeBackdropLumaMeasurement`), as
/// `webgpu::BackdropLumaPipelines` measures it: the colour of the region summed, then Rec. 709 luminance over
/// the summed alpha. WebGL 2 has no compute: the sums are fragment passes, each adding 8 × 8 texels into an
/// RGBA32F texel, until one texel remains. It is read into a pixel pack buffer after the frame's commands, with
/// a fence that later turns of the host's loop poll (`Device::processEvents`); the frame never waits for it.
/// Without `EXT_color_buffer_float` no measurement is made (reported once).
class BackdropLumaPrograms {
public:
    explicit BackdropLumaPrograms(Device &device);
    ~BackdropLumaPrograms();
    BackdropLumaPrograms(const BackdropLumaPrograms &) = delete;
    BackdropLumaPrograms &operator=(const BackdropLumaPrograms &) = delete;

    /// Records the reduction of `region` of `surface` and the readback of its sum, which calls `completion`
    /// once it arrives.
    void record(
        FrameEncoder &encoder,
        UploadArena &uploads,
        BackdropLumaSurfaces &surfaces,
        const rendering::SurfaceRef &surface,
        const rendering::PixelBounds &region,
        std::function<void(float)> completion
    );
    /// Starts polling the readbacks the frame's commands issued; call once they have run.
    void submitPending();
    /// Drops the readbacks of a frame whose commands did not run.
    void discardPending();
    /// Whether a readback has not delivered its result yet.
    bool hasPendingMeasurements() const { return *inFlight_ > 0; }

    void prepareAsync(ProgramPreparation &preparation);

private:
    struct Readback {
        GLuint buffer = 0;
        GLsync fence = nullptr;
        std::function<void(float)> completion;
    };

    Program *program();

    Device &device_;
    ProgramCache programs_;
    /// The readbacks the frame recorded; their fences are made when the commands run.
    std::vector<std::shared_ptr<Readback>> pending_;
    std::shared_ptr<size_t> inFlight_ = std::make_shared<size_t>(0);
    std::shared_ptr<std::vector<GLuint>> buffers_ = std::make_shared<std::vector<GLuint>>();
    bool reportedMissingFloat_ = false;
};

} // namespace ipr::webgl
