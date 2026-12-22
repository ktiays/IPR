//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <QuartzCore/CATransform3D.h>
#import "include/IPRColor.h"
#import "include/IPRCornerRadii.h"
#include "Scene/CornerRadii.h"
#import "include/IPRColorMatrix.h"
#import "include/IPRGlassConfiguration.h"
#import "include/IPRKeyFillHighlightConfiguration.h"
#include "Scene/KeyFillHighlightConfiguration.h"
#include "Scene/Color.h"
#include "Scene/ColorMatrix.h"
#include "Scene/GlassConfiguration.h"
#include "Scene/Transform3D.h"
#include <bit>
#include <cstddef>
#include <type_traits>

/// The public C structs mirror the Core value types field for field, so each conversion is a
/// `bit_cast`; the asserts pin the layout of every pair. A pair that stops matching gets a
/// memberwise conversion instead of a changed assert.
#define IPR_ASSERT_SAME_LAYOUT(Objc, Core) \
    static_assert(sizeof(Objc) == sizeof(Core) && alignof(Objc) == alignof(Core), #Objc " and " #Core " differ in layout"); \
    static_assert(std::is_trivially_copyable_v<Objc> && std::is_trivially_copyable_v<Core>, #Objc " and " #Core " must be trivially copyable")
#define IPR_ASSERT_SAME_FIELD(Objc, Core, field) \
    static_assert(offsetof(Objc, field) == offsetof(Core, field) && sizeof(Objc::field) == sizeof(Core::field), #Objc "::" #field " differs from " #Core "::" #field)

IPR_ASSERT_SAME_LAYOUT(IPRCornerRadii, ipr::CornerRadii);
IPR_ASSERT_SAME_FIELD(IPRCornerRadii, ipr::CornerRadii, topLeft);
IPR_ASSERT_SAME_FIELD(IPRCornerRadii, ipr::CornerRadii, bottomLeft);
IPR_ASSERT_SAME_FIELD(IPRCornerRadii, ipr::CornerRadii, bottomRight);
IPR_ASSERT_SAME_FIELD(IPRCornerRadii, ipr::CornerRadii, topRight);

IPR_ASSERT_SAME_LAYOUT(IPRColor, ipr::Color);
IPR_ASSERT_SAME_FIELD(IPRColor, ipr::Color, red);
IPR_ASSERT_SAME_FIELD(IPRColor, ipr::Color, green);
IPR_ASSERT_SAME_FIELD(IPRColor, ipr::Color, blue);
IPR_ASSERT_SAME_FIELD(IPRColor, ipr::Color, alpha);

IPR_ASSERT_SAME_LAYOUT(IPRColorMatrix, ipr::ColorMatrix);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m11);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m12);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m13);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m14);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m15);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m21);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m22);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m23);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m24);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m25);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m31);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m32);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m33);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m34);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m35);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m41);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m42);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m43);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m44);
IPR_ASSERT_SAME_FIELD(IPRColorMatrix, ipr::ColorMatrix, m45);

IPR_ASSERT_SAME_LAYOUT(IPRDistanceRange, ipr::DistanceRange);
IPR_ASSERT_SAME_FIELD(IPRDistanceRange, ipr::DistanceRange, start);
IPR_ASSERT_SAME_FIELD(IPRDistanceRange, ipr::DistanceRange, end);

IPR_ASSERT_SAME_LAYOUT(IPRBlurDistances, ipr::BlurDistances);
IPR_ASSERT_SAME_FIELD(IPRBlurDistances, ipr::BlurDistances, first);
IPR_ASSERT_SAME_FIELD(IPRBlurDistances, ipr::BlurDistances, second);
IPR_ASSERT_SAME_FIELD(IPRBlurDistances, ipr::BlurDistances, third);
IPR_ASSERT_SAME_FIELD(IPRBlurDistances, ipr::BlurDistances, fourth);

IPR_ASSERT_SAME_LAYOUT(IPRBlurWidths, ipr::BlurWidths);
IPR_ASSERT_SAME_FIELD(IPRBlurWidths, ipr::BlurWidths, first);
IPR_ASSERT_SAME_FIELD(IPRBlurWidths, ipr::BlurWidths, second);
IPR_ASSERT_SAME_FIELD(IPRBlurWidths, ipr::BlurWidths, third);
IPR_ASSERT_SAME_FIELD(IPRBlurWidths, ipr::BlurWidths, fourth);

IPR_ASSERT_SAME_LAYOUT(IPRColorTransfer, ipr::ColorTransfer);
IPR_ASSERT_SAME_FIELD(IPRColorTransfer, ipr::ColorTransfer, white);
IPR_ASSERT_SAME_FIELD(IPRColorTransfer, ipr::ColorTransfer, black);
IPR_ASSERT_SAME_FIELD(IPRColorTransfer, ipr::ColorTransfer, saturation);

IPR_ASSERT_SAME_LAYOUT(IPRGlassInnerRefraction, ipr::GlassInnerRefraction);
IPR_ASSERT_SAME_FIELD(IPRGlassInnerRefraction, ipr::GlassInnerRefraction, amount);
IPR_ASSERT_SAME_FIELD(IPRGlassInnerRefraction, ipr::GlassInnerRefraction, height);

IPR_ASSERT_SAME_LAYOUT(IPRGlassOuterRefraction, ipr::GlassOuterRefraction);
IPR_ASSERT_SAME_FIELD(IPRGlassOuterRefraction, ipr::GlassOuterRefraction, amount);
IPR_ASSERT_SAME_FIELD(IPRGlassOuterRefraction, ipr::GlassOuterRefraction, height);
IPR_ASSERT_SAME_FIELD(IPRGlassOuterRefraction, ipr::GlassOuterRefraction, distances);
IPR_ASSERT_SAME_FIELD(IPRGlassOuterRefraction, ipr::GlassOuterRefraction, opacity);

IPR_ASSERT_SAME_LAYOUT(IPRGlassRingShadow, ipr::GlassRingShadow);
IPR_ASSERT_SAME_FIELD(IPRGlassRingShadow, ipr::GlassRingShadow, width);
IPR_ASSERT_SAME_FIELD(IPRGlassRingShadow, ipr::GlassRingShadow, blurRadius);
IPR_ASSERT_SAME_FIELD(IPRGlassRingShadow, ipr::GlassRingShadow, offset);
IPR_ASSERT_SAME_FIELD(IPRGlassRingShadow, ipr::GlassRingShadow, opacity);
IPR_ASSERT_SAME_FIELD(IPRGlassRingShadow, ipr::GlassRingShadow, mask);

IPR_ASSERT_SAME_LAYOUT(IPRGlassDropShadow, ipr::GlassDropShadow);
IPR_ASSERT_SAME_FIELD(IPRGlassDropShadow, ipr::GlassDropShadow, opacity);
IPR_ASSERT_SAME_FIELD(IPRGlassDropShadow, ipr::GlassDropShadow, radius);
IPR_ASSERT_SAME_FIELD(IPRGlassDropShadow, ipr::GlassDropShadow, offsetX);
IPR_ASSERT_SAME_FIELD(IPRGlassDropShadow, ipr::GlassDropShadow, offsetY);
IPR_ASSERT_SAME_FIELD(IPRGlassDropShadow, ipr::GlassDropShadow, color);

IPR_ASSERT_SAME_LAYOUT(IPRGlassBlurFill, ipr::GlassBlurFill);
IPR_ASSERT_SAME_FIELD(IPRGlassBlurFill, ipr::GlassBlurFill, radius);
IPR_ASSERT_SAME_FIELD(IPRGlassBlurFill, ipr::GlassBlurFill, darkenOpacity);
IPR_ASSERT_SAME_FIELD(IPRGlassBlurFill, ipr::GlassBlurFill, lightenOpacity);
IPR_ASSERT_SAME_FIELD(IPRGlassBlurFill, ipr::GlassBlurFill, normalOpacity);
IPR_ASSERT_SAME_LAYOUT(IPRGlassBlur, ipr::GlassBlur);
IPR_ASSERT_SAME_FIELD(IPRGlassBlur, ipr::GlassBlur, radius);
IPR_ASSERT_SAME_FIELD(IPRGlassBlur, ipr::GlassBlur, distances);
IPR_ASSERT_SAME_FIELD(IPRGlassBlur, ipr::GlassBlur, widths);

IPR_ASSERT_SAME_LAYOUT(IPRGlassFace, ipr::GlassFace);
IPR_ASSERT_SAME_FIELD(IPRGlassFace, ipr::GlassFace, colorTransfer);
IPR_ASSERT_SAME_FIELD(IPRGlassFace, ipr::GlassFace, fillColor);
IPR_ASSERT_SAME_FIELD(IPRGlassFace, ipr::GlassFace, opacity);
IPR_ASSERT_SAME_FIELD(IPRGlassFace, ipr::GlassFace, maxLuminanceComplement);

IPR_ASSERT_SAME_LAYOUT(IPRGlassBleed, ipr::GlassBleed);
IPR_ASSERT_SAME_FIELD(IPRGlassBleed, ipr::GlassBleed, amount);
IPR_ASSERT_SAME_FIELD(IPRGlassBleed, ipr::GlassBleed, height);
IPR_ASSERT_SAME_FIELD(IPRGlassBleed, ipr::GlassBleed, blurRadius);
IPR_ASSERT_SAME_FIELD(IPRGlassBleed, ipr::GlassBleed, opacity);
IPR_ASSERT_SAME_FIELD(IPRGlassBleed, ipr::GlassBleed, distances);
IPR_ASSERT_SAME_FIELD(IPRGlassBleed, ipr::GlassBleed, colorTransfer);
IPR_ASSERT_SAME_FIELD(IPRGlassBleed, ipr::GlassBleed, darkenBlend);

IPR_ASSERT_SAME_LAYOUT(IPRGlassHighlightResponse, ipr::GlassHighlightResponse);
IPR_ASSERT_SAME_FIELD(IPRGlassHighlightResponse, ipr::GlassHighlightResponse, amount);
IPR_ASSERT_SAME_FIELD(IPRGlassHighlightResponse, ipr::GlassHighlightResponse, height);
IPR_ASSERT_SAME_FIELD(IPRGlassHighlightResponse, ipr::GlassHighlightResponse, angle);
IPR_ASSERT_SAME_FIELD(IPRGlassHighlightResponse, ipr::GlassHighlightResponse, spread);
IPR_ASSERT_SAME_FIELD(IPRGlassHighlightResponse, ipr::GlassHighlightResponse, offset);
IPR_ASSERT_SAME_FIELD(IPRGlassHighlightResponse, ipr::GlassHighlightResponse, colorBias);
IPR_ASSERT_SAME_FIELD(IPRGlassHighlightResponse, ipr::GlassHighlightResponse, curvature);

#if CGFLOAT_IS_DOUBLE
IPR_ASSERT_SAME_LAYOUT(CATransform3D, ipr::Transform3D);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m11);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m12);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m13);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m14);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m21);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m22);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m23);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m24);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m31);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m32);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m33);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m34);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m41);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m42);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m43);
IPR_ASSERT_SAME_FIELD(CATransform3D, ipr::Transform3D, m44);
#endif

#undef IPR_ASSERT_SAME_LAYOUT
#undef IPR_ASSERT_SAME_FIELD

namespace ipr::bridge {

inline ipr::Transform3D cppTransform3D(CATransform3D value) {
    #if CGFLOAT_IS_DOUBLE
    return std::bit_cast<ipr::Transform3D>(value);
    #else
    return {
        value.m11, value.m12, value.m13, value.m14,
        value.m21, value.m22, value.m23, value.m24,
        value.m31, value.m32, value.m33, value.m34,
        value.m41, value.m42, value.m43, value.m44
    };
    #endif
}

inline CATransform3D objcTransform3D(const ipr::Transform3D &value) {
    #if CGFLOAT_IS_DOUBLE
    return std::bit_cast<CATransform3D>(value);
    #else
    return {
        static_cast<CGFloat>(value.m11), static_cast<CGFloat>(value.m12),
        static_cast<CGFloat>(value.m13), static_cast<CGFloat>(value.m14),
        static_cast<CGFloat>(value.m21), static_cast<CGFloat>(value.m22),
        static_cast<CGFloat>(value.m23), static_cast<CGFloat>(value.m24),
        static_cast<CGFloat>(value.m31), static_cast<CGFloat>(value.m32),
        static_cast<CGFloat>(value.m33), static_cast<CGFloat>(value.m34),
        static_cast<CGFloat>(value.m41), static_cast<CGFloat>(value.m42),
        static_cast<CGFloat>(value.m43), static_cast<CGFloat>(value.m44)
    };
    #endif
}

inline ipr::CornerRadii cppCornerRadii(IPRCornerRadii value) { return std::bit_cast<ipr::CornerRadii>(value); }
inline IPRCornerRadii objcCornerRadii(ipr::CornerRadii value) { return std::bit_cast<IPRCornerRadii>(value); }

inline ipr::Color cppColor(IPRColor value) { return std::bit_cast<ipr::Color>(value); }
inline IPRColor objcColor(ipr::Color value) { return std::bit_cast<IPRColor>(value); }

inline ipr::ColorMatrix cppColorMatrix(IPRColorMatrix value) { return std::bit_cast<ipr::ColorMatrix>(value); }
inline IPRColorMatrix objcColorMatrix(ipr::ColorMatrix value) { return std::bit_cast<IPRColorMatrix>(value); }

inline ipr::GlassInnerRefraction cppConfiguration(IPRGlassInnerRefraction value) { return std::bit_cast<ipr::GlassInnerRefraction>(value); }
inline IPRGlassInnerRefraction objcConfiguration(ipr::GlassInnerRefraction value) { return std::bit_cast<IPRGlassInnerRefraction>(value); }
inline ipr::GlassOuterRefraction cppConfiguration(IPRGlassOuterRefraction value) { return std::bit_cast<ipr::GlassOuterRefraction>(value); }
inline IPRGlassOuterRefraction objcConfiguration(ipr::GlassOuterRefraction value) { return std::bit_cast<IPRGlassOuterRefraction>(value); }
inline ipr::GlassRingShadow cppConfiguration(IPRGlassRingShadow value) { return std::bit_cast<ipr::GlassRingShadow>(value); }
inline IPRGlassRingShadow objcConfiguration(ipr::GlassRingShadow value) { return std::bit_cast<IPRGlassRingShadow>(value); }
inline ipr::GlassDropShadow cppConfiguration(IPRGlassDropShadow value) { return std::bit_cast<ipr::GlassDropShadow>(value); }
inline IPRGlassDropShadow objcConfiguration(ipr::GlassDropShadow value) { return std::bit_cast<IPRGlassDropShadow>(value); }
inline ipr::GlassBlurFill cppConfiguration(IPRGlassBlurFill value) { return std::bit_cast<ipr::GlassBlurFill>(value); }
inline IPRGlassBlurFill objcConfiguration(ipr::GlassBlurFill value) { return std::bit_cast<IPRGlassBlurFill>(value); }
inline ipr::GlassBlur cppConfiguration(IPRGlassBlur value) { return std::bit_cast<ipr::GlassBlur>(value); }
inline IPRGlassBlur objcConfiguration(ipr::GlassBlur value) { return std::bit_cast<IPRGlassBlur>(value); }
inline ipr::GlassFace cppConfiguration(IPRGlassFace value) { return std::bit_cast<ipr::GlassFace>(value); }
inline IPRGlassFace objcConfiguration(ipr::GlassFace value) { return std::bit_cast<IPRGlassFace>(value); }
inline ipr::GlassBleed cppConfiguration(IPRGlassBleed value) { return std::bit_cast<ipr::GlassBleed>(value); }
inline IPRGlassBleed objcConfiguration(ipr::GlassBleed value) { return std::bit_cast<IPRGlassBleed>(value); }

inline ipr::GlassHighlightResponse cppConfiguration(IPRGlassHighlightResponse value) { return std::bit_cast<ipr::GlassHighlightResponse>(value); }
inline IPRGlassHighlightResponse objcConfiguration(ipr::GlassHighlightResponse value) { return std::bit_cast<IPRGlassHighlightResponse>(value); }

} // namespace ipr::bridge
