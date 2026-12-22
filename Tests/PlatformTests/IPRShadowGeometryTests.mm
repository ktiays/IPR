//
//  Created by ktiays on 2026/10/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <XCTest/XCTest.h>
#include "Rendering/Shadow/ShadowGeometry.h"
#include <algorithm>
#include <cmath>
#include <limits>

@interface IPRShadowGeometryTests : XCTestCase
@end

@implementation IPRShadowGeometryTests

- (void)testSourceFilterSelectionAtIntegralThreshold {
    using ipr::rendering::shadowSourceFiltered;
    XCTAssertTrue(shadowSourceFiltered({0, .25}));
    XCTAssertTrue(shadowSourceFiltered({.25, 0}));
    XCTAssertFalse(shadowSourceFiltered({.25, .25}));
    XCTAssertFalse(shadowSourceFiltered({0, 0}, false));
    XCTAssertFalse(shadowSourceFiltered({.001, -.001}));
    XCTAssertTrue(shadowSourceFiltered({std::nextafter(.001, 0.0), -.001}));
}

- (void)testAnalyticPunchoutMeshTopologyAndWinding {
    auto geometry = ipr::rendering::shadowGeometry(
        {0, 0, 194, 128}, {4, 4, 4, 4}, ipr::CornerCurve::Circular, 3, {}, true, true
    );
    const double outerArea = (geometry.x[3] - geometry.x[0]) * (geometry.y[3] - geometry.y[0]);
    const double innerCoreArea = (190.0 - 4.0) * (124.0 - 4.0);
    const double filteredPunchoutArea = 194.0 * 128.0 - 4.0 * (4.0 * 4.0);

    for (const bool filtered : {true, false}) {
        const auto mesh = ipr::rendering::shadowAnalyticMesh(geometry, filtered);
        XCTAssertEqual(mesh.vertices.size(), 64U);
        XCTAssertEqual(mesh.indices.size(), filtered ? 168U : 240U);
        XCTAssertEqual(mesh.indices.size() % 3U, 0U);

        float minX = std::numeric_limits<float>::infinity();
        float minY = std::numeric_limits<float>::infinity();
        float maxX = -std::numeric_limits<float>::infinity();
        float maxY = -std::numeric_limits<float>::infinity();
        double totalArea = 0.0;

        for (size_t i = 0; i < mesh.indices.size(); i += 3) {
            const uint16_t i0 = mesh.indices[i];
            const uint16_t i1 = mesh.indices[i + 1];
            const uint16_t i2 = mesh.indices[i + 2];
            XCTAssertLessThan(i0, mesh.vertices.size());
            XCTAssertLessThan(i1, mesh.vertices.size());
            XCTAssertLessThan(i2, mesh.vertices.size());

            const auto &v0 = mesh.vertices[i0];
            const auto &v1 = mesh.vertices[i1];
            const auto &v2 = mesh.vertices[i2];
            for (const auto *v : {&v0, &v1, &v2}) {
                minX = std::min(minX, v->x);
                minY = std::min(minY, v->y);
                maxX = std::max(maxX, v->x);
                maxY = std::max(maxY, v->y);
            }

            // Consistent positive winding and strictly non-degenerate area.
            const double twiceArea =
                static_cast<double>(v1.x - v0.x) * (v2.y - v0.y) -
                static_cast<double>(v1.y - v0.y) * (v2.x - v0.x);
            XCTAssertGreaterThan(twiceArea, 0.0);
            totalArea += 0.5 * twiceArea;

            // Triangle centroids must lie outside the punched-out interior region.
            const double cx = (static_cast<double>(v0.x) + v1.x + v2.x) / 3.0;
            const double cy = (static_cast<double>(v0.y) + v1.y + v2.y) / 3.0;
            const bool insideCore = cx > 4.0 && cx < 190.0 && cy > 4.0 && cy < 124.0;
            XCTAssertFalse(insideCore);
            if (filtered) {
                const bool insideHorizontalArms = cx > 0.0 && cx < 194.0 && cy > 4.0 && cy < 124.0;
                const bool insideVerticalArms = cx > 4.0 && cx < 190.0 && cy > 0.0 && cy < 128.0;
                XCTAssertFalse(insideHorizontalArms || insideVerticalArms);
            }
        }

        // Referenced vertices span the full shadow ring extent.
        XCTAssertEqualWithAccuracy(minX, static_cast<float>(geometry.x[0]), 1e-4f);
        XCTAssertEqualWithAccuracy(minY, static_cast<float>(geometry.y[0]), 1e-4f);
        XCTAssertEqualWithAccuracy(maxX, static_cast<float>(geometry.x[3]), 1e-4f);
        XCTAssertEqualWithAccuracy(maxY, static_cast<float>(geometry.y[3]), 1e-4f);

        const double expectedArea = outerArea - (filtered ? filteredPunchoutArea : innerCoreArea);
        XCTAssertEqualWithAccuracy(totalArea, expectedArea, 1e-2);
    }
}

@end
