//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#import "Bridge/Filters/IPRFilter+Private.h"
#import "Bridge/Filters/IPRFilterBridge.h"
#import "Bridge/IPRLayer+Private.h"
#import "Bridge/IPRRenderContext+Private.h"
#include "Metal/Filters/FilterPass.h"
#include "Metal/Filters/FilterRegistry.h"
#include "Metal/Filters/ColorMatrixNode.h"
#include "Rendering/FilterChain.h"

@implementation IPRBuiltInFilter {
    std::shared_ptr<ipr::Filter> _filter;
    /// The pass behind the direct `applyWithInputs:context:` call; the renderer executes the
    /// filter through its own pass.
    std::unique_ptr<ipr::metal::FilterPass> _pass;
}

- (instancetype)init {
    [NSException raise:NSInvalidArgumentException format:@"%@ cannot be instantiated; use a concrete built-in filter", self.class];
    return nil;
}

- (instancetype)_initWithCppFilter:(std::shared_ptr<ipr::Filter>)filter {
    self = [super init];
    if (self) {
        _filter = std::move(filter);
        ipr::bridge::registerFilterBridge(self, _filter.get());
        __weak IPRBuiltInFilter *weakSelf = self;
        _filter->addChangeObserver((__bridge const void *)self, [weakSelf]() {
            IPRBuiltInFilter *bridge = weakSelf;
            if (bridge) {
                [[NSNotificationCenter defaultCenter] postNotificationName:IPRFilterDidChangeNotification object:bridge];
            }
        });
    }
    return self;
}

- (void)dealloc {
    ipr::bridge::unregisterFilterBridge(_filter.get(), self);
    _filter->removeChangeObserver((__bridge const void *)self);
}

- (std::shared_ptr<ipr::Filter>)_cppFilter {
    return _filter;
}

- (ipr::Filter &)_model {
    return *_filter;
}

- (NSArray<IPRLayer *> *)sourceLayers {
    NSMutableArray<IPRLayer *> *result = [NSMutableArray array];
    for (const auto &layer : _filter->sourceLayers()) {
        if (layer) {
            [result addObject:[IPRLayer _bridgeForCppLayer:layer]];
        }
    }
    return result;
}

- (CGFloat)inputMargin {
    return _filter->inputMargin();
}

- (CGRect)outputBoundsForInputBounds:(CGRect)bounds {
    return ipr::metal::outputBounds(*_filter, bounds);
}

- (IPRFilterOutput *)applyWithInputs:(IPRFilterInputs *)inputs context:(IPRRenderContext *)context {
    // A color filter has no pass: preparation makes it a matrix node (`rendering::prepareOneFilter`),
    // drawn here into a surface of its own; one with no effect passes its input through.
    if (const auto chain = ipr::rendering::prepareFilters({_filter}, ipr::rendering::FilterArray::BackgroundFilters);
        chain.nodes.size() <= 1 && (chain.empty() || !chain.nodes.front().filter)) {
        const auto &input = [inputs _cppFilterInputs].result;
        if (!input || !input->surface) {
            return nil;
        }
        if (chain.empty()) {
            return [IPRFilterOutput outputWithTexture:ipr::metal::texture(input->surface) encoding:ipr::bridge::objcEncoding(input->encoding)];
        }
        const auto output = ipr::metal::emitColorMatrixNode(chain.nodes.front(), *input, [context _cppRenderContext], false);
        return output ? [IPRFilterOutput outputWithTexture:ipr::metal::texture(output->surface) encoding:ipr::bridge::objcEncoding(output->encoding)] : nil;
    }
    if (!_pass) {
        _pass = ipr::metal::filterPassForFilter(*_filter);
    }
    if (!_pass) {
        return nil;
    }
    const auto output = _pass->apply([inputs _cppFilterInputs], [context _cppRenderContext]);
    return output ? [IPRFilterOutput outputWithTexture:ipr::metal::texture(output->surface) encoding:ipr::bridge::objcEncoding(output->encoding)] : nil;
}

@end
