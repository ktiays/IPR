//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRSDFLayer.h"
#include "Diagnostics/Diagnostics.h"
#include <string>
#include <vector>

/// The diagnostics facility as the platform layer uses it: recoverable failures reach the
/// installed sink once per condition.
@interface IPRDiagnosticsTests : XCTestCase
@end

@implementation IPRDiagnosticsTests

// A blur on a distance field is a recoverable failure: one error report, not one per frame.
- (void)testFieldInputToBlurReportsOneErrorThroughTheSink {
    IPR_REQUIRE_METAL();
    std::vector<std::string> captured;
    ipr::ScopedDiagnosticSink sink([&](const ipr::Diagnostic &diagnostic) {
        if (diagnostic.level == ipr::DiagnosticLevel::Error) {
            captured.push_back(std::string(diagnostic.category) + ": " + std::string(diagnostic.message));
        }
    });
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRSDFLayer *field = [IPRSDFLayer new];
    field.frame = CGRectMake(8, 8, 48, 48);
    field.effect = [IPRSDFOutputEffect new];
    [field addSublayer:IPRMakeSDFElement(CGRectMake(8, 8, 32, 32), 4, IPRCornerCurveCircular)];
    field.filters = @[ [IPRBlurFilter new] ];
    [root addSublayer:field];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness render];
    [harness render];
    XCTAssertEqual(captured.size(), 1u);
    if (!captured.empty()) {
        XCTAssertTrue(captured.front().find("BlurFilter: requires a color input") != std::string::npos, @"%s", captured.front().c_str());
    }
}

@end
