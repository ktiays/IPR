//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import "IPRColor.h"

/// Two opposite lobes adjust backdrop color independently of the highlight.
/// Each straight channel c is scaled by 1 + colorBias * response * (3 - 2c).
typedef struct __attribute__((swift_name("GlassHighlightResponse"))) IPRGlassHighlightResponse {
    double amount;
    double height;
    double angle;
    double spread;
    double offset;
    double colorBias;
    double curvature;
} IPRGlassHighlightResponse;
