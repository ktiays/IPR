//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "Bridge/Filters/IPRFilterBridge.h"
#import "Bridge/IPRContentEncodingBridge.h"
#import "Bridge/Filters/IPRFilter+Private.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#import "Bridge/IPRLayer+Private.h"
#import "Bridge/IPRLayerRenderContent+Private.h"
#import "Bridge/IPRRenderContext+Private.h"
#import "include/IPRBlurFilter.h"
#import "include/IPRVariableBlurFilter.h"
#import "include/IPRColorMatrixFilter.h"
#import "include/IPRColorAddFilter.h"
#import "include/IPRColorBrightnessFilter.h"
#import "include/IPRAlphaThresholdFilter.h"
#import "include/IPRAlphaSmoothThresholdFilter.h"
#import "include/IPRChromaticAberrationFilter.h"
#import "include/IPRMultiplyColorFilter.h"
#import "include/IPRLuminanceCurveMapFilter.h"
#import "include/IPROpacityPairFilter.h"
#import "include/IPRVibrantColorMatrixFilter.h"
#import "include/IPRGlassBackgroundFilter.h"
#include "Metal/Filters/FilterRegistry.h"
#include "Metal/TaskRecorder.h"
#include "Metal/Geometry.h"
#include "Scene/BlurFilter.h"
#include "Scene/VariableBlurFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/ColorAddFilter.h"
#include "Scene/ColorBrightnessFilter.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/AlphaSmoothThresholdFilter.h"
#include "Scene/ChromaticAberrationFilter.h"
#include "Scene/MultiplyColorFilter.h"
#include "Scene/LuminanceCurveMapFilter.h"
#include "Scene/OpacityPairFilter.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/DisplacementMapFilter.h"
#import "include/IPRDisplacementMapFilter.h"
#include "Scene/GlassForegroundFilter.h"
#import "include/IPRGlassForegroundFilter.h"
#include "Scene/LuminanceColorMapFilter.h"
#import "include/IPRLuminanceColorMapFilter.h"
#include <array>

namespace ipr::bridge {
namespace {
NSMapTable<NSValue *, id<IPRFilter>> *bridges() {
    static NSMapTable *values;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        values = [NSMapTable strongToWeakObjectsMapTable];
    });
    return values;
}

/// The model of an external Objective-C filter: parameters, bounds and invalidation
/// forwarded to the object. Execution belongs to `AppleFilterPass`.
///
/// A copy (a scene commit's render copy) shares the object, whose parameters live on the owning
/// thread, so it is only drawn by synchronous commits; only its source layers are frozen, as
/// reference slots that resolve to render copies.
class AppleFilter : public ipr::Filter {
public:
    explicit AppleFilter(id<IPRFilter> value) : value_(value) {
        observer_ = [[NSNotificationCenter defaultCenter] addObserverForName:IPRFilterDidChangeNotification object:value queue:nil usingBlock:^(NSNotification *) {
            didChange();
        }];
    }
    AppleFilter(const AppleFilter &other) : Filter(other), value_(other.value_), sources_(other.sources_), copied_(true) {}
    ~AppleFilter() override {
        if (observer_) {
            [[NSNotificationCenter defaultCenter] removeObserver:observer_];
        }
    }
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<AppleFilter>(*this); }
    void copyParameters(const Filter &source) override { sources_ = static_cast<const AppleFilter &>(source).sources_; }
    std::vector<std::shared_ptr<Layer>> referencedLayers() const override { return copied_ ? sources_ : objectSourceLayers(); }
    void setReferencedLayers(const std::vector<std::shared_ptr<Layer>> &layers) override { sources_ = layers; }
    id<IPRFilter> bridge() const { return value_; }
    bool isCopy() const { return copied_; }
    /// A copy's source slots, in the order of the object's `sourceLayers`.
    const std::vector<std::shared_ptr<Layer>> &copiedSources() const { return sources_; }
    std::vector<std::shared_ptr<Layer>> sourceLayers() const override {
        if (!copied_) {
            return objectSourceLayers();
        }
        std::vector<std::shared_ptr<Layer>> result;
        for (const auto &layer : sources_) {
            if (layer) {
                result.push_back(layer);
            }
        }
        return result;
    }
    double inputMargin() const override {
        return [value_ respondsToSelector:@selector(inputMargin)] ? [value_ inputMargin] : 0;
    }
    Rect outputBounds(Rect bounds) const override {
        return [value_ respondsToSelector:@selector(outputBoundsForInputBounds:)] ? metal::rect([value_ outputBoundsForInputBounds:metal::rect(bounds)]) : bounds;
    }
private:
    std::vector<std::shared_ptr<Layer>> objectSourceLayers() const {
        std::vector<std::shared_ptr<Layer>> result;
        if ([value_ respondsToSelector:@selector(sourceLayers)]) {
            for (IPRLayer *layer in [value_ sourceLayers]) {
                result.push_back([layer _cppLayer]);
            }
        }
        return result;
    }

    id<IPRFilter> value_;
    id observer_;
    std::vector<std::shared_ptr<Layer>> sources_;
    bool copied_ = false;
};

/// The pass of an external Objective-C filter: `applyWithInputs:context:` with the render context
/// copied in and out, so the callback's context mutations reach the renderer. The pass references
/// the model, which owns the Objective-C object.
class AppleFilterPass : public metal::FilterPass {
public:
    explicit AppleFilterPass(const AppleFilter &filter) : filter_(filter) {}
    std::optional<metal::FilterOutput> apply(const metal::FilterInputs &inputs, metal::RenderContext &context) override {
        // The object encodes into the command buffer itself: the frame's earlier work is encoded
        // first, and what the renderer encodes for it meanwhile is encoded as it asks.
        const metal::TaskRecordingSuspension suspension;
        const metal::RenderPassTask openOnEntry = context.currentRenderTask;
        IPRLayerRenderContent *result = inputs.result ? [[IPRLayerRenderContent alloc] _initWithCppContent:inputs.result] : nil;
        IPRFilterInputs *arguments = [[IPRFilterInputs alloc] initWithResult:result];
        [arguments _cppFilterInputs] = inputs;
        if (filter_.isCopy() && [filter_.bridge() respondsToSelector:@selector(sourceLayers)]) {
            // The object names its sources by their models; the renderer drew their render copies.
            NSArray<IPRLayer *> *models = [filter_.bridge() sourceLayers];
            const auto &copies = filter_.copiedSources();
            auto &translated = [arguments _cppFilterInputs];
            for (NSUInteger index = 0; index < models.count && index < copies.size(); ++index) {
                if (auto source = inputs.sourceForLayer(copies[index])) {
                    translated.sources[[models[index] _cppLayer]] = source;
                }
            }
        }
        IPRRenderContext *pass = [IPRRenderContext _contextWithCppContext:context];
        IPRFilterOutput *output = [filter_.bridge() applyWithInputs:arguments context:pass];
        context = [pass _cppRenderContext];
        metal::endRenderPassLeftOpenByCallback(context, openOnEntry, "an external filter's apply", openPassGate_);
        return output ? std::optional<metal::FilterOutput>({context.surface(output.texture), cppEncoding(output.encoding)}) : std::nullopt;
    }
private:
    const AppleFilter &filter_;
    DiagnosticGate openPassGate_;
};

std::unique_ptr<metal::FilterPass> createAppleFilterPass(const ipr::Filter &filter) {
    return std::make_unique<AppleFilterPass>(static_cast<const AppleFilter &>(filter));
}

void registerAppleFilterPass() {
    static const bool registered = [] {
        // The Objective-C filter is shared with its copies and read while encoding.
        metal::registerFilterPassFactory(
            {.matches = metal::matchesFilter<AppleFilter>, .create = createAppleFilterPass, .frozenInput = false}
        );
        return true;
    }();
    (void)registered;
}

struct FilterBridgeEntry {
    Class bridgeClass;
    bool (*matches)(const ipr::Filter &filter);
};

/// Adding a built-in filter: its Core header, one row here, and one row in the Metal filter registry.
const std::array<FilterBridgeEntry, 16> &builtInFilters() {
    static const std::array<FilterBridgeEntry, 16> entries = {{
        {IPRGlassForegroundFilter.class, metal::matchesFilter<ipr::GlassForegroundFilter>},
        {IPRDisplacementMapFilter.class, metal::matchesFilter<ipr::DisplacementMapFilter>},
        {IPRBlurFilter.class, metal::matchesFilter<ipr::BlurFilter>},
        {IPRVariableBlurFilter.class, metal::matchesFilter<ipr::VariableBlurFilter>},
        {IPRColorMatrixFilter.class, metal::matchesFilter<ipr::ColorMatrixFilter>},
        {IPRColorAddFilter.class, metal::matchesFilter<ipr::ColorAddFilter>},
        {IPRColorBrightnessFilter.class, metal::matchesFilter<ipr::ColorBrightnessFilter>},
        {IPRAlphaThresholdFilter.class, metal::matchesFilter<ipr::AlphaThresholdFilter>},
        {IPRAlphaSmoothThresholdFilter.class, metal::matchesFilter<ipr::AlphaSmoothThresholdFilter>},
        {IPRMultiplyColorFilter.class, metal::matchesFilter<ipr::MultiplyColorFilter>},
        {IPRLuminanceCurveMapFilter.class, metal::matchesFilter<ipr::LuminanceCurveMapFilter>},
        {IPRLuminanceColorMapFilter.class, metal::matchesFilter<ipr::LuminanceColorMapFilter>},
        {IPRChromaticAberrationFilter.class, metal::matchesFilter<ipr::ChromaticAberrationFilter>},
        {IPROpacityPairFilter.class, metal::matchesFilter<ipr::OpacityPairFilter>},
        {IPRVibrantColorMatrixFilter.class, metal::matchesFilter<ipr::VibrantColorMatrixFilter>},
        {IPRGlassBackgroundFilter.class, metal::matchesFilter<ipr::GlassBackgroundFilter>},
    }};
    return entries;
}
} // namespace

// Exact classes only: a subclass overriding `applyWithInputs:` keeps its own behavior through the
// external path.
bool isBuiltInFilter(id<IPRFilter> value) {
    Class type = [value class];
    for (const auto &entry : builtInFilters()) {
        if (entry.bridgeClass == type) {
            return true;
        }
    }
    return false;
}

void registerFilterBridge(id<IPRFilter> bridge, const ipr::Filter *value) {
    @synchronized (bridges()) {
        [bridges() setObject:bridge forKey:[NSValue valueWithPointer:value]];
    }
}

void unregisterFilterBridge(const ipr::Filter *value, id bridge) {
    @synchronized (bridges()) {
        id current = [bridges() objectForKey:[NSValue valueWithPointer:value]];
        if (!current || current == bridge) {
            [bridges() removeObjectForKey:[NSValue valueWithPointer:value]];
        }
    }
}

std::shared_ptr<ipr::Filter> filter(id<IPRFilter> value) {
    if (!value) {
        return nullptr;
    }
    if (isBuiltInFilter(value)) {
        return [(IPRBuiltInFilter *)value _cppFilter];
    }
    registerAppleFilterPass();
    return std::make_shared<AppleFilter>(value);
}

id<IPRFilter> filterBridge(std::shared_ptr<ipr::Filter> value) {
    if (!value) {
        return nil;
    }
    if (auto external = std::dynamic_pointer_cast<AppleFilter>(value)) {
        return external->bridge();
    }
    @synchronized (bridges()) {
        id<IPRFilter> existing = [bridges() objectForKey:[NSValue valueWithPointer:value.get()]];
        if (existing) {
            return existing;
        }
        for (const auto &entry : builtInFilters()) {
            if (entry.matches(*value)) {
                return [(IPRBuiltInFilter *)[entry.bridgeClass alloc] _initWithCppFilter:value];
            }
        }
        return nil;
    }
}
} // namespace ipr::bridge
