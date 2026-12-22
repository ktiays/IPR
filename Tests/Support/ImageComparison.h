//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace ipr::testing {

/// Pixel formats of render targets and their readbacks, channels in stored order.
enum class ImageFormat { rgba8Unorm, bgra8Unorm, rgba16Unorm, rgba16Float, rgba32Float };

size_t bytesPerPixel(ImageFormat format);

/// A borrowed readback: `height` rows of `bytesPerRow` bytes, `width` pixels in `format`, with
/// premultiplied alpha as the renderer stores it. `bytesPerRow` of zero means tightly packed.
struct ImageView {
    const void *bytes = nullptr;
    size_t width = 0;
    size_t height = 0;
    size_t bytesPerRow = 0;
    ImageFormat format = ImageFormat::rgba8Unorm;
};

/// Byte-for-byte comparison in the target's own format. Structural changes (clip omission, the
/// nine-part split, pass merging, the incremental scene, the commit, partial redraw) must not
/// change a single bit and are checked with this.
struct RawComparison {
    bool sameShape = false;
    size_t differingPixels = 0;
    size_t firstX = 0;
    size_t firstY = 0;

    bool equal() const {
        return sameShape && differingPixels == 0;
    }
};

RawComparison compareRaw(const ImageView &actual, const ImageView &expected);

/// An error distribution in 8-bit SDR levels of the output color space, over color channels.
struct DisplayError {
    size_t channels = 0;
    int maxLevels = 0;
    /// The 99.9th percentile: at least 99.9% of channels differ by this many levels or fewer.
    int p999Levels = 0;
    size_t channelsAboveOneLevel = 0;

    /// The display-space gate for declared approximations: max error ≤ 2/255 and 99.9% of channels
    /// ≤ 1/255.
    bool withinGate() const {
        return maxLevels <= 2 && p999Levels <= 1;
    }
};

/// Display-space error of `actual` against `expected`. Both are composited over black, over white
/// and, when given, over `backdrop` (composited over black itself), then converted to 8-bit SDR by
/// clamping to [0, 1] and rounding. Only declared approximations use this; exact paths use
/// `compareRaw`.
struct DisplayComparison {
    DisplayError overBlack;
    DisplayError overWhite;
    std::optional<DisplayError> overBackdrop;

    DisplayError worst() const;

    bool withinGate() const {
        return worst().withinGate();
    }
};

DisplayComparison compareDisplaySpace(
    const ImageView &actual,
    const ImageView &expected,
    const ImageView *backdrop = nullptr
);

/// An animated sequence: the worst frame's display error per background, and the flicker, the
/// change of each channel's signed error from one frame to the next. Both must stay within the
/// display-space gate.
struct SequenceComparison {
    size_t frames = 0;
    DisplayComparison worstFrame;
    DisplayError flicker;

    bool withinGate() const {
        return worstFrame.withinGate() && flicker.withinGate();
    }
};

SequenceComparison compareSequence(
    const std::vector<ImageView> &actual,
    const std::vector<ImageView> &expected,
    const ImageView *backdrop = nullptr
);

} // namespace ipr::testing
