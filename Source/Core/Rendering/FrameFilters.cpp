//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// The filter-chain, offscreen-layer, and scene-preparation policy of the frame builder.

#include "Rendering/FrameBuilder.h"
#include "Rendering/FilterNode.h"
#include "Rendering/LayerGeometry.h"
#include "Rendering/RectGeometry.h"
#include "Rendering/SDFField.h"
#include "Rendering/SceneCommit.h"
#include "Rendering/SourceSurface.h"
#include "Scene/BlurFilter.h"
#include "Scene/LuminanceCurveMapFilter.h"
#include "Scene/PortalLayer.h"
#include "Scene/SDFLayer.h"
#include "Scene/VariableBlurFilter.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace ipr::rendering {

namespace {

/// The backend object of `surface`, the identity by which two surfaces are one texture.
const void *objectOf(const SurfaceRef &surface) {
    return surface ? surface->backendObject() : nullptr;
}

} // namespace

// MARK: - Free functions

Rect sourceFrameInTarget(Rect frame, const RenderContext &source, const RenderContext &consumer) {
    if (source.targetMapping.isTranslation() && consumer.targetMapping.isTranslation()) {
        frame.origin.x += source.targetMapping.offset.x - consumer.targetMapping.offset.x;
        frame.origin.y += source.targetMapping.offset.y - consumer.targetMapping.offset.y;
        return frame;
    }
    return consumer.targetMapping.inverse(source.targetMapping.apply(frame));
}

std::shared_ptr<RenderContent> chainContentForLayer(
    const std::shared_ptr<Layer> &layer,
    const SurfaceRef &surface,
    ContentEncoding encoding,
    const RenderContext &context,
    bool pooled
) {
    auto content = std::make_shared<RenderContent>();
    content->layer = layer;
    content->surface = surface;
    content->pooled = pooled;
    content->frame = {0, 0, context.targetSize.width, context.targetSize.height};
    content->opacity = 1.0;
    const auto &description = surface->description();
    content->atlasRect = {0, 0, context.drawablePixelSize.width / (double)description.allocatedWidth,
        context.drawablePixelSize.height / (double)description.allocatedHeight};
    content->sampleRect = content->atlasRect;
    content->encoding = encoding;
    content->state = stateForEncoding(encoding);
    return content;
}

std::optional<ProjectionBounds> intrinsicContentBounds(const Layer &layer, double renderScale) {
    if (const auto *layerField = dynamic_cast<const SDFLayer *>(&layer)) {
        const auto field = sdfField(*layerField);
        if (!field || !field->domain) {
            return ProjectionBounds{ProjectionBoundsKind::Empty, {}};
        }
        return ProjectionBounds{ProjectionBoundsKind::Finite, *field->domain};
    }
    if (const auto output = std::dynamic_pointer_cast<LayerOutputContent>(layer.content())) {
        return ProjectionBounds{ProjectionBoundsKind::Finite, layer.contentBounds(output->contentSize(renderScale), renderScale)};
    }
    return std::nullopt;
}

// MARK: - Layer diagnostics

bool FrameBuilder::shouldReportLayerDiagnostic(const std::shared_ptr<Layer> &layer, unsigned diagnostic) {
    auto &reported = reportedLayerDiagnostics_[layer];
    const bool first = !(reported & diagnostic);
    reported |= diagnostic;
    return first;
}

void FrameBuilder::reportOnceForLayer(const std::shared_ptr<Layer> &layer, unsigned diagnostic, const std::string &message) {
    if (!layer || !shouldReportLayerDiagnostic(layer, diagnostic)) {
        return;
    }
    IPR_REPORT_MISUSE("Renderer", static_cast<const void *>(layer.get()), " ", message);
}

void FrameBuilder::clearLayerDiagnostic(const std::shared_ptr<Layer> &layer, unsigned diagnostic) {
    reportedLayerDiagnostics_[layer] &= ~diagnostic;
}

void FrameBuilder::pruneLayerDiagnostics() {
    std::erase_if(reportedLayerDiagnostics_, [](const auto &entry) { return entry.first.expired(); });
}

// MARK: - Scene preparation

void FrameBuilder::prepareFrameGeometry(const std::shared_ptr<Layer> &root, const RenderTree *tree, double renderScale, FrameBuildBackend &backend) {
    scene_.setRenderTree(tree);
    ContentBackend &contents = backend.contents();
    const bool reused = scene_.prepareLayersIncrementally(root, [&](const std::shared_ptr<Layer> &current, NodeID node) {
        if (preparedContents_.size() <= node) {
            preparedContents_.resize(node + 1);
        }
        // A changed layer may stop drawing before traversal. Release the previous filter sources
        // here as well as rebuilding the description on the next draw.
        preparedLayerFilters_.erase(node);
        return prepareContent(current, renderScale, contents, preparedContents_[node]);
    }, [&](const std::shared_ptr<Layer> &current, const SceneSnapshot::LayerGeometryResult &geometry) {
        if (geometry.cropsBackdropOutput) {
            reportOnceForLayer(current, LayerDiagnosticBackdropOutputGrowth,
                "is a backdrop layer with a filter that draws beyond its input margin; the output is cropped to the layer");
        }
        setLayerBounds(geometry.node, {rectForProjectionBounds(geometry.boundingBox), rectForProjectionBounds(geometry.contentRect), geometry.rasterBox,
            geometry.filterInputBox});
    }, renderScale);
    const size_t count = scene_.layers().size();
    if (!reused) {
        // A rebuilt table renumbers the nodes: nothing past its end survives.
        resizeLayerBounds(count);
        preparedLayerFilters_.clear();
    }
    contentsPrepared(reused, count);
}

void FrameBuilder::buildSceneComposition() {
    scene_.updateComposition(opacityCullThreshold_);
    IPR_ASSERT(scene_.composition().valid, "Renderer must supply a single parent-before-child tree");
    filterBindings_.build(scene_, [&](const SceneSnapshot::FilterSource &binding, BindingStatus status) {
        switch (status) {
            case BindingStatus::Accepted:
                break;
            case BindingStatus::MissingSource:
                reportOnceForLayer(binding.consumer, LayerDiagnosticMissingSource, "declares a source without a matching scene instance");
                break;
        }
    });
}

// Cache only atlas-backed subtrees with known deterministic built-ins. Backdrop reads, projections and
// standalone providers retain their existing execution path.
void FrameBuilder::prepareRasterCache(FrameBuildBackend &backend) {
    rasterCache_.beginFrame([this](const std::shared_ptr<Layer> &layer) {
        return scene_.nodeID(layer) != noNode;
    });
    std::vector<NodeID> excludedNodes;
    excludedNodes.reserve(unsupportedLayers_.size());
    for (size_t node = 0; node < scene_.layers().size(); ++node) {
        const auto &layer = scene_.layers()[node];
        if (isUnsupported(layer) || hasStandaloneSurface(layer)) {
            excludedNodes.push_back(node);
        }
    }
    scene_.prepareRasterCaching(rasterCacheEnabled_, excludedNodes);
}

// MARK: - Filter chains

FilterInputs FrameBuilder::inputsForFilter(
    const std::shared_ptr<Filter> &filter,
    const std::shared_ptr<Layer> &layer,
    const std::shared_ptr<RenderContent> &result,
    bool &failed,
    const RenderContext &context
) const {
    FilterInputs inputs;
    inputs.result = result;
    // A layer that draws a vibrant colour matrix over its coverage: its rendered subtree.
    if (const auto coverage = vibrantCoverage_.find(context.instance);
        coverage != vibrantCoverage_.end() && vibrantCoverageFilter(*layer) == filter.get()) {
        inputs.coverage = coverage->second;
    }
    // The pass looks a source up by the layer its filter names, which for a filter shared with its
    // model is the model; the frame drew the render copy.
    for (const auto &sourceLayer : filter->sourceLayers()) {
        const auto source = resolvedLayer(sourceLayer, scene_.renderTree());
        if (!filterBindings_.binds(filter, layer, source)) {
            failed = true; // reported by buildSceneComposition
            return {};
        }
        const auto sourceNode = scene_.resolveSource(source, context.instance);
        const auto it = sourceResults_.find(sourceNode);
        if (it == sourceResults_.end()) {
            continue; // Nothing rendered (zero size, clipped away).
        }
        if (it->second->state == RenderState::Failed) {
            failed = true;
            return {};
        }
        auto mapped = std::make_shared<RenderContent>(*it->second);
        if (sourceNode < contexts_.size() && contexts_[sourceNode]) {
            mapped->frame = sourceFrameInTarget(mapped->frame, *contexts_[sourceNode], context);
        }
        inputs.setSource(mapped, sourceLayer);
    }
    return inputs;
}

bool FrameBuilder::compositesFilterResultOnly(size_t node) const {
    const auto &composition = scene_.composition().nodes[node];
    if (composition.projected || composition.hasConsumers) {
        return false;
    }
    return std::none_of(scene_.outputUses().begin(), scene_.outputUses().end(), [&](const auto &use) {
        return use.source == node;
    });
}

std::shared_ptr<RenderContent> FrameBuilder::emitColorMatrix(
    const FilterChainNode &node,
    const std::shared_ptr<Layer> &layer,
    const std::shared_ptr<RenderContent> &input,
    FilterChainBackend &backend,
    bool inPlace
) {
    if (!input || !input->surface || input->encoding.kind != RenderContentKind::Color || !node.colorMatrix) {
        reportOnceForLayer(layer, LayerDiagnosticFilterInput, "has a color matrix whose input is not color; the layer is not drawn");
        return nullptr;
    }
    const auto output = backend.drawColorMatrix(node, *input, inPlace);
    if (!output) {
        return nullptr;
    }
    const RenderContext &context = backend.context();
    if (context.frameMetrics) {
        context.frameMetrics->filterApplications += 1;
        context.frameMetrics->filterNodesInPlace += inPlace ? 1 : 0;
    }
    if (objectOf(output->surface) == objectOf(input->surface)) {
        auto drawn = std::make_shared<RenderContent>(*input);
        drawn->opaqueSurface = {};
        return drawn;
    }
    auto drawn = chainContentForLayer(layer, output->surface, output->encoding, context, !backend.isPlaceholderSurface(output->surface));
    drawn->sourceSurfaceSize = input->sourceSurfaceSize;
    return drawn;
}

// The chain's filter nodes in raster space. Missing sources or failed filters suppress its output; an
// external callback replacing the layer's filters does not change this execution.
std::shared_ptr<RenderContent> FrameBuilder::renderFilterNodes(
    const FilterChain &chain,
    const std::shared_ptr<Layer> &layer,
    std::shared_ptr<RenderContent> result,
    FilterChainBackend &backend,
    Point chainOrigin,
    bool destination,
    BackdropFiltering *backdrop
) {
    const RenderContext &rasterContext = backend.context();
    // Surfaces the chain must never release or draw over: its input when it is not the chain's own
    // surface, and every source it was handed (a filter may pass one of them through as its output).
    // An intermediate produced inside the chain is returned to the pool once a later node replaced it
    // with a distinct surface, so the chain holds at most its input, the current value and the running
    // node's temporaries.
    std::vector<const void *> protectedSurfaces;
    if (result && result->surface) {
        protectedSurfaces.push_back(objectOf(result->surface));
    }
    const auto isProtected = [&](const void *object) {
        return std::find(protectedSurfaces.begin(), protectedSurfaces.end(), object) != protectedSurfaces.end();
    };
    // The chain reads one source surface: a capture carries its own, and an offscreen raster is its
    // own surface. Filters that write a new surface keep it.
    if (result && !hasExtent({0, 0, result->sourceSurfaceSize.width, result->sourceSurfaceSize.height})) {
        result = std::make_shared<RenderContent>(*result);
        result->sourceSurfaceSize = sourceSurfaceSize(rasterContext.drawablePixelSize);
    }
    // Without programmable blending, an in-place stage falls back to rendering into an intermediate surface.
    const bool programmable = backend.supportsProgrammableBlending();
    const auto operation = blendFunction(layer->compositingMode());
    // Replaces the chain's value by `output`, returning the replaced intermediate to the pool.
    const auto advance = [&](std::shared_ptr<RenderContent> output) {
        if (output && result && objectOf(output->surface) != objectOf(result->surface) && objectOf(result->surface) &&
            !isProtected(objectOf(result->surface)) && !isProtected(objectOf(output->surface))) {
            backend.releaseSurface(result->surface);
        }
        result = std::move(output);
    };
    // A node's matrix (a matrix node's, or the one appended to a Gaussian blur): drawn into the
    // destination where the result is composited when it is the last node and needs no surface, in
    // place when the chain allows it on a surface of its own, or into a new surface.
    const auto drawMatrix = [&](const FilterChainNode &node, bool last) -> bool {
        if (last && destination && result->encoding.kind == RenderContentKind::Color && !FilterNode{&node, operation}.needsSurface()) {
            auto pending = std::make_shared<RenderContent>(*result);
            pending->destinationColorMatrix = node;
            pending->destinationColorMatrix->filter = nullptr;
            result = pending;
            if (rasterContext.frameMetrics) {
                rasterContext.frameMetrics->filterNodesInDestination += 1;
            }
            return true;
        }
        const bool owned = result->pooled && objectOf(result->surface) && !isProtected(objectOf(result->surface));
        auto output = emitColorMatrix(node, layer, result, backend, programmable && node.allowsInPlace && owned);
        if (!output) {
            return false;
        }
        advance(output);
        return true;
    };
    std::optional<Rect> domain;
    if (!backdrop && layer && rasterContext.instance < layerBounds_.size() && rasterContext.instance < scene_.layers().size() &&
        scene_.layers()[rasterContext.instance].get() == layer.get()) {
        domain = layerBounds_[rasterContext.instance].filterInputBox;
    }
    bool mayReuseColorOutput = false;
    for (size_t index = 0; index < chain.nodes.size(); ++index) {
        if (!result) {
            return nullptr;
        }
        const bool reusableInput = std::exchange(mayReuseColorOutput, false);
        const auto &node = chain.nodes[index];
        const bool last = index + 1 == chain.nodes.size();
        const std::optional<Rect> nodeDomain = domain;
        if (domain) {
            domain = FilterNode{&node}.computeDod(*domain, *layer);
        }
        if (!node.filter) {
            if (!drawMatrix(node, last)) {
                return nullptr;
            }
            continue;
        }
        const auto &filter = node.filter;
        bool failed = false;
        auto inputs = inputsForFilter(filter, layer, result, failed, rasterContext);
        if (failed) {
            return nullptr;
        }
        if (nodeDomain) {
            inputs.domain = rasterContext.mapping.apply(*nodeDomain);
        }
        if (chainOrigin.x != 0 || chainOrigin.y != 0) {
            if (inputs.coverage) {
                inputs.coverage = std::make_shared<RenderContent>(*inputs.coverage);
                inputs.coverage->frame.origin.x -= chainOrigin.x;
                inputs.coverage->frame.origin.y -= chainOrigin.y;
            }
            for (auto &[source, input] : inputs.sources) {
                if (input) {
                    input = std::make_shared<RenderContent>(*input);
                    input->frame.origin.x -= chainOrigin.x;
                    input->frame.origin.y -= chainOrigin.y;
                }
            }
        }
        for (const auto &[source, input] : inputs.sources) {
            if (input && objectOf(input->surface) && !isProtected(objectOf(input->surface))) {
                protectedSurfaces.push_back(objectOf(input->surface));
            }
        }
        if (rasterContext.frameMetrics) {
            rasterContext.frameMetrics->filterApplications += 1;
        }
        std::optional<FilterOutput> output;
        // A built-in filter that runs in Core: one filter application of the frame description, with its input and
        // output, as the backend's `applyFilter` records a filter's passes.
        const auto runInCore = [&](auto &&draw) {
            const size_t group = recorder_ ? recorder_->beginGroup(OperationGroupKind::filterApplication, filter.get())
                                           : FrameRecorder::kNoGroup;
            output = draw();
            if (group != FrameRecorder::kNoGroup) {
                auto &operations = recorder_->group(group);
                operations.inputs.append(result->surface);
                if (output) {
                    operations.output = output->surface;
                }
                recorder_->endGroup(group);
            }
        };
        if (const auto *variableBlur = dynamic_cast<const VariableBlurFilter *>(filter.get())) {
            runInCore([&] { return drawVariableBlur(*variableBlur, inputs, backend, variableBlurGate_); });
        } else if (const auto *glass = dynamic_cast<const GlassBackgroundFilter *>(filter.get())) {
            runInCore([&] { return drawGlassBackground(*glass, inputs, backend, glassBackgroundGate_); });
        } else if (const auto *foreground = dynamic_cast<const GlassForegroundFilter *>(filter.get())) {
            runInCore([&] { return drawGlassForeground(*foreground, inputs, backend, glassForegroundGate_); });
        } else if (const auto *blur = dynamic_cast<const BlurFilter *>(filter.get())) {
            runInCore([&] {
                return backdrop ? drawBackdropGaussianBlur(
                                      *blur,
                                      layer.get(),
                                      *result,
                                      backend,
                                      *backdrop,
                                      !backdrop->reducedOutput,
                                      reusableInput,
                                      gaussianBlurGate_
                                  )
                                : drawGaussianBlur(*blur, layer.get(), *result, backend, gaussianBlurGate_);
            });
        } else if (const auto kind = pointwiseFilterKind(*filter)) {
            const auto *next = index + 1 < chain.nodes.size() ? &chain.nodes[index + 1] : nullptr;
            // The backdrop buffer runs both pointwise operations on the same texel grid.
            const bool combines =
                backdrop && *kind == PointwiseFilterKind::luminanceCurveMap &&
                static_cast<float>(static_cast<const LuminanceCurveMapFilter &>(*filter).amount()) != 0 &&
                !node.colorMatrix && next && !next->filter && next->colorMatrix &&
                backend.supportsLuminanceCurveColorMatrix();
            runInCore([&] {
                return drawPointwiseFilter(
                    *filter, inputs, backend, pointwiseFilterGates_[(size_t)*kind], combines ? next : nullptr
                );
            });
            if (combines) {
                ++index;
                if (rasterContext.frameMetrics) {
                    ++rasterContext.frameMetrics->filterApplications;
                }
            }
        } else {
            output = backend.applyFilter(filter, inputs);
        }
        if (!output || !output->surface) {
            return nullptr;
        }
        if (objectOf(output->surface) == objectOf(result->surface)) {
            // The input passed through: keep its region (a capture is a region of a larger target).
            auto unchanged = std::make_shared<RenderContent>(*result);
            unchanged->encoding = output->encoding;
            unchanged->state = stateForEncoding(output->encoding);
            result = unchanged;
        } else {
            const auto inputSurfaceSize = result->sourceSurfaceSize;
            auto produced = chainContentForLayer(layer, output->surface, output->encoding, rasterContext, !backend.isPlaceholderSurface(output->surface));
            produced->sourceSurfaceSize = inputSurfaceSize;
            if (backdrop && backdrop->reducedOutput && objectOf(backdrop->reducedOutput) == objectOf(output->surface)) {
                // A reduced output covers `outputRect` at `finalScale` relative to `bufferRect`.
                const auto &description = output->surface->description();
                const double outScale = rasterContext.renderScale * backdrop->finalScale;
                produced->frame = {
                    (backdrop->outputRect.x / static_cast<double>(backdrop->finalScale) - backdrop->bufferRect.x) /
                        rasterContext.renderScale,
                    (backdrop->outputRect.y / static_cast<double>(backdrop->finalScale) - backdrop->bufferRect.y) /
                        rasterContext.renderScale,
                    backdrop->outputRect.width / outScale,
                    backdrop->outputRect.height / outScale,
                };
                produced->atlasRect = produced->sampleRect = {0, 0, backdrop->outputRect.width / (double)description.allocatedWidth,
                    backdrop->outputRect.height / (double)description.allocatedHeight};
            }
            mayReuseColorOutput = output->hasClearPadding && produced->pooled && !node.colorMatrix &&
                                  !isProtected(objectOf(output->surface));
            advance(produced);
        }
        // Apply the following matrix in straight color after writing the blur output.
        if (node.colorMatrix) {
            FilterChainNode appended;
            appended.colorMatrix = node.colorMatrix;
            appended.colorMatrixMode = ipr::ColorMatrixMode::Unpremultiplied;
            appended.allowsInPlace = true;
            if (!drawMatrix(appended, last)) {
                return nullptr;
            }
        }
    }
    return result;
}

void FrameBuilder::prepareSourceSurfaces(const ContentList &contents, const CaptureTarget &capture, double renderScale) {
    struct Member {
        DeferredGroup *group;
        std::optional<Rect> region;
        const void *scope;
        Point origin;
    };
    std::vector<Member> members;
    // A group settled by an enclosing list's walk: a projected replay builds its own group objects for
    // the same instances.
    for (const auto &entry : contents) {
        const auto group = entry ? entry->deferredGroup : nullptr;
        if (!group || !group->capturesBackdrop) {
            continue;
        }
        if (const auto settled = frameSourceSurfaces_.find(group->context.instance); settled != frameSourceSurfaces_.end()) {
            group->sourceSurfaceSize = settled->second;
        }
    }
    const Size targetPixels{capture.pixelSize.width, capture.pixelSize.height};
    const std::function<void(const ContentList &, SourceSurfaceMapping, const void *)> collect =
        [&](const ContentList &entries, SourceSurfaceMapping mapping, const void *scope) {
            for (const auto &entry : entries) {
                const auto group = entry ? entry->deferredGroup : nullptr;
                if (!group) {
                    continue;
                }
                if (group->capturesBackdrop && !frameSourceSurfaces_.count(group->context.instance)) {
                    const Rect raster = standardized(group->rasterRect);
                    // The capture margin is in the layer's points; under a scale the group keeps the
                    // target's grid, so it grows the raster by the margin scaled per axis.
                    const double marginX = std::max(0.0, group->marginWidth) * group->context.mapping.scaleX;
                    const double marginY = std::max(0.0, group->marginWidth) * group->context.mapping.scaleY;
                    const Rect grown{raster.origin.x - marginX, raster.origin.y - marginY,
                        raster.size.width + 2 * marginX, raster.size.height + 2 * marginY};
                    members.push_back({group.get(), sourceSurfaceRegion(mapping.apply(grown), targetPixels, renderScale), scope, mapping.offset});
                }
                if (group->drawsChildrenInPlace()) {
                    // A backdrop group's or a corner mask's children lie in the list's space and read
                    // the destination's pixels, from the group's capture surface or in place.
                    collect(group->children, mapping, scope);
                    continue;
                }
                const auto layer = group->layer.lock();
                if (!layer || layer->isolatesCompositing()) {
                    continue;
                }
                const Point origin{rectMinX(group->rasterRect), rectMinY(group->rasterRect)};
                if (!group->projection) {
                    collect(group->children, mapping.translated(origin), scope);
                    continue;
                }
                const auto &matrix = *group->projection;
                const double projection[9] = {matrix[0], matrix[1], matrix[2], matrix[3], matrix[4], matrix[5],
                    matrix[6], matrix[7], matrix[8]};
                if (const auto projected = mapping.projected(origin, projection)) {
                    collect(group->children, *projected, group.get());
                }
            }
        };
    collect(contents, {{capture.offset.x, capture.offset.y}, 1, 1}, nullptr);
    for (const auto &member : members) {
        const std::optional<Rect> region = member.region;
        auto *group = member.group;
        group->sourceSurfaceSize = region ? sourceSurfaceSize(region->size) : Size{};
        frameSourceSurfaces_[group->context.instance] = group->sourceSurfaceSize;
    }
}

// MARK: - Outputs and barriers

FoldedColor FrameBuilder::layerOutputColor(size_t node) const {
    const auto &layer = *scene_.layers()[node];
    RenderContext layerColor;
    layerColor.opacity = scene_.opacity(node);
    if (!layer.filters().empty()) {
        const auto &chain = layerFilterChain(node);
        const auto &inherited = context(node) ? context(node)->tint : std::array<float, 3>{1, 1, 1};
        if (const auto fold = foldedColor(chain);
            !foldsIntoSubtree(scene_.opacity(node), chain, fold, inherited)) {
            applyFoldedColor(layerColor, fold);
        }
    }
    return {layerColor.opacity, layerColor.tint};
}

void FrameBuilder::publishLayerOutput(size_t node, const std::shared_ptr<RenderContent> &result, const RenderContext &context, const OutputCopier &copy) {
    const FoldedColor color = layerOutputColor(node);
    publishOutput(node, result, context, color.opacity, color.tint, rendererIdentity_, copy);
}

std::shared_ptr<RenderContent> FrameBuilder::barrierEntry(
    size_t node,
    bool capturesBackdrop,
    const ContentList &children,
    const RenderContext &childContext,
    const RasterRect &raster,
    double effectiveOpacity,
    const RenderContext &context
) const {
    const auto &layer = scene_.layers()[node];
    const auto &chain = layerFilterChain(node);
    RenderContext composite = context;
    composite.opacity = effectiveOpacity;
    if (const auto fold = foldedColor(chain);
        !foldsIntoSubtree(scene_.opacity(node), chain, fold, context.tint)) {
        applyFoldedColor(composite, fold);
    }
    return barrierForLayer(layer, capturesBackdrop, children, childContext, raster, chain, composite.opacity, composite.tint, context);
}

// MARK: - Offscreen layers

ContentList FrameBuilder::renderOffscreenLayer(size_t node, double effectiveOpacity, const RenderContext &context, FrameTraversalBackend &backend) {
    const auto &layer = scene_.layers()[node];
    const Rect boundingBox = layerBounds(node).boundingBox;
    RasterRect raster;
    std::shared_ptr<RenderContext> childContext;
    ContentList childContents;
    std::unique_ptr<RasterExecution> execution;
    // The chain value: the layer's own raster, then each filter's output.
    std::shared_ptr<RenderContent> result;
    const bool isSharedConsumer = node < sharedOffscreenSource_.size() && sharedOffscreenSource_[node] != noNode;
    const bool isSharedProducer = node < hasSharedOffscreenConsumers_.size() && hasSharedOffscreenConsumers_[node];
    if (isSharedConsumer) {
        const size_t sourceNode = sharedOffscreenSource_[node];
        if (sourceNode < sharedOffscreenResults_.size() && sharedOffscreenResults_[sourceNode].recorded) {
            const auto &shared = sharedOffscreenResults_[sourceNode];
            if (shared.failed) {
                return {renderStateEntry(layer, RenderState::Failed, colorEncoding())};
            }
            if (!shared.result) {
                return {};
            }
            raster = shared.raster;
            childContext = offscreenContextForLayer(node, context);
            if (!childContext) {
                return {renderStateEntry(layer, RenderState::Failed, colorEncoding())};
            }
            result = std::make_shared<RenderContent>(*shared.result);
            result->pooled = false;
        }
    }
    const bool reusedSharedOffscreen = result != nullptr;
    if (!reusedSharedOffscreen && dynamic_cast<const SDFLayer *>(layer.get())) {
        if (scene_.nodes()[node].hasMask) {
            // An SDF layer is a field route (`RenderRoute::Field`); its mask is not built.
            takeMaskContents(node);
            reportOnceForLayer(layer, LayerDiagnosticUnbuiltMask, "is an SDF layer with a mask, which is not built; drawn without it");
        }
        if (layerHasExplicitShadow(*layer)) {
            // Explicit layer shadows on an SDF layer are not currently supported in this route.
            shadowDiagnostics_.report(DiagnosticLevel::Error, "PathShadow",
                "ordinary shadows on an SDF layer require an unsupported composition route");
            return {renderStateEntry(layer, RenderState::Failed, colorEncoding())};
        }
        // An SDF layer draws its field and effect, not its sublayers: its element layers draw nothing, and the field surface is the layer's raster.
        if (isNullRect(boundingBox) || boundingBox.size.width <= 0 || boundingBox.size.height <= 0) {
            // A field without elements is a typed empty: its readers draw nothing from it.
            if (std::holds_alternative<SDFOutputEffect>(static_cast<const SDFLayer &>(*layer).effect())) {
                return {renderStateEntry(layer, RenderState::Empty, fieldEncoding(true))};
            }
            return {};
        }
        raster = offscreenRaster(layer, boundingBox, context);
        childContext = raster.valid ? offscreenContextForLayer(node, context) : nullptr;
        if (!childContext) {
            return {renderStateEntry(layer, RenderState::Failed, colorEncoding())};
        }
        ContentList elements;
        appendBackgroundContents(childContext->instance, elements);
        appendSublayerContents(childContext->instance, elements);
        execution = backend.rasterExecution(*childContext);
        result = renderSDFLayer(node, execution->context(), *execution);
        if (!result) {
            return {};
        }
        if (result->state == RenderState::Failed) {
            return {result};
        }
    }
    if (!result) {
        bool failed = false;
        auto offscreen = prepareOffscreenLayer(node, context, backend, failed);
        if (!offscreen) {
            if (isSharedProducer && node < sharedOffscreenResults_.size()) {
                sharedOffscreenResults_[node] = {true, failed, {}, nullptr};
            }
            return failed ? ContentList{renderStateEntry(layer, RenderState::Failed, colorEncoding())} : ContentList{};
        }
        raster = offscreen->raster;
        childContext = offscreen->childContext;
        childContents = std::move(offscreen->children);
        const SurfaceRef transparent = backend.transparentSurface();
        if ((dynamic_cast<PortalLayer *>(layer.get()) || dynamic_cast<LayerOutputContent *>(layer->content().get())) &&
            childContents.size() == 1 && childContents.front()->encoding.kind == RenderContentKind::Field) {
            result = childContents.front();
        } else if (scene_.composition().nodes[node].deferredComposite) {
            // A backdrop below needs the target beneath this group: the group is drawn at composite time, and its
            // image shadow and mask with it (`drawDeferredGroup`).
            auto barrier = barrierEntry(node, false, childContents, *childContext, raster, effectiveOpacity, context);
            if (scene_.nodes()[node].hasMask) {
                barrier->deferredGroup->masked = true;
                barrier->deferredGroup->maskContents = takeMaskContents(node);
            }
            return {barrier};
        } else if (childContents.empty() && transparent) {
            // Transparent input has no spatial detail. Keep the logical filter domain while avoiding a
            // full-sized allocation and an empty render pass.
            result = chainContentForLayer(layer, transparent, colorEncoding(), *childContext, false);
            result->atlasRect = result->sampleRect = {0, 0, 1, 1};
        } else {
            execution = backend.rasterExecution(*childContext);
            const SurfaceRef surface = execution->acquireRasterSurface();
            if (!surface) {
                if (isSharedProducer && node < sharedOffscreenResults_.size()) {
                    sharedOffscreenResults_[node] = {true, true, {}, nullptr};
                }
                return {renderStateEntry(layer, RenderState::Failed, colorEncoding())};
            }
            CaptureTarget localCapture = {surface, Size{childContext->drawablePixelSize.width, childContext->drawablePixelSize.height}, Point{}};
            // A meshed group is a surface in another space, where a backdrop's capture stops: a backdrop inside it
            // reads what the group drew before it, as in an isolated group (`meshReadsDestination`).
            const bool capturesOwnSurface = layer->isolatesCompositing() || scene_.composition().nodes[node].meshed;
            execution->drawList(childContents, surface, capturesOwnSurface ? &localCapture : nullptr);
            result = chainContentForLayer(layer, surface, colorEncoding(), *childContext, true);
        }
    }
    const auto &chain = layerFilterChain(node);
    const bool imageShadow = scene_.nodes()[node].hasImageShadow;
    const bool masked = scene_.nodes()[node].hasMask;
    if (!reusedSharedOffscreen) {
        if (!execution) {
            execution = backend.rasterExecution(*childContext);
        }
        // Draw the last filter directly into the destination when the chain allows it.
        // An image shadow's node needs its input as a surface: the chain's last node
        // does not draw into the destination.
        // Combining a mask requires its input as a surface too, so the last node draws into one.
        result = renderFilterNodes(
            chain, layer, result, *execution, {}, compositesFilterResultOnly(node) && !imageShadow && !masked
        );
        if (!result) {
            if (isSharedProducer && node < sharedOffscreenResults_.size()) {
                sharedOffscreenResults_[node] = {true, true, {}, nullptr};
            }
            return {renderStateEntry(layer, RenderState::Failed, colorEncoding())};
        }
    }
    publishLayerOutput(node, result, *childContext, [&](const OutputCopy &copy) {
        if (!execution) {
            execution = backend.rasterExecution(*childContext);
        }
        return execution->copyOutput(copy);
    });
    if (!reusedSharedOffscreen) {
        rememberRaster(result, node, raster, context.renderScale, childContext->targetMapping, backend);
        if (isSharedProducer && node < sharedOffscreenResults_.size()) {
            if (result->pooled && result->surface) {
                if (result->surface->description().lifetime == SurfaceLifetime::frame) {
                    frameOwnedSDFSurfaces_.push_back(result->surface);
                }
                result->pooled = false;
            }
            sharedOffscreenResults_[node] = {true, false, raster, std::make_shared<RenderContent>(*result)};
        }
    }
    // The fold's color is applied here when the subtree did not take it: the layer's group surface
    // (the combine node) carries the layer node's color.
    RenderContext composite = context;
    composite.opacity = effectiveOpacity;
    if (const auto fold = foldedColor(chain);
        !foldsIntoSubtree(scene_.opacity(node), chain, fold, context.tint)) {
        applyFoldedColor(composite, fold);
    }
    const auto clip = outputClipForLayer(*layer, context);
    const Rect rasterPoints = pointRect(raster, context.renderScale);
    // The layer's mask surface covers the entry's region in parent raster coordinates (`applyLayerMask`),
    // masking the layer's image, filters, and shadow together.
    const ContentList maskContents = masked ? takeMaskContents(node) : ContentList{};
    const auto applyMask = [&](RenderContent &target, const Rect &coverage) {
        bool failed = false;
        const Rect local = offsetRect(coverage, -rasterPoints.origin.x, -rasterPoints.origin.y);
        auto mask = drawLayerMask(node, maskContents, *childContext, local, [&backend](const RenderContext &maskContext) {
            return backend.rasterExecution(maskContext);
        }, failed);
        if (failed) {
            return false;
        }
        if (mask) {
            mask->frame = offsetRect(mask->frame, -local.origin.x, -local.origin.y);
            mask = entryCompositing(mask, layer, cropBounds(coverage), clip ? cropBounds(*clip) : std::nullopt, 1, {1, 1, 1},
                rasterMapping(context), cropBounds(boundingBox));
        }
        return applyLayerMask(target, mask.get(), layer->invertsMask());
    };
    auto entry = entryCompositing(result, layer, cropBounds(rasterPoints), clip ? cropBounds(*clip) : std::nullopt,
        composite.opacity, composite.tint, rasterMapping(context), cropBounds(boundingBox));
    if (entry && masked && !imageShadow && !applyMask(*entry, rasterPoints)) {
        entry = nullptr;
    }
    // A masked layer with an image shadow is masked below, once the shadow is drawn; its clip follows the mask.
    if (entry && !(masked && imageShadow)) {
        appendRoundedClip(*entry, *layer, context.mapping);
    }
    ContentList entries;
    std::shared_ptr<RenderContent> shadowEntry;
    if (imageShadow) {
        // Draw the image shadow into the destination, then composite the layer over it from the same
        // surface; evaluate the shadow domain in raster space.
        auto domain = invertedImageShadowDomain(*layer, context, clip);
        if (domain && rastersInLayerSpace(context)) {
            domain = context.mapping.inverse(*domain);
        }
        const Rect layerRasterRect = pointRect(raster, context.renderScale);
        Rect shadowRect;
        if (const auto shadow = imageShadowContent(layer, *result, *execution, layerRasterRect, domain, shadowRect)) {
            // A mask applies to the shadow and the layer together: they are grouped first.
            if (composite.opacity != 1 || composite.tint != std::array<float, 3>{1, 1, 1} || masked) {
                Rect groupRect;
                const auto grouped = imageShadowGroup(layer, result, shadow, shadowRect, layerRasterRect, *childContext,
                    [&backend](const RenderContext &group) {
                        return backend.rasterExecution(group);
                    },
                    groupRect);
                if (grouped) {
                    if (auto groupEntry = entryCompositing(grouped, layer, cropBounds(groupRect), clip ? cropBounds(*clip) : std::nullopt,
                            composite.opacity, composite.tint, rasterMapping(context), cropBounds(boundingBox))) {
                        if (!masked || applyMask(*groupEntry, groupRect)) {
                            entries.push_back(std::move(groupEntry));
                        }
                    }
                    return entries;
                }
            }
            shadowEntry = entryCompositing(shadow, layer, cropBounds(shadowRect), clip ? cropBounds(*clip) : std::nullopt,
                composite.opacity, composite.tint, rasterMapping(context), cropBounds(boundingBox));
        }
    }
    if (masked && imageShadow && entry) {
        // No shadow was drawn, or it could not be grouped: the layer alone is masked, and the shadow drawn
        // without the mask.
        if (applyMask(*entry, rasterPoints)) {
            appendRoundedClip(*entry, *layer, context.mapping);
        } else {
            entry = nullptr;
        }
    }
    appendImageShadowEntries(*layer, entry, shadowEntry, entries);
    return entries;
}

SurfaceRef FrameBuilder::colorMapSurface(
    const std::shared_ptr<const ImageSource> &source,
    const std::function<SurfaceRef(uint32_t, uint32_t, std::span<const uint8_t>)> &createSurface
) {
    if (!source || !createSurface) {
        return nullptr;
    }
    const Size size = source->pixelSize();
    if (!(size.width > 0) || !(size.height > 0) || !std::isfinite(size.width) || !std::isfinite(size.height)) {
        colorMapDiagnostics_.report(DiagnosticLevel::Error, "LuminanceColorMapFilter", "colorMap has invalid pixel dimensions");
        return nullptr;
    }
    const size_t width = static_cast<size_t>(std::ceil(size.width));
    const size_t height = static_cast<size_t>(std::ceil(size.height));
    const size_t maximum = static_cast<size_t>(std::max(1.0, std::floor(maximumTextureDimension_)));
    if (width == 0 || height == 0 || width > maximum || height > maximum ||
        width > std::numeric_limits<uint32_t>::max() || height > std::numeric_limits<uint32_t>::max() ||
        width > std::numeric_limits<size_t>::max() / 4 || height > std::numeric_limits<size_t>::max() / (width * 4)) {
        colorMapDiagnostics_.report(DiagnosticLevel::Error, "LuminanceColorMapFilter", "colorMap dimensions exceed backend limits");
        return nullptr;
    }
    const uint32_t texWidth = static_cast<uint32_t>(width);
    const uint32_t texHeight = static_cast<uint32_t>(height);
    auto &cached = colorMaps_[source];
    if (cached.surface && cached.width == texWidth && cached.height == texHeight) {
        colorMapDiagnostics_.reset();
        return cached.surface;
    }
    std::vector<uint8_t> pixels;
    if (!source->rasterize(width, height, size, pixels) || pixels.size() < width * height * 4) {
        colorMapDiagnostics_.report(DiagnosticLevel::Error, "LuminanceColorMapFilter", "colorMap rasterization failed");
        colorMaps_.erase(source);
        return nullptr;
    }
    SurfaceRef surface = createSurface(texWidth, texHeight, std::span<const uint8_t>(pixels.data(), width * height * 4));
    if (!surface) {
        colorMapDiagnostics_.report(DiagnosticLevel::Error, "LuminanceColorMapFilter", "the colour map surface could not be allocated");
        colorMaps_.erase(source);
        return nullptr;
    }
    cached = {texWidth, texHeight, surface};
    colorMapDiagnostics_.reset();
    return surface;
}

void FrameBuilder::collectColorMapResources() {
    std::erase_if(colorMaps_, [](const auto &entry) { return entry.first.expired(); });
}

void FrameBuilder::discardColorMapResources() {
    colorMaps_.clear();
}

std::vector<SurfaceRef> FrameBuilder::colorMapSurfaces() const {
    std::vector<SurfaceRef> surfaces;
    surfaces.reserve(colorMaps_.size());
    for (const auto &[source, entry] : colorMaps_) {
        if (entry.surface) {
            surfaces.push_back(entry.surface);
        }
    }
    return surfaces;
}

} // namespace ipr::rendering
