//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

//
//  Test-only stroke reference. Membership of a point in the stroke of a path is decided from the
//  definition, independently of the stroker: a point is in the swept body iff some foot point
//  t ∈ [0, 1] of some segment (root of (p − c(t))·c'(t) = 0, found by Bernstein root isolation)
//  lies within the half-width; joins, caps and cusps are tested against their defining shapes.
//

#pragma once

#include <vector>

#include "Path/PathGeometry.h"
#include "Path/PathStroke.h"

namespace iprtest {

/// Roots of a polynomial in Bernstein form on [0, 1] by de Casteljau subdivision. Intervals whose
/// coefficient sign changes drop to one are bisected; intervals at the minimum width with two or
/// more sign changes are reported as clustered/repeated root candidates.
std::vector<double> bernsteinRoots(std::vector<double> coefficients, double minWidth = 1e-12);

/// Foot points of `p` on `c`: roots of (p − c(t))·c'(t) in [0, 1] (degree 5 in Bernstein form).
std::vector<double> footParameters(const ipr::path::Cubic &c, ipr::path::Vec2 p);

/// Exact minimum distance from `p` to the cubic (foot points and endpoints).
double distanceToCubic(const ipr::path::Cubic &c, ipr::path::Vec2 p);

/// Reference membership of `p` in the stroke of `data`.
bool referenceStrokeContains(const ipr::path::Data &data, const ipr::path::StrokeStyle &style, ipr::path::Vec2 p);

}  // namespace iprtest
