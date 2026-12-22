//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRColorMatrixFilter.h"
#import "include/IPRColorAddFilter.h"
#import "include/IPRColorBrightnessFilter.h"
#import "include/IPRAlphaThresholdFilter.h"
#import "include/IPRAlphaSmoothThresholdFilter.h"
#import "include/IPRMultiplyColorFilter.h"
#import "include/IPRLuminanceCurveMapFilter.h"
#import "include/IPRLuminanceColorMapFilter.h"
#import "include/IPRChromaticAberrationFilter.h"
#import "include/IPROpacityPairFilter.h"
#import "include/IPRVibrantColorMatrixFilter.h"
#import "include/IPRVariableBlurFilter.h"
#import "include/IPRDisplacementMapFilter.h"
#import "include/IPRGlassBackgroundFilter.h"
#import "include/IPRGlassForegroundFilter.h"
#import "include/IPRLayerImageContent.h"
#import "Bridge/IPRLayer+Private.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#import "Bridge/Filters/IPRFilterBridge.h"
#import "Bridge/Contents/IPRLayerContentBridge.h"
#import "Bridge/Shapes/IPRShapeLayer+Private.h"
#include "Scene/BlurFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/ImageContent.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"

namespace {
/// A Core filter with no Objective-C class.
class UnknownFilter : public ipr::Filter {};
/// A Core content with no Objective-C class.
class UnknownContent : public ipr::LayerContent {
public:
    ipr::Size contentSize(double) override { return {1, 1}; }
};
} // namespace

@interface IPRProbingBlurFilter : IPRBlurFilter
@end
@implementation IPRProbingBlurFilter
- (IPRFilterOutput *)applyWithInputs:(IPRFilterInputs *)inputs context:(IPRRenderContext *)context {
    return [super applyWithInputs:inputs context:context];
}
@end

/// The tables joining Objective-C objects and Core models: one wrapper per model, one model per
/// external object, nil for types without a counterpart.
@interface IPRBridgeRegistryTests : XCTestCase
@end

@implementation IPRBridgeRegistryTests

- (void)testBuiltInFiltersRoundTripThroughTheirModels {
    NSArray<IPRBuiltInFilter *> *filters = @[
        [IPRGlassForegroundFilter new], [IPRDisplacementMapFilter new], [IPRBlurFilter new], [IPRVariableBlurFilter new], [IPRColorMatrixFilter new], [IPRColorAddFilter new], [IPRColorBrightnessFilter new], [IPRAlphaThresholdFilter new],
        [IPRAlphaSmoothThresholdFilter new], [IPRMultiplyColorFilter new], [IPRLuminanceCurveMapFilter new], [IPRLuminanceColorMapFilter new], [IPRChromaticAberrationFilter new], [IPROpacityPairFilter new], [IPRVibrantColorMatrixFilter new],
        [IPRGlassBackgroundFilter new],
    ];
    for (IPRBuiltInFilter *filter in filters) {
        XCTAssertTrue(ipr::bridge::isBuiltInFilter(filter), @"%@", filter);
        const auto model = ipr::bridge::filter(filter);
        XCTAssertEqual(model, [filter _cppFilter], @"%@", filter);
        XCTAssertEqual(ipr::bridge::filterBridge(model), filter, @"the live wrapper is returned");
    }
}

- (void)testCoreFilterGetsAWrapperOfItsClass {
    const auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(3);
    id<IPRFilter> wrapper = ipr::bridge::filterBridge(blur);
    XCTAssertTrue([wrapper isKindOfClass:IPRBlurFilter.class]);
    XCTAssertEqual([(IPRBlurFilter *)wrapper radius], 3);
    XCTAssertEqual([(IPRBuiltInFilter *)wrapper _cppFilter], blur);
    XCTAssertEqual(ipr::bridge::filterBridge(blur), wrapper, @"one wrapper per live model");
    XCTAssertNil(ipr::bridge::filterBridge(std::make_shared<UnknownFilter>()));
}

// Subclassing a built-in filter and overriding `applyWithInputs:context:` routes through the external path.
- (void)testSubclassOfABuiltInFilterIsExternal {
    IPRProbingBlurFilter *probe = [IPRProbingBlurFilter new];
    XCTAssertFalse(ipr::bridge::isBuiltInFilter(probe));
    const auto model = ipr::bridge::filter(probe);
    XCTAssertNotEqual(model, [probe _cppFilter], @"the external model forwards to the object");
    XCTAssertEqual(ipr::bridge::filterBridge(model), probe);
    XCTAssertEqual(model->inputMargin(), [probe inputMargin], @"inherited methods still answer");
}

- (void)testExternalFilterKeepsItsObject {
    IPRIdentityFilter *filter = [IPRIdentityFilter new];
    filter.inputMargin = 4;
    XCTAssertFalse(ipr::bridge::isBuiltInFilter(filter));
    const auto model = ipr::bridge::filter(filter);
    XCTAssertEqual(std::dynamic_pointer_cast<ipr::BlurFilter>(model), nullptr, @"an external filter is not a built-in model");
    XCTAssertEqual(model->inputMargin(), 4);
    XCTAssertEqual(ipr::bridge::filterBridge(model), filter);
}

- (void)testContentsRoundTrip {
    IPRLayerImageContent *image = [[IPRLayerImageContent alloc] initWithCGImage:nullptr];
    XCTAssertTrue(ipr::bridge::isBuiltInContent(image));
    const auto imageModel = ipr::bridge::content(image);
    XCTAssertNotEqual(std::dynamic_pointer_cast<ipr::ImageContent>(imageModel), nullptr);
    XCTAssertEqual(ipr::bridge::contentBridge(imageModel), image);

    IPRShapeLayer *shape = [IPRShapeLayer new];
    XCTAssertTrue([shape.content isKindOfClass:IPRShapeLayerContent.class]);
    XCTAssertTrue(ipr::bridge::isBuiltInContent(shape.content));
    XCTAssertEqual(ipr::bridge::content(shape.content), [shape _cppLayer]->content());
    XCTAssertEqual(ipr::bridge::contentBridge([shape _cppLayer]->content()), shape.content);

    IPRSDFLayer *field = [IPRSDFLayer new];
    XCTAssertNil(field.content, @"an SDF layer has no content object");
    XCTAssertEqual([field _cppLayer]->content(), nullptr);
    XCTAssertThrowsSpecificNamed(field.content = image, NSException, NSInvalidArgumentException, @"an SDF layer's content cannot be set");
    XCTAssertNil(field.content);

    IPRSolidColorContent *external = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(2, 2) color:IPRRed];
    XCTAssertFalse(ipr::bridge::isBuiltInContent(external));
    const auto externalModel = ipr::bridge::content(external);
    XCTAssertEqual(ipr::bridge::content(external), externalModel, @"one model per live external object");
    XCTAssertEqual(ipr::bridge::contentBridge(externalModel), external);
    XCTAssertNil(ipr::bridge::contentBridge(std::make_shared<UnknownContent>()));
}

// Legacy field filter and field content classes are not part of the SDF layer-effect API.
- (void)testRemovedFieldFiltersAndContentHaveNoClass {
    NSArray<NSString *> *removed = @[
        @"IPRSDFGenerationFilter", @"IPRSDFGlassDisplacementFilter", @"IPRSDFKeyFillHighlightFilter",
        @"IPRSDFVisualizationFilter", @"IPRSDFLayerContent",
    ];
    for (NSString *name in removed) {
        XCTAssertNil(NSClassFromString(name), @"%@", name);
    }
}

- (void)testCoreSDFLayersGetWrappersOfTheirClass {
    const auto element = std::make_shared<ipr::SDFElementLayer>();
    element->setOperation(ipr::SDFElementOperation::Subtraction);
    element->setGradientOvalization(0.75);
    element->setHitTestsAsFill(true);
    IPRLayer *wrapper = [IPRLayer _bridgeForCppLayer:element];
    XCTAssertEqual([wrapper class], IPRSDFElementLayer.class);
    XCTAssertEqual([wrapper _cppLayer], element);
    XCTAssertEqual([IPRLayer _bridgeForCppLayer:element], wrapper, @"one wrapper per live model");
    IPRSDFElementLayer *elementLayer = (IPRSDFElementLayer *)wrapper;
    XCTAssertEqual(elementLayer.operation, IPRSDFElementOperationSubtraction);
    XCTAssertEqual(elementLayer.gradientOvalization, 0.75);
    XCTAssertTrue(elementLayer.hitTestsAsFill);

    elementLayer.operation = IPRSDFElementOperationUnion;
    elementLayer.gradientOvalization = 0.25;
    elementLayer.hitTestsAsFill = NO;
    XCTAssertEqual(element->operation(), ipr::SDFElementOperation::Union);
    XCTAssertEqual(element->gradientOvalization(), 0.25);
    XCTAssertFalse(element->hitTestsAsFill());
    elementLayer.gradientOvalization = NAN;
    XCTAssertEqual(element->gradientOvalization(), 0, @"non-finite values are treated as zero");
    XCTAssertThrowsSpecificNamed(elementLayer.operation = (IPRSDFElementOperation)7, NSException, NSInvalidArgumentException);
    XCTAssertEqual(elementLayer.operation, IPRSDFElementOperationUnion);

    const auto field = std::make_shared<ipr::SDFLayer>();
    XCTAssertEqual([[IPRLayer _bridgeForCppLayer:field] class], IPRSDFLayer.class);
}

- (void)testSDFElementLayerDefaults {
    IPRSDFElementLayer *element = [IPRSDFElementLayer new];
    XCTAssertEqual(element.operation, IPRSDFElementOperationUnion);
    XCTAssertEqual(element.gradientOvalization, 0);
    XCTAssertFalse(element.hitTestsAsFill);
    XCTAssertNil(element.content, @"an element draws nothing itself");
    XCTAssertNotEqual(std::dynamic_pointer_cast<ipr::SDFElementLayer>([element _cppLayer]), nullptr);
}

- (void)testSDFLayerEffectDefaultsAndCopies {
    IPRSDFLayer *field = [IPRSDFLayer new];
    const auto model = std::static_pointer_cast<ipr::SDFLayer>([field _cppLayer]);
    XCTAssertEqual(field.smoothness, 0);
    XCTAssertEqual(field.gaussianRadius, 0);
    XCTAssertEqual(field.effectOffset, 0);
    XCTAssertEqual([field.effect class], IPRSDFVisualizationEffect.class, @"the default effect is the visualization");
    XCTAssertTrue(std::holds_alternative<ipr::SDFVisualizationEffect>(model->effect()));

    IPRSDFOutputEffect *output = [IPRSDFOutputEffect new];
    XCTAssertEqual(output.minimum, -10000);
    XCTAssertEqual(output.maximum, 100);
    output.minimum = -40;
    output.maximum = 12;
    field.effect = output;
    output.maximum = 99;
    XCTAssertEqual([field.effect class], IPRSDFOutputEffect.class);
    XCTAssertEqual(((IPRSDFOutputEffect *)field.effect).maximum, 12, @"the effect is copied on assignment");
    XCTAssertEqual(std::get<ipr::SDFOutputEffect>(model->effect()).minimum, -40);
    XCTAssertEqual(std::get<ipr::SDFOutputEffect>(model->effect()).maximum, 12);
    XCTAssertNotEqual(field.effect, field.effect, @"reading returns a new object");
    XCTAssertEqualObjects(field.effect, field.effect, @"equal to the effect in use");

    field.effect = nil;
    XCTAssertEqual([field.effect class], IPRSDFVisualizationEffect.class, @"nil restores the visualization");
    XCTAssertTrue(std::holds_alternative<ipr::SDFVisualizationEffect>(model->effect()));
}

- (void)testSDFEffectClassesMapToTheirKinds {
    IPRSDFLayer *field = [IPRSDFLayer new];
    const auto model = std::static_pointer_cast<ipr::SDFLayer>([field _cppLayer]);

    IPRSDFGlassDisplacementEffect *displacement = [IPRSDFGlassDisplacementEffect new];
    XCTAssertEqual(displacement.height, 20);
    XCTAssertEqual(displacement.curvature, 1);
    XCTAssertEqual(displacement.angle, 0);
    XCTAssertEqual(displacement.maskOffset, 0);
    displacement.height = 36;
    displacement.curvature = 0.5;
    displacement.angle = 0.25;
    displacement.maskOffset = -2;
    field.effect = displacement;
    XCTAssertEqual([field.effect class], IPRSDFGlassDisplacementEffect.class);
    XCTAssertEqualObjects(field.effect, displacement);
    const auto &displacementModel = std::get<ipr::SDFGlassDisplacementEffect>(model->effect());
    XCTAssertEqual(displacementModel.height, 36);
    XCTAssertEqual(displacementModel.curvature, 0.5);
    XCTAssertEqual(displacementModel.angle, 0.25);
    XCTAssertEqual(displacementModel.maskOffset, -2);

    IPRSDFKeyFillHighlightEffect *highlight = [IPRSDFKeyFillHighlightEffect new];
    const ipr::SDFKeyFillHighlightEffect defaults;
    XCTAssertTrue(IPRColorEqualToColor(highlight.keyColor, IPRColorMake(1, 1, 1, 1)));
    XCTAssertEqual(highlight.keyHeightScale, defaults.keyHeightScale);
    XCTAssertEqual(highlight.keyHeightOffset, defaults.keyHeightOffset);
    XCTAssertEqual(highlight.keySpreadScale, defaults.keySpreadScale);
    XCTAssertEqual(highlight.keySpreadOffset, defaults.keySpreadOffset);
    XCTAssertTrue(IPRColorEqualToColor(highlight.fillColor, IPRColorMake(1, 1, 1, 1)));
    XCTAssertEqual(highlight.fillHeightScale, defaults.fillHeightScale);
    XCTAssertEqual(highlight.fillHeightOffset, defaults.fillHeightOffset);
    XCTAssertEqual(highlight.fillSpreadScale, defaults.fillSpreadScale);
    XCTAssertEqual(highlight.fillSpreadOffset, defaults.fillSpreadOffset);
    XCTAssertEqual(highlight.keyHeight, 20);
    XCTAssertEqual(highlight.keyAngle, defaults.keyAngle);
    XCTAssertEqual(highlight.keySpread, defaults.keySpread);
    XCTAssertEqual(highlight.keyAmount, 0.5);
    XCTAssertEqual(highlight.fillHeight, 20);
    XCTAssertEqual(highlight.fillAngle, defaults.fillAngle);
    XCTAssertEqual(highlight.fillSpread, defaults.fillSpread);
    XCTAssertEqual(highlight.fillAmount, 0.5);
    XCTAssertEqual(highlight.diffuseHeightScale, 0);
    XCTAssertEqual(highlight.diffuseAmountScale, 0);
    XCTAssertEqual(highlight.diffuseSpreadScale, 0);
    XCTAssertEqual(highlight.curvature, 1);
    XCTAssertFalse(highlight.isGlobal);
    highlight.keyColor = IPRColorMake(0.25f, 0.5f, 0.75f, 1);
    highlight.keyHeight = 12;
    highlight.fillAmount = 0.125;
    highlight.diffuseSpreadScale = 2;
    highlight.global = YES;
    field.effect = highlight;
    XCTAssertEqual([field.effect class], IPRSDFKeyFillHighlightEffect.class);
    XCTAssertEqualObjects(field.effect, highlight);
    const auto &highlightModel = std::get<ipr::SDFKeyFillHighlightEffect>(model->effect());
    XCTAssertEqual(highlightModel.keyColor.red, 0.25f);
    XCTAssertEqual(highlightModel.keyHeight, 12);
    XCTAssertEqual(highlightModel.fillAmount, 0.125);
    XCTAssertEqual(highlightModel.diffuseSpreadScale, 2);
    XCTAssertTrue(highlightModel.global);

    field.effect = [IPRSDFVisualizationEffect new];
    XCTAssertEqual([field.effect class], IPRSDFVisualizationEffect.class);
    XCTAssertTrue(std::holds_alternative<ipr::SDFVisualizationEffect>(model->effect()));
    XCTAssertNotEqualObjects([IPRSDFOutputEffect new], [IPRSDFVisualizationEffect new], @"effects of different classes differ");
}

- (void)testValueTypesConvertFieldForField {
    IPRColorMatrixFilter *colorMatrix = [IPRColorMatrixFilter new];
    IPRColorMatrix matrix = {
        1, 2, 3, 4, 5,
        6, 7, 8, 9, 10,
        11, 12, 13, 14, 15,
        16, 17, 18, 19, 20,
    };
    colorMatrix.colorMatrix = matrix;
    XCTAssertTrue(IPRColorMatrixEqualToMatrix(colorMatrix.colorMatrix, matrix));

    IPRColorAddFilter *colorAdd = [IPRColorAddFilter new];
    colorAdd.color = IPRColorMake(0.5f, 0.25f, 0.125f, 0.75f);
    XCTAssertTrue(IPRColorEqualToColor(colorAdd.color, IPRColorMake(0.5f, 0.25f, 0.125f, 0.75f)));
    IPRColorBrightnessFilter *brightness = [IPRColorBrightnessFilter new];
    brightness.amount = -0.375;
    XCTAssertEqual(brightness.amount, -0.375);
    IPRAlphaThresholdFilter *threshold = [IPRAlphaThresholdFilter new];
    threshold.amount = 0.625;
    threshold.color = IPRColorMake(0.2f, 0.4f, 0.6f, 0.8f);
    XCTAssertEqual(threshold.amount, 0.625);
    XCTAssertTrue(IPRColorEqualToColor(threshold.color, IPRColorMake(0.2f, 0.4f, 0.6f, 0.8f)));
    IPRAlphaSmoothThresholdFilter *smooth = [IPRAlphaSmoothThresholdFilter new];
    smooth.start = 0.125;
    smooth.end = 0.875;
    smooth.amount = 0.375;
    smooth.color = IPRColorMake(0.8f, 0.6f, 0.4f, 0.2f);
    XCTAssertEqual(smooth.start, 0.125);
    XCTAssertEqual(smooth.end, 0.875);
    XCTAssertEqual(smooth.amount, 0.375);
    XCTAssertTrue(IPRColorEqualToColor(smooth.color, IPRColorMake(0.8f, 0.6f, 0.4f, 0.2f)));
    IPRMultiplyColorFilter *multiply = [IPRMultiplyColorFilter new];
    multiply.color = IPRColorMake(0.1f, 0.3f, 0.5f, 0.7f);
    XCTAssertTrue(IPRColorEqualToColor(multiply.color, IPRColorMake(0.1f, 0.3f, 0.5f, 0.7f)));
    IPRVibrantColorMatrixFilter *vibrant = [IPRVibrantColorMatrixFilter new];
    vibrant.colorMatrix = matrix;
    vibrant.clampLimit = 1.25;
    vibrant.preservesHue = YES;
    XCTAssertFalse(vibrant.backdropAware);
    vibrant.backdropAware = YES;
    XCTAssertTrue(IPRColorMatrixEqualToMatrix(vibrant.colorMatrix, matrix));
    XCTAssertEqual(vibrant.clampLimit, 1.25);
    XCTAssertTrue(vibrant.preservesHue);
    XCTAssertTrue(vibrant.backdropAware);
    XCTAssertEqual(vibrant.sourceLayers.count, 0u);
    IPRLayer *mask = [IPRLayer new];
    IPRVariableBlurFilter *variableBlur = [IPRVariableBlurFilter new];
    XCTAssertEqual(variableBlur.radius, 8);
    XCTAssertEqual(variableBlur.inputMargin, 0, @"the blur reads only its input");
    XCTAssertFalse(variableBlur.normalizesEdges);
    XCTAssertFalse(variableBlur.fade);
    variableBlur.radius = 5.5;
    variableBlur.normalizesEdges = YES;
    variableBlur.fade = YES;
    variableBlur.mask = mask;
    XCTAssertEqual(variableBlur.radius, 5.5);
    XCTAssertEqual(variableBlur.inputMargin, 0);
    XCTAssertTrue(variableBlur.normalizesEdges);
    XCTAssertTrue(variableBlur.fade);
    XCTAssertEqual(variableBlur.mask, mask);
    XCTAssertEqualObjects(variableBlur.sourceLayers, @[ mask ]);
    XCTAssertTrue(CGRectEqualToRect([variableBlur outputBoundsForInputBounds:CGRectMake(1, 2, 3, 4)], CGRectMake(1, 2, 3, 4)), @"the output does not grow");
    variableBlur.radius = -2;
    XCTAssertEqual(variableBlur.radius, 0);
    variableBlur.mask = nil;
    XCTAssertNil(variableBlur.mask);
    XCTAssertEqual(variableBlur.sourceLayers.count, 0u);

    IPRGlassBackgroundFilter *glass = [IPRGlassBackgroundFilter new];
    IPRGlassOuterRefraction outer = {2, 3, {-4, 5}, 0.5};
    glass.outerRefraction = outer;
    XCTAssertEqual(glass.outerRefraction.amount, 2);
    XCTAssertEqual(glass.outerRefraction.height, 3);
    XCTAssertEqual(glass.outerRefraction.distances.start, -4);
    XCTAssertEqual(glass.outerRefraction.distances.end, 5);
    XCTAssertEqual(glass.outerRefraction.opacity, 0.5);
    IPRGlassBlur blur = {6, {-7, -6, -5, -4}, {0.1f, 0.2f, 0.3f, 0.4f}};
    glass.blur = blur;
    XCTAssertEqual(glass.blur.radius, 6);
    XCTAssertEqual(glass.blur.distances.third, -5);
    XCTAssertEqual(glass.blur.widths.fourth, 0.4f);
    IPRGlassFace face = {{0.9f, 0.1f, 1.1f}, {0.2f, 0.3f, 0.4f, 0.5f}, 0.75};
    glass.face = face;
    XCTAssertEqual(glass.face.colorTransfer.saturation, 1.1f);
    XCTAssertTrue(IPRColorEqualToColor(glass.face.fillColor, IPRColorMake(0.2f, 0.3f, 0.4f, 0.5f)));
    XCTAssertEqual(glass.face.opacity, 0.75);
    IPRGlassBleed bleed = {1, 2, 3, 0.25, {4, 5}, {0.6f, 0.7f, 0.8f}, false};
    glass.bleed = bleed;
    XCTAssertEqual(glass.bleed.blurRadius, 3);
    XCTAssertEqual(glass.bleed.opacity, 0.25);
    XCTAssertEqual(glass.bleed.distances.end, 5);
    XCTAssertEqual(glass.bleed.colorTransfer.black, 0.7f);
    XCTAssertFalse(glass.bleed.darkenBlend);
}

@end
