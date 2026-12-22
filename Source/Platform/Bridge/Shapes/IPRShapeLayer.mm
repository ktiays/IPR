//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "Bridge/Shapes/IPRShapeLayer+Private.h"
#import "Bridge/Shapes/IPRPath+Private.h"
#import "Bridge/IPRLayer+Private.h"
#import "Bridge/IPRValueBridge.h"
#include "Scene/ShapeContent.h"
#include "Scene/ShapeLayer.h"

@implementation IPRShapeLayerContent

- (instancetype)initWithLayer:(IPRShapeLayer *)layer {
    return [self _initWithCppContent:ipr::contentForLayer([layer _cppLayer])];
}

@end

@implementation IPRShapeLayer {
    IPRShapeLayerContent *_shapeContent;
    IPRPathStrokeStyle *_strokeBridge;
}
- (instancetype)init {
    return [self _initWithCppLayer:std::make_shared<ipr::ShapeLayer>()];
}
- (instancetype)_initWithCppLayer:(std::shared_ptr<ipr::Layer>)layer {
    ipr::contentForLayer(layer);
    self = [super _initWithCppLayer:std::move(layer)];
    if (self) {
        _shapeContent = [[IPRShapeLayerContent alloc] initWithLayer:self];
        [[NSNotificationCenter defaultCenter] addObserver:self
                                                 selector:@selector(_contentDidChangeNotification:)
                                                     name:IPRLayerContentDidChangeNotification
                                                   object:_shapeContent];
    }
    return self;
}
- (ipr::ShapeLayer &)_shape {
    return *static_cast<ipr::ShapeLayer *>(_coreLayer.get());
}
- (id<IPRLayerContent>)content {
    return _shapeContent;
}
- (IPRPath *)path {
    const auto &data = [self _shape].pathData();
    return data ? [IPRPath _pathWithData:*data] : nil;
}
- (void)setPath:(IPRPath *)path {
    [self _shape].setPath(path ? std::optional<ipr::path::Data>([path _data]) : std::nullopt);
}
- (IPRPathFillRule)fillRule {
    return static_cast<IPRPathFillRule>([self _shape].fillRule());
}
- (void)setFillRule:(IPRPathFillRule)rule {
    [self _shape].setFillRule(static_cast<ipr::path::FillRule>(rule));
}
- (BOOL)fills {
    return [self _shape].fills();
}
- (void)setFills:(BOOL)fills {
    [self _shape].setFills(fills);
}
- (IPRColor)fillColor {
    return ipr::bridge::objcColor([self _shape].fillColor());
}
- (void)setFillColor:(IPRColor)color {
    [self _shape].setFillColor(ipr::bridge::cppColor(color));
}
- (IPRColor)strokeColor {
    return ipr::bridge::objcColor([self _shape].strokeColor());
}
- (void)setStrokeColor:(IPRColor)color {
    [self _shape].setStrokeColor(ipr::bridge::cppColor(color));
}
- (IPRPathStrokeStyle *)stroke {
    const auto &style = [self _shape].stroke();
    if (!style) {
        _strokeBridge = nil;
    } else if (!_strokeBridge || [_strokeBridge _style] != *style) {
        _strokeBridge = [[IPRPathStrokeStyle alloc] initWithWidth:style->width
                                                      lineJoin:static_cast<IPRPathLineJoin>(style->join)
                                                       lineCap:static_cast<IPRPathLineCap>(style->cap)
                                                    miterLimit:style->miterLimit];
    }
    return _strokeBridge;
}
- (void)setStroke:(IPRPathStrokeStyle *)stroke {
    if (self.stroke == stroke || [self.stroke isEqual:stroke]) {
        return;
    }
    _strokeBridge = [stroke copy];
    [self _shape].setStroke(stroke ? std::optional<ipr::path::StrokeStyle>([stroke _style]) : std::nullopt);
}
- (void)_contentDidChangeFromCore {
    [self _publishCoreContentChangeForContent:_shapeContent];
}
@end
