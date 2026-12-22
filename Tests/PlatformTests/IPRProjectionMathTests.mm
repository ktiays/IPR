//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <XCTest/XCTest.h>
#include "Rendering/Projection.h"
#include <cmath>
#include <random>
#include <vector>

/// Algebraic verification of Core's 3x3 fused projection matrix multiply and inverse.
@interface IPRProjectionMathTests : XCTestCase
@end

namespace {

using ipr::rendering::ProjectionMatrix;

constexpr ProjectionMatrix kIdentity = {1, 0, 0, 0, 1, 0, 0, 0, 1};

std::vector<ProjectionMatrix> invertibleSampleMatrices() {
    std::vector<ProjectionMatrix> matrices = {
        kIdentity,
        {2, 0, 0, 0, 2, 0, 5, -3, 1},
        {0.8, 0.6, 0.001, -0.6, 0.8, 0.002, 120.5, -40.25, 1},
    };
    std::mt19937_64 random(11);
    std::uniform_real_distribution<double> value(-10, 10);
    for (int index = 0; index < 2000; ++index) {
        ProjectionMatrix matrix;
        for (auto &entry : matrix) {
            entry = value(random);
        }
        if (index % 3 == 0) {
            matrix[2] = 0;
            matrix[5] = 0;
            matrix[8] = 1;
        }
        if (std::fabs(ipr::rendering::determinant(matrix)) > 1e-2) {
            matrices.push_back(matrix);
        }
    }
    return matrices;
}

} // namespace

@implementation IPRProjectionMathTests

- (void)testFusedMultiplyMatchesStandardProductAndIdentity {
    const auto matrices = invertibleSampleMatrices();
    for (size_t index = 0; index + 1 < matrices.size(); ++index) {
        const auto &a = matrices[index];
        const auto &b = matrices[index + 1];
        const auto fused = ipr::rendering::fusedMultiply(a, b);
        const auto plain = ipr::rendering::multiply(a, b);
        for (size_t entry = 0; entry < 9; ++entry) {
            XCTAssertEqualWithAccuracy(fused[entry], plain[entry], 1e-11);
        }
        const auto leftIdentity = ipr::rendering::fusedMultiply(kIdentity, a);
        const auto rightIdentity = ipr::rendering::fusedMultiply(a, kIdentity);
        for (size_t entry = 0; entry < 9; ++entry) {
            XCTAssertEqual(leftIdentity[entry], a[entry]);
            XCTAssertEqual(rightIdentity[entry], a[entry]);
        }
    }
}

- (void)testFusedInverseProducesIdentityAndRejectsSingularMatrices {
    for (const auto &matrix : invertibleSampleMatrices()) {
        const auto inverse = ipr::rendering::fusedInverse(matrix);
        const auto product = ipr::rendering::fusedMultiply(matrix, inverse);
        for (size_t entry = 0; entry < 9; ++entry) {
            XCTAssertEqualWithAccuracy(product[entry], kIdentity[entry], 1e-9);
        }
    }
    const ProjectionMatrix singular = {1, 2, 3, 2, 4, 6, 1, 1, 1};
    const auto singularInverse = ipr::rendering::fusedInverse(singular);
    bool allFinite = true;
    for (double entry : singularInverse) {
        allFinite = allFinite && std::isfinite(entry);
    }
    XCTAssertFalse(allFinite);
}

@end
