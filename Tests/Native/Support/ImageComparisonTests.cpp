//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Support/ImageComparison.h"
#include <cstring>
#include <vector>

#include "Support/TestSupport.h"

using namespace ipr::testing;

namespace {

struct Image {
    std::vector<uint8_t> bytes;
    size_t width;
    size_t height;
    ImageFormat format;

    ImageView view() const {
        return {bytes.data(), width, height, 0, format};
    }
};

Image solid(size_t width, size_t height, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    Image image{std::vector<uint8_t>(width * height * 4), width, height, ImageFormat::rgba8Unorm};
    for (size_t index = 0; index < width * height; ++index) {
        image.bytes[index * 4 + 0] = r;
        image.bytes[index * 4 + 1] = g;
        image.bytes[index * 4 + 2] = b;
        image.bytes[index * 4 + 3] = a;
    }
    return image;
}

void rawEqualityIsBitExact() {
    auto first = solid(4, 3, 10, 20, 30, 255);
    auto second = first;
    CHECK(compareRaw(first.view(), second.view()).equal());
    second.bytes[(2 * 4 + 1) * 4 + 2] ^= 1;
    const auto comparison = compareRaw(first.view(), second.view());
    CHECK_FALSE(comparison.equal());
    CHECK_EQUAL(comparison.differingPixels, 1u);
    CHECK_EQUAL(comparison.firstX, 1u);
    CHECK_EQUAL(comparison.firstY, 2u);
    // A different format or size never compares equal.
    auto bgra = first;
    bgra.format = ImageFormat::bgra8Unorm;
    CHECK_FALSE(compareRaw(first.view(), bgra.view()).sameShape);
}

void rawEqualityReadsRowPadding() {
    // Two 2 x 2 images with 16-byte rows: the padding differs, the pixels do not.
    std::vector<uint8_t> first(32, 0);
    std::vector<uint8_t> second(32, 0);
    second[12] = 7;
    second[28] = 9;
    const ImageView a{first.data(), 2, 2, 16, ImageFormat::rgba8Unorm};
    const ImageView b{second.data(), 2, 2, 16, ImageFormat::rgba8Unorm};
    CHECK(compareRaw(a, b).equal());
}

void halfFloatTargetsDecode() {
    // RGBA16Float 1.0 is 0x3c00 and 0.5 is 0x3800: premultiplied half-covered white.
    const uint16_t halves[4] = {0x3800, 0x3800, 0x3800, 0x3800};
    std::vector<uint8_t> bytes(8);
    std::memcpy(bytes.data(), halves, 8);
    const ImageView half{bytes.data(), 1, 1, 0, ImageFormat::rgba16Float};
    const auto reference = solid(1, 1, 128, 128, 128, 128);
    // 0.5 over black is 127.5 → 128 levels; over white 1.0 → 255. The 8-bit reference stores
    // 128/255, which over white is 128 + 127 = 255 as well.
    const auto comparison = compareDisplaySpace(half, reference.view());
    CHECK_EQUAL(comparison.overBlack.maxLevels, 0);
    CHECK_EQUAL(comparison.overWhite.maxLevels, 0);
}

void displayErrorAppliesTheGate() {
    // 1000 pixels: one channel of one pixel is off by two levels, everything else is exact.
    const auto expected = solid(40, 25, 100, 100, 100, 255);
    auto actual = expected;
    actual.bytes[0] = 102;
    auto comparison = compareDisplaySpace(actual.view(), expected.view());
    CHECK_EQUAL(comparison.overBlack.maxLevels, 2);
    CHECK_EQUAL(comparison.overBlack.p999Levels, 0);
    CHECK_EQUAL(comparison.overBlack.channelsAboveOneLevel, 1u);
    CHECK(comparison.withinGate());
    // Three levels anywhere fails the max bound.
    actual.bytes[0] = 103;
    CHECK_FALSE(compareDisplaySpace(actual.view(), expected.view()).withinGate());
    // One level on 1% of the channels fails the 99.9th-percentile bound only if it exceeds 1: one
    // level everywhere passes, two levels on 0.2% of the channels fails it.
    actual = expected;
    for (size_t index = 0; index < 1000; ++index) {
        actual.bytes[index * 4] = 101;
    }
    CHECK(compareDisplaySpace(actual.view(), expected.view()).withinGate());
    actual = expected;
    for (size_t index = 0; index < 6; ++index) {
        actual.bytes[index * 4] = 102;
    }
    comparison = compareDisplaySpace(actual.view(), expected.view());
    CHECK_EQUAL(comparison.overBlack.p999Levels, 2);
    CHECK_FALSE(comparison.withinGate());
}

void transparentContentIsJudgedOverEachBackground() {
    // Transparent content whose color differs but whose coverage is zero shows no error over any
    // background; a coverage difference shows over white but not where color matches over black.
    const auto expected = solid(2, 2, 0, 0, 0, 0);
    auto actual = solid(2, 2, 0, 0, 0, 3);
    const auto backdrop = solid(2, 2, 200, 50, 90, 255);
    const auto backdropView = backdrop.view();
    const auto comparison = compareDisplaySpace(actual.view(), expected.view(), &backdropView);
    CHECK_EQUAL(comparison.overBlack.maxLevels, 0);
    CHECK_EQUAL(comparison.overWhite.maxLevels, 3);
    CHECK(comparison.overBackdrop.has_value());
    CHECK_EQUAL(comparison.overBackdrop->maxLevels, 2);
    CHECK_FALSE(comparison.withinGate());
}

void flickerMeasuresErrorChangesBetweenFrames() {
    // A steady one-level error in every frame is not flicker; an error that alternates between -1
    // and +1 is a two-level flicker that the per-frame bounds alone would accept.
    const auto expected = solid(10, 10, 100, 100, 100, 255);
    const auto low = solid(10, 10, 99, 99, 99, 255);
    const auto high = solid(10, 10, 101, 101, 101, 255);
    const std::vector<ImageView> reference{expected.view(), expected.view(), expected.view()};
    const auto steady = compareSequence({high.view(), high.view(), high.view()}, reference);
    CHECK_EQUAL(steady.frames, 3u);
    CHECK_EQUAL(steady.flicker.maxLevels, 0);
    CHECK(steady.withinGate());
    const auto alternating = compareSequence({low.view(), high.view(), low.view()}, reference);
    CHECK(alternating.worstFrame.withinGate());
    CHECK_EQUAL(alternating.flicker.maxLevels, 2);
    CHECK_EQUAL(alternating.flicker.p999Levels, 2);
    CHECK_FALSE(alternating.withinGate());
}

} // namespace

int main() {
    return iprtest::runTests({
        {"rawEqualityIsBitExact", rawEqualityIsBitExact},
        {"rawEqualityReadsRowPadding", rawEqualityReadsRowPadding},
        {"halfFloatTargetsDecode", halfFloatTargetsDecode},
        {"displayErrorAppliesTheGate", displayErrorAppliesTheGate},
        {"transparentContentIsJudgedOverEachBackground", transparentContentIsJudgedOverEachBackground},
        {"flickerMeasuresErrorChangesBetweenFrames", flickerMeasuresErrorChangesBetweenFrames},
    });
}
