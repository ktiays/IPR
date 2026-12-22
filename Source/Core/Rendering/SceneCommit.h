//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RenderState.h"
#include "Scene/Filter.h"
#include "Scene/Layer.h"
#include "Scene/LayerContent.h"
#include "Scene/LayerOutput.h"

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ipr::rendering {

/// A layer whose state a commit carries.
struct CommittedLayer {
    uint64_t id = 0;
    /// The frozen state: a render copy holding no sublayers, content, filters or references.
    std::shared_ptr<const Layer> state;
    /// Render IDs in order. A background layer is part of its layer's own state.
    std::vector<uint64_t> sublayers;
    /// The mask's render ID (`Layer::mask`); 0 without one.
    uint64_t mask = 0;
    std::vector<uint64_t> filters;
    /// 0 without content and for intrinsic content, which the render copy makes itself.
    uint64_t content = 0;
    /// `Layer::referencedLayers` by render ID; 0 for an empty slot.
    std::vector<uint64_t> references;
    /// The model's `Layer::changeCounts`.
    std::array<uint64_t, Layer::kLayerChangeKindCount> changeCounts{};
};

/// A filter whose parameters a commit carries.
struct CommittedFilter {
    uint64_t id = 0;
    /// The frozen parameters, holding no layer; null for a filter that cannot be copied.
    std::shared_ptr<const Filter> state;
    /// The model itself when it cannot be copied (synchronous commits only).
    std::shared_ptr<Filter> shared;
    /// `Filter::referencedLayers` by render ID; 0 for an empty slot.
    std::vector<uint64_t> references;
};

/// A content whose state a commit carries.
struct CommittedContent {
    uint64_t id = 0;
    std::shared_ptr<const LayerContent> state;
    /// The model itself when it cannot be copied (synchronous commits only).
    std::shared_ptr<LayerContent> shared;
    /// For a layer output's content, the output it shows (a `CommittedOutput`); 0 otherwise.
    uint64_t output = 0;
};

/// A layer output a commit carries.
struct CommittedOutput {
    uint64_t id = 0;
    uint64_t source = 0;
    LayerOutputUpdateMode mode = LayerOutputUpdateMode::Live;
    uint64_t updateRevision = 0;
};

/// The model state one frame carries from the owning thread to the render tree. Immutable once built.
struct SceneCommit {
    uint64_t version = 0;
    uint64_t root = 0;
    /// In post-order: a layer's sublayers come before it.
    std::vector<CommittedLayer> layers;
    std::vector<CommittedFilter> filters;
    std::vector<CommittedContent> contents;
    std::vector<CommittedOutput> outputs;
    std::vector<uint64_t> removedLayers;
    std::vector<uint64_t> removedFilters;
    std::vector<uint64_t> removedContents;
    std::vector<uint64_t> removedOutputs;
    /// Outputs another renderer drew first (`LayerOutput::bindRenderer`, bound on the owning
    /// thread): their render copies refuse this renderer too.
    std::vector<uint64_t> refusedOutputs;
    /// An object that cannot be copied is shared with its model: the commit may only be applied
    /// on the owning thread.
    bool sharesModelObjects = false;

    bool empty() const {
        return layers.empty() && filters.empty() && contents.empty() && outputs.empty() && removedLayers.empty() &&
            removedFilters.empty() && removedContents.empty() && removedOutputs.empty() && refusedOutputs.empty();
    }
};

/// `newer` applied after `older`, as one commit: every record `newer` does not replace, and the
/// removals of both except the IDs `newer` records again. A mailbox replacing an unconsumed
/// commit merges it this way, so no state is lost.
SceneCommit mergedCommit(const SceneCommit &older, const SceneCommit &newer);

/// A content preparation state the renderer found, reported back to the model of the layer that
/// shows the content.
struct PreparationReport {
    uint64_t layer = 0;
    RenderState state = RenderState::Ready;
};

/// Builds commits from the model on the owning thread. The walk reaches the root's tree and
/// every tree a portal, a filter source or a layer output reads, and records each layer whose
/// commit revision moved, each filter and content whose revision moved, and every object the
/// previous commit had that the model no longer reaches.
class SceneCommitBuilder {
public:
    /// The commit that brings a render tree holding every earlier commit up to `root`'s model.
    /// The caller may add the refused outputs before handing it on.
    std::shared_ptr<SceneCommit> build(const std::shared_ptr<Layer> &root);

    /// Forgets the earlier commits: the next commit carries the whole model.
    void reset();

    /// Whether a filter or content that cannot be copied is shared with its model, which only a
    /// renderer on the owning thread may read (the default), or committed as a placeholder no
    /// renderer draws, reported as an error: commits for a render thread.
    void setSharesModelObjects(bool shares) { sharesModelObjects_ = shares; }

    /// Layers the last commit reached.
    size_t layerCount() const { return layers_.size(); }

    /// The layer outputs the last commit carried for the first time (owning thread).
    const std::vector<std::weak_ptr<LayerOutput>> &newOutputs() const { return newOutputs_; }

    /// Writes what the renderer found preparing contents into the models (owning thread).
    void applyPreparationReports(const std::vector<PreparationReport> &reports);

private:
    struct LayerEntry {
        std::weak_ptr<Layer> model;
        uint64_t revision = 0;
        uint64_t visit = 0;
    };

    struct Entry {
        uint64_t revision = 0;
        uint64_t visit = 0;
        /// A filter's references at the last commit that carried it: an external filter may
        /// name other sources without reporting a change.
        std::vector<uint64_t> references;
    };

    void visitLayer(const std::shared_ptr<Layer> &layer, SceneCommit &commit);
    void visitFilter(const std::shared_ptr<Filter> &filter, SceneCommit &commit);
    uint64_t visitContent(const std::shared_ptr<LayerContent> &content, SceneCommit &commit);
    uint64_t referenceID(const std::shared_ptr<Layer> &layer);

    std::unordered_map<uint64_t, LayerEntry> layers_;
    std::unordered_map<uint64_t, Entry> filters_;
    std::unordered_map<uint64_t, Entry> contents_;
    std::unordered_map<uint64_t, Entry> outputs_;
    /// Trees outside the root's that this commit reaches, by their topmost layer.
    std::vector<std::shared_ptr<Layer>> pendingTrees_;
    std::vector<std::weak_ptr<LayerOutput>> newOutputs_;
    uint64_t visit_ = 0;
    uint64_t version_ = 0;
    bool sharesModelObjects_ = true;
};

/// The render copies commits update, one per model object and keyed by render ID. It lives on
/// the thread that renders; nothing in it refers to a model object except objects a synchronous
/// commit shares.
class RenderTree {
public:
    /// Applies `commit`: creates the render copies of new IDs, copies the frozen state into the
    /// others through their setters, resolves references and sublayer lists, then drops the
    /// removed IDs. Refused outputs are bound to an identity no renderer has.
    void apply(const SceneCommit &commit);

    /// Drops every render copy.
    void clear();

    std::shared_ptr<Layer> root() const { return layer(root_); }
    std::shared_ptr<Layer> layer(uint64_t id) const;
    std::shared_ptr<Filter> filter(uint64_t id) const;
    std::shared_ptr<LayerContent> content(uint64_t id) const;
    std::shared_ptr<LayerOutput> output(uint64_t id) const;
    size_t layerCount() const { return layers_.size(); }

    /// The preparation states of render copies' contents that changed since the last call,
    /// for `SceneCommitBuilder::applyPreparationReports`. Contents shared with their model are
    /// not reported.
    std::vector<PreparationReport> takePreparationReports();

private:
    std::unordered_map<uint64_t, std::shared_ptr<Layer>> layers_;
    /// The model's change counts at the last commit that carried each layer.
    std::unordered_map<uint64_t, std::array<uint64_t, Layer::kLayerChangeKindCount>> appliedChangeCounts_;
    std::unordered_map<uint64_t, std::shared_ptr<Filter>> filters_;
    std::unordered_map<uint64_t, std::shared_ptr<LayerContent>> contents_;
    std::unordered_set<uint64_t> sharedContents_;
    std::unordered_map<uint64_t, std::shared_ptr<LayerOutput>> outputs_;
    std::unordered_map<uint64_t, uint64_t> outputRevisions_;
    std::unordered_map<uint64_t, RenderState> reportedStates_;
    uint64_t root_ = 0;
};

/// `layer` as `tree` holds it: a model layer resolves to its render copy by render ID. The layer
/// itself without a tree or when the tree does not hold it.
std::shared_ptr<Layer> resolvedLayer(const std::shared_ptr<Layer> &layer, const RenderTree *tree);

/// `filter.sourceLayers()` as `tree` holds them. A filter that cannot be copied is shared with its
/// model and names model layers; a render copy names render copies already.
std::vector<std::shared_ptr<Layer>> resolvedSourceLayers(const Filter &filter, const RenderTree *tree);

} // namespace ipr::rendering
