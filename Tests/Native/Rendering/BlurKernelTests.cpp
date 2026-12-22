//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/BlurKernel.h"
#include "Support/TestSupport.h"
#include <cmath>
#include <cstdint>

using namespace ipr::rendering;

namespace {

bool near(double a, double b, double tolerance) {
    return std::fabs(a - b) <= tolerance;
}

// Separable Gaussian paired bilinear weights cover one side of the symmetric kernel so they sum to 0.5.
void separableWeightsCoverOneSide() {
    for (const float variance : {0.7f, 2.0f, 6.0f, 15.0f, 25.0f}) {
        float offsets[kSeparableBlurOffsetCount];
        float weights[kSeparableBlurWeightCount];
        const int pairs = separableGaussianKernel(variance, kSeparableBlurMaxPairs, true, offsets, weights);
        CHECK(pairs >= 1 && pairs <= kSeparableBlurMaxPairs);
        double sum = 0;
        for (int index = 0; index < pairs; ++index) {
            sum += weights[index];
            CHECK(weights[index] > 0);
        }
        for (int index = pairs; index < kSeparableBlurWeightCount; ++index) {
            CHECK(weights[index] == 0);
        }
        CHECK(near(sum, 0.5, 1e-6));
        for (int pair = 0; pair < pairs; ++pair) {
            CHECK(offsets[2 * pair + 1] == 0);
            if (pair == 0) {
                CHECK(offsets[0] > 0 && offsets[0] < 1);
            } else {
                CHECK(offsets[2 * pair] >= 2 * pair && offsets[2 * pair] <= 2 * pair + 1);
            }
        }
    }
    float offsets[kSeparableBlurOffsetCount];
    float weights[kSeparableBlurWeightCount];
    const int pairs = separableGaussianKernel(6.0f, kSeparableBlurMaxPairs, false, offsets, weights);
    CHECK(pairs >= 2);
    CHECK(offsets[0] == 0 && offsets[1] > 0);
}

// Capping the maximum pair count truncates outer pairs and renormalizes retained weights to sum to 0.5.
void separablePairCapRenormalizesWeights() {
    float offsets7[kSeparableBlurOffsetCount];
    float weights7[kSeparableBlurWeightCount];
    float offsets4[kSeparableBlurOffsetCount];
    float weights4[kSeparableBlurWeightCount];
    const int pairs7 = separableGaussianKernel(25.0f, 7, true, offsets7, weights7);
    const int pairs4 = separableGaussianKernel(25.0f, 4, true, offsets4, weights4);
    CHECK(pairs7 == 7 && pairs4 == 4);
    CHECK(weights7[4] > 0 && weights7[5] > 0 && weights7[6] > 0);
    CHECK(weights4[4] == 0 && weights4[5] == 0 && weights4[6] == 0);
    CHECK(offsets4[8] == 0 && offsets4[10] == 0 && offsets4[12] == 0);
    double sum4 = 0;
    for (int index = 0; index < 4; ++index) {
        sum4 += weights4[index];
    }
    CHECK(near(sum4, 0.5, 1e-6));
    // Small variance prunes insignificant tail pairs below the 10-bit threshold.
    const int smallPairs = separableGaussianKernel(0.7f, 7, true, offsets7, weights7);
    CHECK(smallPairs < 4);
    CHECK(weights7[smallPairs] == 0);
}

// Each Nyquist prefilter table is a center tap plus mirrored bilinear pairs summing to 1.0.
void prefilterTablesSumToOne() {
    const auto &offsets4 = downsampleBlur4Offsets();
    const auto &weights4 = downsampleBlur4Weights();
    const auto &offsets2 = downsampleBlur2Offsets();
    const auto &weights2 = downsampleBlur2Weights();

    double sum4 = weights4[0];
    for (int pair = 1; pair <= 6; ++pair) {
        sum4 += 2.0 * weights4[pair];
        CHECK(offsets4[2 * pair - 2] == 0 && offsets4[2 * pair - 1] > 0);
        CHECK(weights4[pair] < weights4[pair - 1] || pair == 1);
    }
    CHECK(near(sum4, 1.0, 1e-5));
    double sum2 = weights2[0];
    for (int pair = 1; pair <= 3; ++pair) {
        sum2 += 2.0 * weights2[pair];
        CHECK(offsets2[2 * pair - 2] == 0 && offsets2[2 * pair - 1] > 0);
        CHECK(weights2[pair] < weights2[pair - 1] || pair == 1);
    }
    CHECK(near(sum2, 1.0, 1e-5));
    CHECK(offsets2[1] > 1.5f && offsets2[1] < 2.5f);
    CHECK(offsets4[11] > 11.5f && offsets4[11] < 12.5f);
    CHECK(near(kPrefilteredTwoDecrement, -1.0, 1e-15) && near(kPrefilteredFourDecrement, -1.0, 1e-15));
}

void downsampleAlignmentThresholds() {
    CHECK(blurDownsampleAlignment(0.0, false) == 0);
    CHECK(blurDownsampleAlignment(4.0 * 4.0, false) == 0);
    CHECK(blurDownsampleAlignment(4.0 * 4.0 + 0.1, false) == 2);
    CHECK(blurDownsampleAlignment(10.0 * 10.0, false) == 2);
    CHECK(blurDownsampleAlignment(10.0 * 10.0 + 0.1, false) == 4);
    CHECK(blurDownsampleAlignment(24.0 * 24.0, false) == 4);
    CHECK(blurDownsampleAlignment(24.0 * 24.0 + 0.1, false) == 8);
    // Low quality uses tighter sigma thresholds (3, 6, 16).
    CHECK(blurDownsampleAlignment(3.0 * 3.0, true) == 0);
    CHECK(blurDownsampleAlignment(3.0 * 3.0 + 0.1, true) == 2);
    CHECK(blurDownsampleAlignment(6.0 * 6.0 + 0.1, true) == 4);
    CHECK(blurDownsampleAlignment(16.0 * 16.0 + 0.1, true) == 8);
}

void expansionFactor() {
    CHECK(gaussianExpansionFactor(0.0) == 0.0);
    CHECK(gaussianExpansionFactor(1.0 / 255.0) == 0.0);
    CHECK(gaussianExpansionFactor(std::nan("")) == 0.0);
    CHECK(near(gaussianExpansionFactor(1.0), 2.0, 1e-12));
    CHECK(near(gaussianExpansionFactor(0.25), std::min(2.0, std::sqrt(std::log(0.25 * 255.0))), 1e-12));
    CHECK(gaussianExpansionFactor(0.05) > 1.0 && gaussianExpansionFactor(0.05) < 2.0);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"separableWeightsCoverOneSide", separableWeightsCoverOneSide},
        {"separablePairCapRenormalizesWeights", separablePairCapRenormalizesWeights},
        {"prefilterTablesSumToOne", prefilterTablesSumToOne},
        {"downsampleAlignmentThresholds", downsampleAlignmentThresholds},
        {"expansionFactor", expansionFactor},
    });
}
