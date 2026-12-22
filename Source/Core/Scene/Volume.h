//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <array>

namespace ipr {

struct Volume {
    std::array<double, 3> minimum{};
    std::array<double, 3> maximum{};

    static constexpr Volume null() {
        return Volume{{1, 1, 1}, {-1, -1, -1}};
    }

    bool operator==(const Volume &) const = default;
};

} // namespace ipr
