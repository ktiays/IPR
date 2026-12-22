//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameMetrics.h"
#include <charconv>
#include <iomanip>
#include <locale>
#include <sstream>

namespace ipr {

namespace {

void appendField(std::string &target, const char *key, unsigned long long value) {
    char buffer[32];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    target.append(key);
    target.push_back('=');
    target.append(buffer, result.ptr);
    target.push_back(' ');
}

void appendField(std::string &target, const char *key, bool value) {
    appendField(target, key, value ? 1ull : 0ull);
}

void appendField(std::string &target, const char *key, const char *value) {
    target.append(key);
    target.push_back('=');
    target.append(value);
    target.push_back(' ');
}

void appendField(std::string &target, const char *key, double value) {
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::fixed << std::setprecision(3) << value;
    target.append(key);
    target.push_back('=');
    target.append(stream.str());
    target.push_back(' ');
}

/// `surfaces`, `validPixels` and `allocatedPixels` summed over every reason, the frame target's
/// segments, and `reasons=` with `<reason>:<passes>:<surfaces>:<validPixels>:<allocatedPixels>`
/// for each reason with work, comma separated (`-` when none).
void appendReasonTotals(std::string &text, const FrameMetrics &metrics) {
    PassReasonTotals sum;
    std::string reasons;
    for (size_t index = 0; index < metrics.reasons.size(); ++index) {
        const auto &totals = metrics.reasons[index];
        if (totals.passes == 0 && totals.surfaces == 0) {
            continue;
        }
        sum.surfaces += totals.surfaces;
        sum.validPixels += totals.validPixels;
        sum.allocatedPixels += totals.allocatedPixels;
        if (!reasons.empty()) {
            reasons.push_back(',');
        }
        reasons.append(description(static_cast<RenderPassReason>(index)));
        for (const uint64_t value : {totals.passes, totals.surfaces, totals.validPixels, totals.allocatedPixels}) {
            reasons.push_back(':');
            reasons.append(std::to_string(value));
        }
    }
    appendField(text, "surfaces", (unsigned long long)sum.surfaces);
    appendField(text, "validPixels", (unsigned long long)sum.validPixels);
    appendField(text, "allocatedPixels", (unsigned long long)sum.allocatedPixels);
    appendField(text, "frameTargetSegments", (unsigned long long)metrics.frameTargetSegments);
    appendField(text, "reasons", reasons.empty() ? "-" : reasons.c_str());
}

} // namespace

const char *description(FrameStatus status) {
    switch (status) {
        case FrameStatus::notSubmitted:
            return "notSubmitted";
        case FrameStatus::skipped:
            return "skipped";
        case FrameStatus::submitted:
            return "submitted";
        case FrameStatus::completed:
            return "completed";
        case FrameStatus::error:
            return "error";
    }
    return "unknown";
}

std::string description(const FrameMetrics &metrics) {
    std::string text;
    appendField(text, "sequence", (unsigned long long)metrics.sequence);
    appendField(text, "submission", (unsigned long long)metrics.submission);
    appendField(text, "status", description(metrics.status));
    appendField(text, "completed", metrics.completed);
    appendField(text, "analysis", metrics.analysisMS);
    appendField(text, "resources", metrics.resourcesMS);
    appendField(text, "atlas", metrics.atlasMS);
    appendField(text, "composeCPU", metrics.composeMS);
    appendField(text, "finalCPU", metrics.finalEncodeMS);
    appendField(text, "encode", metrics.encodeMS);
    appendField(text, "wait", metrics.waitMS);
    appendField(text, "gpu", metrics.gpuMS);
    appendField(text, "gpuAvailable", metrics.gpuTimeAvailable);
    appendField(text, "completionLatency", metrics.completionLatencyMS);
    appendField(text, "total", metrics.totalMS);
    text.append("ms ");
    appendField(text, "layers", (unsigned long long)metrics.analyzedLayers);
    appendField(text, "recomputedLayers", (unsigned long long)metrics.recomputedLayers);
    appendField(text, "damageRects", (unsigned long long)metrics.damageRects);
    appendField(text, "damagePixels", (unsigned long long)metrics.damagePixels);
    appendField(text, "damageBoundsPixels", (unsigned long long)metrics.damageBoundsPixels);
    appendField(text, "fullDamage", (unsigned long long)metrics.fullDamage);
    appendField(text, "damageDrawnPixels", (unsigned long long)metrics.damageDrawnPixels);
    appendField(text, "culledLayers", (unsigned long long)metrics.culledLayers);
    appendField(text, "sceneVerifyMismatches", (unsigned long long)metrics.sceneVerifyMismatches);
    appendField(text, "culled", (unsigned long long)metrics.culledSubtrees);
    appendField(text, "atlasRasters", (unsigned long long)metrics.atlasRasterAttempts);
    appendField(text, "offscreen", (unsigned long long)metrics.offscreenGroups);
    appendField(text, "offscreenPixels", (unsigned long long)metrics.offscreenPixels);
    appendField(text, "filters", (unsigned long long)metrics.filterApplications);
    appendField(text, "projections", (unsigned long long)metrics.projectionPasses);
    appendField(text, "captures", (unsigned long long)metrics.backdropCaptures);
    appendField(text, "partialCaptures", (unsigned long long)metrics.partialBackdropCaptures);
    appendField(text, "capturePixels", (unsigned long long)metrics.backdropCapturePixels);
    appendField(text, "accumulatedCaptures", (unsigned long long)metrics.accumulatedCaptures);
    appendField(text, "transformedContainerAccumulatedCaptures", (unsigned long long)metrics.transformedContainerAccumulatedCaptures);
    appendField(text, "cornerMasks", (unsigned long long)metrics.cornerMasks);
    appendField(text, "cornerMaskRegions", (unsigned long long)metrics.cornerMaskRegions);
    appendField(text, "cornerMaskPixels", (unsigned long long)metrics.cornerMaskPixels);
    appendField(text, "cornerMaskAliases", (unsigned long long)metrics.cornerMaskAliases);
    appendField(text, "cornerMaskFallbacks", (unsigned long long)metrics.cornerMaskFallbacks);
    appendField(text, "cornerMaskFrameTargets", (unsigned long long)metrics.cornerMaskFrameTargets);
    appendField(text, "inPlaceBackdropStages", (unsigned long long)metrics.inPlaceBackdropStages);
    appendField(text, "compositePasses", (unsigned long long)metrics.compositePasses);
    appendField(text, "draws", (unsigned long long)metrics.compositeDrawCalls);
    appendField(text, "opaqueInstances", (unsigned long long)metrics.opaqueInstances);
    appendField(text, "blendedInstances", (unsigned long long)metrics.blendedInstances);
    appendField(text, "opaqueShadedPixels", (unsigned long long)metrics.opaqueShadedPixels);
    appendField(text, "blendedShadedPixels", (unsigned long long)metrics.blendedShadedPixels);
    appendField(text, "omittedClips", (unsigned long long)metrics.compositeOmittedClips);
    appendField(text, "splitEntries", (unsigned long long)metrics.compositeSplitEntries);
    appendField(text, "solidFills", (unsigned long long)metrics.solidFillEntries);
    appendField(text, "filterNodesInPlace", (unsigned long long)metrics.filterNodesInPlace);
    appendField(text, "filterNodesInDestination", (unsigned long long)metrics.filterNodesInDestination);
    appendField(text, "occluded", (unsigned long long)metrics.occludedEntries);
    appendField(text, "sdfFieldSurfaces", (unsigned long long)metrics.sdfFieldSurfaces);
    appendField(text, "sdfFieldPixels", (unsigned long long)metrics.sdfFieldPixels);
    appendField(text, "sdfElementDraws", (unsigned long long)metrics.sdfElementDraws);
    appendField(text, "sdfInlinedFields", (unsigned long long)metrics.sdfInlinedFields);
    appendField(text, "sdfEffectDraws", (unsigned long long)metrics.sdfEffectDraws);
    appendField(text, "sdfCacheGroups", (unsigned long long)metrics.sdfCacheGroups);
    appendField(text, "sdfCacheStores", (unsigned long long)metrics.sdfCacheStores);
    appendField(text, "sdfCacheHits", (unsigned long long)metrics.sdfCacheHits);
    appendField(text, "sdfCacheUnstored", (unsigned long long)metrics.sdfCacheUnstored);
    appendField(text, "sdfCacheBytes", (unsigned long long)metrics.sdfCacheBytes);
    appendField(text, "outputBytes", (unsigned long long)metrics.outputResidentBytes);
    appendField(text, "backdropBufferBytes", (unsigned long long)metrics.backdropBufferBytes);
    appendField(text, "earlyRetainedGroups", (unsigned long long)metrics.earlyRetainedGroups);
    appendField(text, "poolHits", (unsigned long long)metrics.poolHits);
    appendField(text, "poolAllocations", (unsigned long long)metrics.poolAllocations);
    appendField(text, "poolBytes", (unsigned long long)metrics.poolResidentBytes);
    appendField(text, "poolAllocatedBytes", (unsigned long long)metrics.poolAllocatedBytes);
    appendField(text, "poolTextures", (unsigned long long)metrics.poolTextures);
    appendField(text, "poolPeakInUse", (unsigned long long)metrics.poolPeakInUseBytes);
    appendField(text, "poolPeakResident", (unsigned long long)metrics.poolPeakResidentBytes);
    appendField(text, "poolIdle", (unsigned long long)metrics.poolIdleBytes);
    appendField(text, "poolEvictions", (unsigned long long)metrics.poolEvictions);
    appendField(text, "poolEvictedBytes", (unsigned long long)metrics.poolEvictedBytes);
    appendField(text, "poolOverrun", (unsigned long long)metrics.poolBudgetOverrunBytes);
    appendField(text, "poolRetired", (unsigned long long)metrics.poolRetiredInFlightBytes);
    appendField(text, "poolBudget", (unsigned long long)metrics.poolBudgetBytes);
    appendField(text, "poolWorkingSet", (unsigned long long)metrics.poolWorkingSetBytes);
    appendField(text, "cacheHits", (unsigned long long)metrics.rasterCacheHits);
    appendField(text, "cacheBytes", (unsigned long long)metrics.rasterCacheBytes);
    if (metrics.frameDigest != 0) {
        appendField(text, "digest", (unsigned long long)metrics.frameDigest);
    }
    appendField(text, "atlasBytes", (unsigned long long)metrics.atlasBytes);
    appendField(text, "dedicatedSlots", (unsigned long long)metrics.dedicatedSlots);
    appendField(text, "dedicatedBytes", (unsigned long long)metrics.dedicatedSlotBytes);
    appendField(text, "compositionBuilds", (unsigned long long)metrics.sceneCompositionBuilds);
    appendField(text, "dependencyBuilds", (unsigned long long)metrics.dependencyBuilds);
    appendField(text, "renderEncoders", (unsigned long long)metrics.renderEncoders);
    appendField(text, "blitEncoders", (unsigned long long)metrics.blitEncoders);
    appendField(text, "computeEncoders", (unsigned long long)metrics.computeEncoders);
    appendField(text, "blitPixels", (unsigned long long)metrics.blitPixels);
    appendField(text, "atlasDispatches", (unsigned long long)metrics.atlasDispatches);
    appendField(text, "atlasDispatchTexels", (unsigned long long)metrics.atlasDispatchTexels);
    appendField(text, "reopenedPasses", (unsigned long long)metrics.reopenedPasses);
    appendReasonTotals(text, metrics);
    appendField(text, "attachmentViolations", (unsigned long long)metrics.attachmentViolations);
    appendField(text, "unreadAttachmentWrites", (unsigned long long)metrics.unreadAttachmentWrites);
    appendField(text, "passDescriptors", (unsigned long long)metrics.passDescriptors);
    appendField(text, "bufferAllocs", (unsigned long long)metrics.bufferAllocations);
    appendField(text, "textureAllocs", (unsigned long long)metrics.textureAllocations);
    appendField(text, "redrawRequests", (unsigned long long)metrics.redrawRequests);
    appendField(text, "redrawCallbacks", (unsigned long long)metrics.redrawCallbacks);
    appendField(text, "skippedUnchanged", (unsigned long long)metrics.skippedUnchanged);
    appendField(text, "cacheMissAbsent", (unsigned long long)metrics.rasterCacheMissAbsent);
    appendField(text, "cacheMissPending", (unsigned long long)metrics.rasterCacheMissPending);
    appendField(text, "cacheMissRevision", (unsigned long long)metrics.rasterCacheMissRevision);
    appendField(text, "cacheMissRouting", (unsigned long long)metrics.rasterCacheMissRouting);
    appendField(text, "cacheMissGeometry", (unsigned long long)metrics.rasterCacheMissGeometry);
    appendField(text, "cacheIneligible", (unsigned long long)metrics.rasterCacheIneligible);
    appendField(text, "imageBytes", (unsigned long long)metrics.imageTextureBytes);
    appendField(text, "resourceBudget", (unsigned long long)metrics.resourceBudgetBytes);
    appendField(text, "resourceResident", (unsigned long long)metrics.resourceResidentBytes);
    appendField(text, "resourceRetired", (unsigned long long)metrics.resourceRetiredBytes);
    appendField(text, "resourceAdmissions", (unsigned long long)metrics.resourceAdmissions);
    appendField(text, "resourceRejections", (unsigned long long)metrics.resourceRejections);
    appendField(text, "resourceEvictions", (unsigned long long)metrics.resourceEvictions);
    text.pop_back();
    return text;
}

const char *description(RenderPassReason reason) {
    switch (reason) {
        case RenderPassReason::unattributed:
            return "unattributed";
        case RenderPassReason::final:
            return "final";
        case RenderPassReason::copy:
            return "copy";
        case RenderPassReason::groupOpacity:
            return "groupOpacity";
        case RenderPassReason::projection:
            return "projection";
        case RenderPassReason::clip:
            return "clip";
        case RenderPassReason::cornerMask:
            return "cornerMask";
        case RenderPassReason::shadow:
            return "shadow";
        case RenderPassReason::mesh:
            return "mesh";
        case RenderPassReason::mask:
            return "mask";
        case RenderPassReason::isolation:
            return "isolation";
        case RenderPassReason::filter:
            return "filter";
        case RenderPassReason::backdrop:
            return "backdrop";
        case RenderPassReason::outputConsumer:
            return "outputConsumer";
        case RenderPassReason::deferredGroup:
            return "deferredGroup";
        case RenderPassReason::snapshotBlit:
            return "snapshotBlit";
        case RenderPassReason::atlasUpdate:
            return "atlasUpdate";
        case RenderPassReason::content:
            return "content";
        case RenderPassReason::field:
            return "field";
        case RenderPassReason::clear:
            return "clear";
        case RenderPassReason::poison:
            return "poison";
    }
    return "unknown";
}

const char *description(EncoderKind kind) {
    switch (kind) {
        case EncoderKind::render:
            return "render";
        case EncoderKind::blit:
            return "blit";
        case EncoderKind::compute:
            return "compute";
    }
    return "unknown";
}

std::vector<std::string> passDescriptions(const FrameMetrics &metrics) {
    std::vector<std::string> lines;
    lines.reserve(metrics.passes.size() + metrics.draws.size());
    const auto layerText = [&](uint64_t layer) {
        std::string text = std::to_string(layer);
        const auto name = metrics.layerNames.find(layer);
        if (name != metrics.layerNames.end()) {
            text.push_back(':');
            text.append(name->second);
        }
        return text;
    };
    for (size_t index = 0; index < metrics.passes.size(); ++index) {
        const auto &pass = metrics.passes[index];
        std::string text = "IPR_PASS ";
        appendField(text, "sequence", (unsigned long long)metrics.sequence);
        appendField(text, "submission", (unsigned long long)metrics.submission);
        appendField(text, "pass", (unsigned long long)index);
        appendField(text, "kind", description(pass.kind));
        appendField(text, "reason", description(pass.reason));
        appendField(text, "layer", layerText(pass.layer).c_str());
        appendField(text, "width", (unsigned long long)pass.width);
        appendField(text, "height", (unsigned long long)pass.height);
        appendField(text, "validWidth", (unsigned long long)pass.validWidth);
        appendField(text, "validHeight", (unsigned long long)pass.validHeight);
        appendField(text, "format", (unsigned long long)pass.pixelFormat);
        appendField(text, "load", (unsigned long long)pass.loadAction);
        appendField(text, "store", (unsigned long long)pass.storeAction);
        appendField(text, "target", (unsigned long long)pass.target);
        appendField(text, "draws", (unsigned long long)pass.drawCount);
        text.pop_back();
        lines.push_back(std::move(text));
        for (uint32_t offset = 0; offset < pass.drawCount; ++offset) {
            const auto &draw = metrics.draws[pass.firstDraw + offset];
            std::string line = "IPR_DRAW ";
            appendField(line, "sequence", (unsigned long long)metrics.sequence);
            appendField(line, "pass", (unsigned long long)draw.pass);
            appendField(line, "draw", (unsigned long long)(pass.firstDraw + offset));
            appendField(line, "pipeline", draw.pipeline.empty() ? "unlabeled" : draw.pipeline.c_str());
            appendField(line, "instances", (unsigned long long)draw.instances);
            appendField(line, "shadedPixels", (unsigned long long)draw.shadedPixels);
            appendField(line, "unclipped", (unsigned long long)draw.unclippedInstances);
            appendField(line, "circularClip", (unsigned long long)draw.circularClipInstances);
            appendField(line, "continuousClip", (unsigned long long)draw.continuousClipInstances);
            appendField(line, "multipleClip", (unsigned long long)draw.multipleClipInstances);
            appendField(line, "edgeAA", (unsigned long long)draw.edgeAntialiasedInstances);
            std::string layers;
            for (uint32_t layer = 0; layer < draw.layerCount; ++layer) {
                if (!layers.empty()) {
                    layers.push_back(',');
                }
                layers.append(layerText(metrics.drawLayers[draw.firstLayer + layer]));
            }
            appendField(line, "layers", layers.empty() ? "-" : layers.c_str());
            line.pop_back();
            lines.push_back(std::move(line));
        }
    }
    return lines;
}

} // namespace ipr
