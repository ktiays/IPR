//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/KeyFillHighlightConfiguration.h"
#include "Support/TestSupport.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

int main() {
    try {
        using iprtest::require;
        ipr::GlassHighlightResponse highlight;
        highlight.offset = -1;
        highlight.height = 1;
        require(highlight.strokeMode(), "negative cancelling height selects stroke mode");
        highlight.height = 0.5333333333333333;
        require(!highlight.strokeMode(), "material height uses the finite radial band");
        highlight.height = 1.0009999;
        require(highlight.strokeMode(), "sum below threshold selects stroke mode");
        highlight.height = 1.001;
        require(!highlight.strokeMode(), "float addition rounds this sum above the threshold");
        highlight.height = std::nextafter(1.001, 0.0);
        require(!highlight.strokeMode(), "double below threshold still rounds above in float");
        highlight.height = 0.9990001;
        require(highlight.strokeMode(), "negative sum below threshold selects stroke mode");
        highlight.height = 0.9989999;
        require(!highlight.strokeMode(), "negative sum above threshold rejects stroke mode");
        highlight.height = 0;
        highlight.offset = -std::numeric_limits<double>::denorm_min();
        require(!highlight.strokeMode(), "offset underflow to negative float zero is not negative");
        highlight.height = -1;
        highlight.offset = 1;
        require(!highlight.strokeMode(), "positive offset rejects even an exact cancellation");
        std::cout << "Glass background filter tests passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
