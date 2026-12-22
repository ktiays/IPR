//
//  Created by ktiays on 2025/10/29.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#import "Bridge/IPRLayer+Private.h"
#import "Bridge/Filters/IPRFilterBridge.h"
#import "Bridge/Contents/IPRLayerContentBridge.h"
#import "Bridge/Contents/IPRLayerContent+Private.h"
#import "include/IPRSDFLayer.h"
#include "Scene/SDFLayer.h"
#import "include/IPRSDFElementLayer.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/PortalLayer.h"
#import "include/IPRPortalLayer.h"
#include "Scene/ShapeLayer.h"
#include "Scene/BackdropLayer.h"
#import "include/IPRBackdropLayer.h"
#include "Scene/GradientLayer.h"
#import "include/IPRGradientLayer.h"
#import "include/IPRShapeLayer.h"
#include "Metal/Geometry.h"
#import "Bridge/IPRValueBridge.h"
#import "Bridge/Shapes/IPRPath+Private.h"
#include "Bridge/DiagnosticSink.h"
#include <array>
#include <stdexcept>

static_assert(static_cast<unsigned>(ipr::ContentGravity::Bottom) == IPRLayerContentGravityBottom);
static_assert(static_cast<unsigned>(ipr::ContentGravity::BottomLeft) == IPRLayerContentGravityBottomLeft);
static_assert(static_cast<unsigned>(ipr::ContentGravity::BottomRight) == IPRLayerContentGravityBottomRight);
static_assert(static_cast<unsigned>(ipr::ContentGravity::Center) == IPRLayerContentGravityCenter);
static_assert(static_cast<unsigned>(ipr::ContentGravity::Left) == IPRLayerContentGravityLeft);
static_assert(static_cast<unsigned>(ipr::ContentGravity::Resize) == IPRLayerContentGravityResize);
static_assert(static_cast<unsigned>(ipr::ContentGravity::ResizeAspect) == IPRLayerContentGravityResizeAspect);
static_assert(static_cast<unsigned>(ipr::ContentGravity::ResizeAspectFill) == IPRLayerContentGravityResizeAspectFill);
static_assert(static_cast<unsigned>(ipr::ContentGravity::Right) == IPRLayerContentGravityRight);
static_assert(static_cast<unsigned>(ipr::ContentGravity::Top) == IPRLayerContentGravityTop);
static_assert(static_cast<unsigned>(ipr::ContentGravity::TopLeft) == IPRLayerContentGravityTopLeft);
static_assert(static_cast<unsigned>(ipr::ContentGravity::TopRight) == IPRLayerContentGravityTopRight);

static_assert(static_cast<unsigned>(ipr::LayerProperty::None) == IPRLayerPropertyNone);
static_assert(static_cast<unsigned>(ipr::LayerProperty::Bounds) == IPRLayerPropertyBounds);
static_assert(static_cast<unsigned>(ipr::LayerProperty::Position) == IPRLayerPropertyPosition);
static_assert(static_cast<unsigned>(ipr::LayerProperty::AnchorPoint) == IPRLayerPropertyAnchorPoint);
static_assert(static_cast<unsigned>(ipr::LayerProperty::Transform) == IPRLayerPropertyTransform);
static_assert(static_cast<unsigned>(ipr::LayerProperty::Opacity) == IPRLayerPropertyOpacity);
static_assert(static_cast<unsigned>(ipr::LayerProperty::CornerRadii) == IPRLayerPropertyCornerRadii);
static_assert(static_cast<unsigned>(ipr::LayerProperty::CornerCurve) == IPRLayerPropertyCornerCurve);
static_assert(static_cast<unsigned>(ipr::LayerProperty::ClipToBounds) == IPRLayerPropertyClipToBounds);
static_assert(static_cast<unsigned>(ipr::LayerProperty::CompositesInParent) == IPRLayerPropertyCompositesInParent);
static_assert(static_cast<unsigned>(ipr::LayerProperty::CompositingMode) == IPRLayerPropertyCompositingMode);
static_assert(static_cast<unsigned>(ipr::LayerProperty::IsolatesCompositing) == IPRLayerPropertyIsolatesCompositing);
static_assert(static_cast<unsigned>(ipr::LayerProperty::ContentGravity) == IPRLayerPropertyContentGravity);
static_assert(static_cast<unsigned>(ipr::LayerProperty::MinificationFilter) == IPRLayerPropertyMinificationFilter);
static_assert(static_cast<unsigned>(ipr::LayerProperty::MagnificationFilter) == IPRLayerPropertyMagnificationFilter);
static_assert(static_cast<unsigned>(ipr::LayerProperty::MeshTransform) == IPRLayerPropertyMeshTransform);
static_assert(static_cast<unsigned>(ipr::ContentFilter::Linear) == IPRLayerContentFilterLinear);
static_assert(static_cast<unsigned>(ipr::ContentFilter::Nearest) == IPRLayerContentFilterNearest);
static_assert(static_cast<unsigned>(ipr::ContentFilter::Trilinear) == IPRLayerContentFilterTrilinear);
static_assert(static_cast<unsigned>(ipr::LayerProperty::All) == IPRLayerPropertyAll);

static NSString *_layerPointDescription(CGPoint point) {
    return [NSString stringWithFormat:@"CGPoint (x: %.2lf, y: %.2lf)", point.x, point.y];
}

static NSString *_layerRectDescription(CGRect rect) {
    return [NSString stringWithFormat:@"CGRect (x: %.2lf, y: %.2lf, width: %.2lf, height: %.2lf)", CGRectGetMinX(rect), CGRectGetMinY(rect), CGRectGetWidth(rect), CGRectGetHeight(rect)];
}

namespace {
struct LayerBridgeEntry {
    Class bridgeClass;
    bool (*matches)(const ipr::Layer &layer);
};

template <typename Model>
bool matchesLayer(const ipr::Layer &layer) {
    return dynamic_cast<const Model *>(&layer) != nullptr;
}

/// Most derived first: the first matching row wins. A plain `ipr::Layer` gets `IPRLayer`.
const std::array<LayerBridgeEntry, 6> &builtInLayers() {
    static const std::array<LayerBridgeEntry, 6> entries = {{
        {IPRPortalLayer.class, matchesLayer<ipr::PortalLayer>},
        {IPRBackdropLayer.class, matchesLayer<ipr::BackdropLayer>},
        {IPRShapeLayer.class, matchesLayer<ipr::ShapeLayer>},
        {IPRGradientLayer.class, matchesLayer<ipr::GradientLayer>},
        {IPRSDFLayer.class, matchesLayer<ipr::SDFLayer>},
        {IPRSDFElementLayer.class, matchesLayer<ipr::SDFElementLayer>},
    }};
    return entries;
}
} // namespace

// Wrapper identity is Apple bridge state; the authoritative hierarchy lives in C++.
static NSMapTable<NSValue *, IPRLayer *> *layerBridges() {
    static NSMapTable<NSValue *, IPRLayer *> *bridges;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        bridges = [NSMapTable strongToWeakObjectsMapTable];
    });
    return bridges;
}

@implementation IPRLayer {
    /// Requests made while no renderer was reachable; forwarded when the layer is attached.
    std::vector<IPRLayer *> _sublayerBridges;
    /// The mask's wrapper, retained as the sublayers' are.
    IPRLayer *_maskBridge;
    id<IPRLayerContent> _content;
    std::weak_ptr<ipr::LayerContent> _contentBridgeCore;
    NSArray<id<IPRFilter>> *_filters;
    BOOL _publishingCoreContentChange;
    CGColorRef _shadowColorBridge;
    std::optional<ipr::Color> _shadowColorBridgeValue;
}

- (void)matchProperties:(IPRLayerProperty)properties fromLayer:(IPRLayer *)source {
    try {
        _coreLayer->setPropertyMatch(source ? [source _cppLayer] : nullptr, static_cast<ipr::LayerProperty>(properties));
    } catch (const std::invalid_argument &error) {
        [NSException raise:NSInvalidArgumentException format:@"%s", error.what()];
    }
}

- (void)removePropertyMatches:(IPRLayerProperty)properties {
    try {
        _coreLayer->removePropertyMatches(static_cast<ipr::LayerProperty>(properties));
    } catch (const std::invalid_argument &error) {
        [NSException raise:NSInvalidArgumentException format:@"%s", error.what()];
    }
}

- (IPRLayer *)propertyMatchSource:(IPRLayerProperty)property {
    try {
        return [IPRLayer _bridgeForCppLayer:_coreLayer->propertyMatchSource(static_cast<ipr::LayerProperty>(property))];
    } catch (const std::invalid_argument &error) {
        [NSException raise:NSInvalidArgumentException format:@"%s", error.what()];
        return nil;
    }
}

- (instancetype)init {
    return [self _initWithCppLayer:std::make_shared<ipr::Layer>()];
}

+ (IPRLayer *)_existingBridgeForCppLayer:(const ipr::Layer *)layer {
    NSMapTable *bridges = layerBridges();
    @synchronized (bridges) {
        return [bridges objectForKey:[NSValue valueWithPointer:layer]];
    }
}

+ (IPRLayer *)_bridgeForCppLayer:(std::shared_ptr<ipr::Layer>)layer {
    if (!layer) {
        return nil;
    }
    NSMapTable *bridges = layerBridges();
    @synchronized (bridges) {
        IPRLayer *bridge = [bridges objectForKey:[NSValue valueWithPointer:layer.get()]];
        if (bridge) {
            return bridge;
        }
        Class bridgeClass = IPRLayer.class;
        for (const auto &entry : builtInLayers()) {
            if (entry.matches(*layer)) {
                bridgeClass = entry.bridgeClass;
                break;
            }
        }
        return [[bridgeClass alloc] _initWithCppLayer:std::move(layer)];
    }
}

- (instancetype)_initWithCppLayer:(std::shared_ptr<ipr::Layer>)layer {
    self = [super init];
    if (self) {
        ipr::bridge::installSystemLogSink();
        _coreLayer = std::move(layer);
        NSMapTable *bridges = layerBridges();
        @synchronized (bridges) {
            [bridges setObject:self forKey:[NSValue valueWithPointer:_coreLayer.get()]];
        }
        __weak IPRLayer *weakSelf = self;
        _coreLayer->addChangeObserver((__bridge const void *)self, [weakSelf](ipr::LayerChange change) {
            IPRLayer *bridge = weakSelf;
            if (!bridge) {
                return;
            }
            if (change == ipr::LayerChange::Content) {
                [bridge _contentDidChangeFromCore];
                return;
            }
            if (change == ipr::LayerChange::Filters) {
                const auto &filters = bridge->_coreLayer->filters();
                bool matches = bridge->_filters.count == filters.size();
                for (size_t index = 0; matches && index < filters.size(); ++index) {
                    matches = bridge->_filters[index] == ipr::bridge::filterBridge(filters[index]);
                }
                if (!matches) {
                    bridge->_filters = nil;
                }
            }
            if (change == ipr::LayerChange::Hierarchy) {
                [bridge _updateSublayerBridges];
            }
        });
        [self _updateSublayerBridges];
    }
    return self;
}

- (void)_updateSublayerBridges {
    std::vector<IPRLayer *> bridges;
    for (const auto &child : _coreLayer->sublayers()) {
        bridges.push_back([IPRLayer _bridgeForCppLayer:child]);
    }
    _sublayerBridges = std::move(bridges);
    const auto &mask = _coreLayer->mask();
    _maskBridge = mask ? [IPRLayer _bridgeForCppLayer:mask] : nil;
}

- (const std::vector<IPRLayer *> &)_sublayers {
    return _sublayerBridges;
}

- (std::shared_ptr<ipr::Layer>)_cppLayer {
    return _coreLayer;
}

- (void)dealloc {
    CGColorRelease(_shadowColorBridge);
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    NSMapTable *bridges = layerBridges();
    @synchronized (bridges) {
        IPRLayer *current = [bridges objectForKey:[NSValue valueWithPointer:_coreLayer.get()]];
        if (!current || current == self) {
            [bridges removeObjectForKey:[NSValue valueWithPointer:_coreLayer.get()]];
        }
    }
    _coreLayer->removeChangeObserver((__bridge const void *)self);
}

- (NSString *)description {
    NSMutableArray *components = [NSMutableArray array];
    auto addressInfo = [NSString stringWithFormat:@"%@: %p", NSStringFromClass([self class]), self];
    [components addObject:addressInfo];
    if (self.name != nil) {
        auto nameInfo = [NSString stringWithFormat:@"name: \"%@\"", self.name];
        [components addObject:nameInfo];
    }
    auto frameInfo = [NSString stringWithFormat:@"frame: %@", _layerRectDescription(self.frame)];
    [components addObject:frameInfo];

    auto positionInfo = [NSString stringWithFormat:@"position: %@", _layerPointDescription(self.position)];
    [components addObject:positionInfo];

    auto boundsInfo = [NSString stringWithFormat:@"bounds: %@", _layerRectDescription(self.bounds)];
    [components addObject:boundsInfo];

    if (_content != nil) {
        auto contentInfo = [NSString stringWithFormat:@"content: %@", _content];
        [components addObject:contentInfo];
    }

    return [NSString stringWithFormat:@"<%@>", [components componentsJoinedByString:@"; "]];
}

- (id<IPRLayerContent>)content {
    _content = ipr::bridge::contentBridge(_coreLayer->content());
    _contentBridgeCore = _coreLayer->content();
    return _content;
}

- (NSString *)name {
    const auto &name = _coreLayer->name();
    return name ? [[NSString alloc] initWithBytes:name->data() length:name->size() encoding:NSUTF8StringEncoding] : nil;
}

- (void)setName:(NSString *)name {
    _coreLayer->setName(name ? std::optional<std::string>(std::string(name.UTF8String, [name lengthOfBytesUsingEncoding:NSUTF8StringEncoding])) : std::nullopt);
}

- (void)setContent:(id<IPRLayerContent>)content {
    if (self.content == content) {
        return;
    }
    const auto native = ipr::bridge::content(content);
    try {
        _coreLayer->setContent(native);
    } catch (const std::invalid_argument &error) {
        @throw [NSException exceptionWithName:NSInvalidArgumentException reason:@(error.what()) userInfo:nil];
    }
    _content = content;
    _contentBridgeCore = native;
}

- (NSArray<id<IPRFilter>> *)filters {
    const auto &filters = _coreLayer->filters();
    bool matches = _filters.count == filters.size();
    for (size_t index = 0; matches && index < filters.size(); ++index) {
        matches = _filters[index] == ipr::bridge::filterBridge(filters[index]);
    }
    if (!matches) {
        NSMutableArray *values = [NSMutableArray arrayWithCapacity:filters.size()];
        for (const auto &filter : filters) {
            id<IPRFilter> bridge = ipr::bridge::filterBridge(filter);
            if (bridge) {
                [values addObject:bridge];
            }
        }
        _filters = [values copy];
    }
    return _filters;
}

- (void)setFilters:(NSArray<id<IPRFilter>> *)filters {
    _filters = [filters copy];
    std::vector<std::shared_ptr<ipr::Filter>> values;
    for (id<IPRFilter> filter in _filters) {
        values.push_back(ipr::bridge::filter(filter));
    }
    _coreLayer->setFilters(std::move(values));
}

- (BOOL)compositesInParent {
    return _coreLayer->compositesInParent();
}

- (void)setCompositesInParent:(BOOL)value {
    _coreLayer->setCompositesInParent(value);
}

- (IPRCompositingMode)compositingMode {
    switch (_coreLayer->compositingMode()) {
        case ipr::CompositingMode::SourceOver:
            return IPRCompositingModeSourceOver;
        case ipr::CompositingMode::DestinationOut:
            return IPRCompositingModeDestinationOut;
        case ipr::CompositingMode::DestinationIn:
            return IPRCompositingModeDestinationIn;
        case ipr::CompositingMode::Multiply:
            return IPRCompositingModeMultiply;
    }
}

- (void)setCompositingMode:(IPRCompositingMode)mode {
    switch (mode) {
        case IPRCompositingModeSourceOver:
            _coreLayer->setCompositingMode(ipr::CompositingMode::SourceOver);
            break;
        case IPRCompositingModeDestinationOut:
            _coreLayer->setCompositingMode(ipr::CompositingMode::DestinationOut);
            break;
        case IPRCompositingModeDestinationIn:
            _coreLayer->setCompositingMode(ipr::CompositingMode::DestinationIn);
            break;
        case IPRCompositingModeMultiply:
            _coreLayer->setCompositingMode(ipr::CompositingMode::Multiply);
            break;
        default:
            [NSException raise:NSInvalidArgumentException format:@"Invalid compositing mode"];
    }
}

- (BOOL)isolatesCompositing {
    return _coreLayer->isolatesCompositing();
}

- (void)setIsolatesCompositing:(BOOL)isolates {
    _coreLayer->setIsolatesCompositing(isolates);
}

- (BOOL)allowsGroupBlending {
    return _coreLayer->allowsGroupBlending();
}

- (void)setAllowsGroupBlending:(BOOL)allowsGroupBlending {
    _coreLayer->setAllowsGroupBlending(allowsGroupBlending);
}

- (IPRLayer *)mask {
    const auto &mask = _coreLayer->mask();
    return mask ? [IPRLayer _bridgeForCppLayer:mask] : nil;
}

- (void)setMask:(IPRLayer *)mask {
    try {
        _coreLayer->setMask(mask ? mask->_coreLayer : nullptr);
    } catch (const std::invalid_argument &error) {
        @throw [NSException exceptionWithName:NSInvalidArgumentException reason:@(error.what()) userInfo:nil];
    }
}

- (BOOL)invertsMask {
    return _coreLayer->invertsMask();
}

- (void)setInvertsMask:(BOOL)inverts {
    _coreLayer->setInvertsMask(inverts);
}

- (CGFloat)opacity {
    return _coreLayer->opacity();
}

- (void)setOpacity:(CGFloat)opacity {
    _coreLayer->setOpacity(opacity);
}

- (float)shadowOpacity {
    return _coreLayer->shadowOpacity();
}

- (void)setShadowOpacity:(float)value {
    _coreLayer->setShadowOpacity(value);
}

- (CGColorRef)shadowColor {
    const auto &value = _coreLayer->shadowColor();
    if (value == _shadowColorBridgeValue) {
        return _shadowColorBridge;
    }
    _shadowColorBridgeValue = value;
    CGColorRelease(_shadowColorBridge);
    _shadowColorBridge = nullptr;
    if (const auto &color = _coreLayer->shadowColor()) {
        CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceExtendedSRGB);
        const CGFloat components[] = {color->red, color->green, color->blue, color->alpha};
        _shadowColorBridge = CGColorCreate(space, components);
        CGColorSpaceRelease(space);
    }
    return _shadowColorBridge;
}

- (void)setShadowColor:(CGColorRef)value {
    if (!value) {
        _coreLayer->setShadowColor(std::nullopt);
        return;
    }
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceExtendedSRGB);
    CGColorRef converted =
        CGColorCreateCopyByMatchingToColorSpace(space, kCGRenderingIntentDefault, value, nullptr);
    CGColorSpaceRelease(space);
    if (converted) {
        const CGFloat *components = CGColorGetComponents(converted);
        _coreLayer->setShadowColor(
            ipr::Color{(float)components[0], (float)components[1], (float)components[2], (float)components[3]}
        );
        CGColorRelease(converted);
    }
}

- (CGSize)shadowOffset {
    const auto value = _coreLayer->shadowOffset();
    return CGSizeMake(value.x, value.y);
}

- (void)setShadowOffset:(CGSize)value {
    _coreLayer->setShadowOffset({value.width, value.height});
}

- (CGFloat)shadowRadius {
    return _coreLayer->shadowRadius();
}

- (void)setShadowRadius:(CGFloat)value {
    _coreLayer->setShadowRadius(value);
}

- (IPRPath *)shadowPath {
    const auto &data = _coreLayer->shadowPath();
    return data ? [IPRPath _pathWithData:*data] : nil;
}

- (void)setShadowPath:(IPRPath *)value {
    _coreLayer->setShadowPath(value ? std::optional<ipr::path::Data>{[value _data]} : std::nullopt);
}

- (BOOL)shadowPathIsBounds {
    return _coreLayer->shadowPathIsBounds();
}

- (void)setShadowPathIsBounds:(BOOL)value {
    _coreLayer->setShadowPathIsBounds(value);
}

- (BOOL)invertsShadow {
    return _coreLayer->invertsShadow();
}

- (void)setInvertsShadow:(BOOL)value {
    _coreLayer->setInvertsShadow(value);
}

- (BOOL)punchoutShadow {
    return _coreLayer->punchoutShadow();
}

- (void)setPunchoutShadow:(BOOL)value {
    _coreLayer->setPunchoutShadow(value);
}

- (CGFloat)contentsScale {
    return _coreLayer->contentsScale();
}

- (void)setContentsScale:(CGFloat)value {
    _coreLayer->setContentsScale(value);
}

- (void)_contentDidChangeNotification:(NSNotification *)notification {
    if (_publishingCoreContentChange) {
        // The engine raised this change itself; only the wrapper state needs refreshing.
        [self _refreshContentBridge];
        return;
    }
    if ([notification.userInfo[IPRContentLayoutOnlyKey] boolValue]) {
        [self _setNeedsLayout];
    } else {
        [self _setNeedsContentUpdate];
    }
}

- (void)addSublayer:(__kindof IPRLayer *)sublayer {
    try {
        _coreLayer->addSublayer(sublayer ? sublayer->_coreLayer : nullptr);
    } catch (const std::invalid_argument &error) {
        @throw [NSException exceptionWithName:NSInvalidArgumentException reason:@(error.what()) userInfo:nil];
    }
}

- (IPRLayer *)superlayer {
    auto *parent = _coreLayer->superlayer();
    return parent ? [IPRLayer _bridgeForCppLayer:parent->shared_from_this()] : nil;
}

- (void)removeFromSuperlayer {
    _coreLayer->removeFromSuperlayer();
}

- (void)setBounds:(CGRect)bounds {
    if (CGRectEqualToRect(self.bounds, bounds)) {
        return;
    }
    _coreLayer->setBounds(ipr::metal::rect(bounds));
}

- (CGRect)bounds {
    const auto &bounds = _coreLayer->bounds();
    return CGRectMake(bounds.origin.x, bounds.origin.y, bounds.size.width, bounds.size.height);
}

- (CGPoint)position {
    const auto position = _coreLayer->position();
    return CGPointMake(position.x, position.y);
}

- (void)setPosition:(CGPoint)position {
    _coreLayer->setPosition({position.x, position.y});
}

- (void)setFrame:(CGRect)frame {
    try {
        _coreLayer->setFrame(ipr::metal::rect(frame));
    } catch (const std::invalid_argument &error) {
        @throw [NSException exceptionWithName:NSInvalidArgumentException reason:@(error.what()) userInfo:nil];
    }
}

- (CGRect)frame {
    return ipr::metal::frameForLayer(*_coreLayer);
}

- (CGPoint)anchorPoint {
    const auto anchorPoint = _coreLayer->anchorPoint();
    return CGPointMake(anchorPoint.x, anchorPoint.y);
}

- (void)setAnchorPoint:(CGPoint)anchorPoint {
    try {
        _coreLayer->setAnchorPoint({anchorPoint.x, anchorPoint.y});
    } catch (const std::invalid_argument &error) {
        @throw [NSException exceptionWithName:NSInvalidArgumentException reason:@(error.what()) userInfo:nil];
    }
}

- (BOOL)flipsHorizontalAxis {
    return _coreLayer->flipsHorizontalAxis();
}

- (void)setFlipsHorizontalAxis:(BOOL)flipsHorizontalAxis {
    _coreLayer->setFlipsHorizontalAxis(flipsHorizontalAxis);
}

- (BOOL)allowsEdgeAntialiasing {
    return _coreLayer->allowsEdgeAntialiasing();
}

- (void)setAllowsEdgeAntialiasing:(BOOL)allowsEdgeAntialiasing {
    _coreLayer->setAllowsEdgeAntialiasing(allowsEdgeAntialiasing);
}

- (unsigned int)edgeAntialiasingMask {
    return _coreLayer->edgeAntialiasingMask();
}

- (void)setEdgeAntialiasingMask:(unsigned int)edgeAntialiasingMask {
    _coreLayer->setEdgeAntialiasingMask(static_cast<uint8_t>(edgeAntialiasingMask & 15u));
}

- (CATransform3D)transform {
    return ipr::bridge::objcTransform3D(_coreLayer->transform());
}

- (void)setTransform:(CATransform3D)transform {
    try {
        _coreLayer->setTransform(ipr::bridge::cppTransform3D(transform));
    } catch (const std::invalid_argument &error) {
        @throw [NSException exceptionWithName:NSInvalidArgumentException reason:@(error.what()) userInfo:nil];
    }
}

- (IPRLayerContentGravity)contentGravity {
    return static_cast<IPRLayerContentGravity>(_coreLayer->contentGravity());
}

- (void)setContentGravity:(IPRLayerContentGravity)contentGravity {
    _coreLayer->setContentGravity(static_cast<ipr::ContentGravity>(contentGravity));
}

- (IPRLayerContentFilter)minificationFilter {
    return static_cast<IPRLayerContentFilter>(_coreLayer->minificationFilter());
}

- (void)setMinificationFilter:(IPRLayerContentFilter)minificationFilter {
    _coreLayer->setMinificationFilter(static_cast<ipr::ContentFilter>(minificationFilter));
}

- (IPRLayerContentFilter)magnificationFilter {
    return static_cast<IPRLayerContentFilter>(_coreLayer->magnificationFilter());
}

- (void)setMagnificationFilter:(IPRLayerContentFilter)magnificationFilter {
    _coreLayer->setMagnificationFilter(static_cast<ipr::ContentFilter>(magnificationFilter));
}

- (IPRCornerRadii)cornerRadii {
    return ipr::bridge::objcCornerRadii(_coreLayer->cornerRadii());
}

- (void)setCornerRadii:(IPRCornerRadii)radii {
    const auto value = ipr::bridge::cppCornerRadii(radii);
    if (!value.isValid()) {
        [NSException raise:NSInvalidArgumentException format:@"corner radii must be finite and nonnegative"];
    }
    _coreLayer->setCornerRadii(value);
}

- (CGFloat)cornerRadius {
    return _coreLayer->cornerRadius();
}

- (void)setCornerRadius:(CGFloat)radius {
    if (!std::isfinite(radius) || radius < 0) {
        [NSException raise:NSInvalidArgumentException format:@"corner radius must be finite and nonnegative"];
    }
    _coreLayer->setCornerRadius(radius);
}

- (IPRCornerCurve)cornerCurve {
    return _coreLayer->cornerCurve() == ipr::CornerCurve::Continuous ? IPRCornerCurveContinuous : IPRCornerCurveCircular;
}

- (void)setCornerCurve:(IPRCornerCurve)curve {
    if (curve != IPRCornerCurveCircular && curve != IPRCornerCurveContinuous) {
        [NSException raise:NSInvalidArgumentException format:@"invalid corner curve"];
    }
    _coreLayer->setCornerCurve(curve == IPRCornerCurveContinuous ? ipr::CornerCurve::Continuous : ipr::CornerCurve::Circular);
}

- (BOOL)clipToBounds {
    return _coreLayer->clipToBounds();
}

- (void)setClipToBounds:(BOOL)clipToBounds {
    _coreLayer->setClipToBounds(clipToBounds);
}

- (void)setNeedsRedraw {
    _coreLayer->setNeedsRedraw();
}

- (void)_setNeedsLayout {
    [self setNeedsRedraw];
}

- (void)_setNeedsContentUpdate {
    _coreLayer->setNeedsContentUpdate();
}

- (void)_contentDidChangeFromCore {
    [self _refreshContentBridge];
}

- (void)_refreshContentBridge {
    if (!_coreLayer->content() || _contentBridgeCore.lock() != _coreLayer->content()) {
        _content = nil;
        _contentBridgeCore.reset();
    }
}

- (void)_publishCoreContentChangeForContent:(id<IPRLayerContent>)content {
    const BOOL wasPublishing = _publishingCoreContentChange;
    _publishingCoreContentChange = YES;
    @try {
        [[NSNotificationCenter defaultCenter] postNotificationName:IPRLayerContentDidChangeNotification object:content];
    } @finally {
        _publishingCoreContentChange = wasPublishing;
    }
}

@end
