//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/SceneCommit.h"
#include "Diagnostics/Diagnostics.h"

#include <typeinfo>
#include <unordered_set>

namespace ipr::rendering {

namespace {

template <typename Record>
void mergeRecords(std::vector<Record> &merged, const std::vector<Record> &older, const std::vector<Record> &newer,
                  const std::unordered_set<uint64_t> &removedByNewer) {
    std::unordered_set<uint64_t> replaced;
    for (const auto &record : newer) {
        replaced.insert(record.id);
    }
    merged.reserve(older.size() + newer.size());
    for (const auto &record : older) {
        if (!replaced.contains(record.id) && !removedByNewer.contains(record.id)) {
            merged.push_back(record);
        }
    }
    merged.insert(merged.end(), newer.begin(), newer.end());
}

template <typename Record>
void mergeRemovals(std::vector<uint64_t> &merged, const std::vector<uint64_t> &older, const std::vector<uint64_t> &newer,
                   const std::vector<Record> &newerRecords) {
    std::unordered_set<uint64_t> recorded;
    for (const auto &record : newerRecords) {
        recorded.insert(record.id);
    }
    std::unordered_set<uint64_t> seen;
    for (const auto *list : {&older, &newer}) {
        for (const uint64_t id : *list) {
            if (!recorded.contains(id) && seen.insert(id).second) {
                merged.push_back(id);
            }
        }
    }
}

std::unordered_set<uint64_t> idSet(const std::vector<uint64_t> &ids) {
    return {ids.begin(), ids.end()};
}

template <typename Entry>
void collectRemoved(std::unordered_map<uint64_t, Entry> &entries, uint64_t visit, std::vector<uint64_t> &removed) {
    for (auto iterator = entries.begin(); iterator != entries.end();) {
        if (iterator->second.visit != visit) {
            removed.push_back(iterator->first);
            iterator = entries.erase(iterator);
        } else {
            ++iterator;
        }
    }
}

template <typename Value>
std::shared_ptr<Value> find(const std::unordered_map<uint64_t, std::shared_ptr<Value>> &values, uint64_t id) {
    if (id == 0) {
        return nullptr;
    }
    const auto iterator = values.find(id);
    return iterator == values.end() ? nullptr : iterator->second;
}

std::shared_ptr<Layer> topmostLayer(const std::shared_ptr<Layer> &layer) {
    Layer *topmost = layer.get();
    while (topmost->superlayer()) {
        topmost = topmost->superlayer();
    }
    return topmost->shared_from_this();
}

/// Commits a filter that cannot be copied for a render thread: it keeps the model's identity and
/// has no renderer implementation, so its layer is reported and not drawn.
class UnavailableFilter final : public Filter {
public:
    explicit UnavailableFilter(const Filter &model) : Filter(model) {}

    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<UnavailableFilter>(*this); }
};

/// Commits a content that cannot be copied for a render thread: renderers find no rasterizer for
/// it and report it unsupported, which reaches the model as a failed preparation.
class UnavailableContent final : public LayerContent {
public:
    explicit UnavailableContent(const LayerContent &model) : LayerContent(model) {}

    std::shared_ptr<LayerContent> makeCopy() const override { return std::make_shared<UnavailableContent>(*this); }
};

void reportUnavailable(const char *kind, const std::type_info &type) {
    static thread_local DiagnosticGate gate;
    gate.report(
        DiagnosticLevel::Error,
        "SceneCommit",
        std::string("a ") + kind + " without makeCopy cannot reach a render thread and is not drawn: " + type.name()
    );
}

} // namespace

SceneCommit mergedCommit(const SceneCommit &older, const SceneCommit &newer) {
    SceneCommit merged;
    merged.version = newer.version;
    merged.root = newer.root;
    merged.sharesModelObjects = older.sharesModelObjects || newer.sharesModelObjects;
    mergeRecords(merged.layers, older.layers, newer.layers, idSet(newer.removedLayers));
    mergeRecords(merged.filters, older.filters, newer.filters, idSet(newer.removedFilters));
    mergeRecords(merged.contents, older.contents, newer.contents, idSet(newer.removedContents));
    mergeRecords(merged.outputs, older.outputs, newer.outputs, idSet(newer.removedOutputs));
    mergeRemovals(merged.removedLayers, older.removedLayers, newer.removedLayers, newer.layers);
    mergeRemovals(merged.removedFilters, older.removedFilters, newer.removedFilters, newer.filters);
    mergeRemovals(merged.removedContents, older.removedContents, newer.removedContents, newer.contents);
    mergeRemovals(merged.removedOutputs, older.removedOutputs, newer.removedOutputs, newer.outputs);
    std::unordered_set<uint64_t> refused;
    for (const auto *list : {&older.refusedOutputs, &newer.refusedOutputs}) {
        for (const uint64_t id : *list) {
            if (refused.insert(id).second) {
                merged.refusedOutputs.push_back(id);
            }
        }
    }
    return merged;
}

std::shared_ptr<SceneCommit> SceneCommitBuilder::build(const std::shared_ptr<Layer> &root) {
    auto commit = std::make_shared<SceneCommit>();
    commit->version = ++version_;
    commit->root = root ? root->renderID() : 0;
    ++visit_;
    pendingTrees_.clear();
    newOutputs_.clear();
    if (root) {
        visitLayer(root, *commit);
    }
    // Visiting a tree can reach another one; the list grows while it is walked.
    for (size_t index = 0; index < pendingTrees_.size(); ++index) {
        const auto tree = pendingTrees_[index];
        visitLayer(tree, *commit);
    }
    pendingTrees_.clear();
    collectRemoved(layers_, visit_, commit->removedLayers);
    collectRemoved(filters_, visit_, commit->removedFilters);
    collectRemoved(contents_, visit_, commit->removedContents);
    collectRemoved(outputs_, visit_, commit->removedOutputs);
    return commit;
}

void SceneCommitBuilder::reset() {
    layers_.clear();
    filters_.clear();
    contents_.clear();
    outputs_.clear();
}

void SceneCommitBuilder::applyPreparationReports(const std::vector<PreparationReport> &reports) {
    for (const auto &report : reports) {
        const auto iterator = layers_.find(report.layer);
        if (iterator == layers_.end()) {
            continue;
        }
        const auto model = iterator->second.model.lock();
        if (!model) {
            continue;
        }
        // The renderer made the render copy's intrinsic content; the model's is made here, as
        // a renderer drawing the model would have.
        if (const auto content = model->hasIntrinsicContent() ? contentForLayer(model) : model->content()) {
            content->setPreparationState(report.state);
        }
    }
}

uint64_t SceneCommitBuilder::referenceID(const std::shared_ptr<Layer> &layer) {
    if (!layer) {
        return 0;
    }
    const auto iterator = layers_.find(layer->renderID());
    if (iterator == layers_.end() || iterator->second.visit != visit_) {
        pendingTrees_.push_back(topmostLayer(layer));
    }
    return layer->renderID();
}

void SceneCommitBuilder::visitLayer(const std::shared_ptr<Layer> &layer, SceneCommit &commit) {
    auto [iterator, inserted] = layers_.try_emplace(layer->renderID());
    if (!inserted && iterator->second.visit == visit_) {
        return;
    }
    iterator->second.visit = visit_;
    for (const auto &sublayer : layer->sublayers()) {
        visitLayer(sublayer, commit);
    }
    if (const auto &mask = layer->mask()) {
        visitLayer(mask, commit);
    }
    for (const auto &filter : layer->filters()) {
        visitFilter(filter, commit);
    }
    const uint64_t contentID = layer->hasIntrinsicContent() ? 0 : visitContent(layer->content(), commit);
    const auto referenced = layer->referencedLayers();
    std::vector<uint64_t> references;
    references.reserve(referenced.size());
    for (const auto &reference : referenced) {
        references.push_back(referenceID(reference));
    }
    // The entry may have moved while the sublayers were visited.
    auto &entry = layers_.at(layer->renderID());
    if (!inserted && entry.revision == layer->commitRevision()) {
        return;
    }
    entry.model = layer;
    entry.revision = layer->commitRevision();
    auto state = layer->makeRenderCopy();
    const Layer &copied = *state;
    const Layer &model = *layer;
    if (typeid(copied) != typeid(model)) {
        static thread_local DiagnosticGate gate;
        gate.report(
            DiagnosticLevel::Error,
            "SceneCommit",
            std::string("a layer type without makeRenderCopy is committed as its base type: ") + typeid(model).name()
        );
    }
    state->copyRenderState(*layer);
    CommittedLayer record;
    record.id = layer->renderID();
    record.state = std::move(state);
    record.sublayers.reserve(layer->sublayers().size());
    for (const auto &sublayer : layer->sublayers()) {
        record.sublayers.push_back(sublayer->renderID());
    }
    record.mask = layer->mask() ? layer->mask()->renderID() : 0;
    record.filters.reserve(layer->filters().size());
    for (const auto &filter : layer->filters()) {
        record.filters.push_back(filter->renderID());
    }
    record.content = contentID;
    record.references = std::move(references);
    record.changeCounts = layer->changeCounts();
    commit.layers.push_back(std::move(record));
}

void SceneCommitBuilder::visitFilter(const std::shared_ptr<Filter> &filter, SceneCommit &commit) {
    auto [iterator, inserted] = filters_.try_emplace(filter->renderID());
    auto &entry = iterator->second;
    const bool visited = !inserted && entry.visit == visit_;
    entry.visit = visit_;
    const auto referenced = filter->referencedLayers();
    std::vector<uint64_t> references;
    references.reserve(referenced.size());
    for (const auto &reference : referenced) {
        references.push_back(referenceID(reference));
    }
    // A shared filter keeps naming model sources; their trees are committed for it to resolve.
    for (const auto &source : filter->sourceLayers()) {
        referenceID(source);
    }
    if (visited || (!inserted && entry.revision == filter->revision() && entry.references == references)) {
        return;
    }
    entry.revision = filter->revision();
    entry.references = references;
    CommittedFilter record;
    record.id = filter->renderID();
    if (auto state = filter->makeCopy()) {
        if (sharesModelObjects_ || state->resolveOwningThreadInputs()) {
            state->setReferencedLayers(std::vector<std::shared_ptr<Layer>>(referenced.size()));
            record.state = std::move(state);
        } else {
            const Filter &model = *filter;
            static thread_local DiagnosticGate gate;
            gate.report(
                DiagnosticLevel::Error,
                "SceneCommit",
                std::string("filter whose owning-thread inputs could not be resolved is not applied on the render thread: ") +
                    typeid(model).name()
            );
            record.state = std::make_shared<UnavailableFilter>(model);
        }
    } else if (sharesModelObjects_) {
        record.shared = filter;
        commit.sharesModelObjects = true;
    } else {
        const Filter &model = *filter;
        reportUnavailable("filter", typeid(model));
        record.state = std::make_shared<UnavailableFilter>(model);
    }
    record.references = std::move(references);
    commit.filters.push_back(std::move(record));
}

uint64_t SceneCommitBuilder::visitContent(const std::shared_ptr<LayerContent> &content, SceneCommit &commit) {
    if (!content) {
        return 0;
    }
    const uint64_t id = content->renderID();
    auto [iterator, inserted] = contents_.try_emplace(id);
    auto &entry = iterator->second;
    const bool visited = !inserted && entry.visit == visit_;
    entry.visit = visit_;
    const auto *outputContent = dynamic_cast<const LayerOutputContent *>(content.get());
    uint64_t outputID = 0;
    if (outputContent && outputContent->output()) {
        const auto &output = outputContent->output();
        outputID = output->renderID();
        auto [outputIterator, outputInserted] = outputs_.try_emplace(outputID);
        const bool outputVisited = !outputInserted && outputIterator->second.visit == visit_;
        outputIterator->second.visit = visit_;
        const uint64_t sourceID = referenceID(output->sourceLayer());
        auto &outputEntry = outputs_.at(outputID);
        if (outputInserted) {
            newOutputs_.push_back(output);
        }
        if (!outputVisited && (outputInserted || outputEntry.revision != output->updateRevision())) {
            outputEntry.revision = output->updateRevision();
            commit.outputs.push_back({outputID, sourceID, output->updateMode(), output->updateRevision()});
        }
    }
    auto &contentEntry = contents_.at(id);
    if (visited || (!inserted && contentEntry.revision == content->revision())) {
        return id;
    }
    contentEntry.revision = content->revision();
    CommittedContent record;
    record.id = id;
    if (outputContent) {
        record.output = outputID;
    } else if (auto state = content->makeCopy()) {
        if (sharesModelObjects_ || state->resolveOwningThreadInputs()) {
            record.state = std::move(state);
        } else {
            const LayerContent &model = *content;
            static thread_local DiagnosticGate gate;
            gate.report(
                DiagnosticLevel::Error,
                "SceneCommit",
                std::string("content whose owning-thread inputs could not be resolved is not drawn on the render thread: ") +
                    typeid(model).name()
            );
            record.state = std::make_shared<UnavailableContent>(model);
        }
    } else if (sharesModelObjects_) {
        record.shared = content;
        commit.sharesModelObjects = true;
    } else {
        const LayerContent &model = *content;
        reportUnavailable("content", typeid(model));
        record.state = std::make_shared<UnavailableContent>(model);
    }
    commit.contents.push_back(std::move(record));
    return id;
}

void RenderTree::apply(const SceneCommit &commit) {
    // Creation: a render copy for every new ID.
    std::unordered_set<uint64_t> newFilters;
    std::unordered_set<uint64_t> newContents;
    std::unordered_set<uint64_t> newOutputs;
    for (const auto &record : commit.layers) {
        if (!layers_.contains(record.id)) {
            layers_.emplace(record.id, record.state->makeRenderCopy());
        }
    }
    std::unordered_map<Filter *, std::shared_ptr<Filter>> replacedFilters;
    for (const auto &record : commit.filters) {
        const auto existing = filters_.find(record.id);
        if (existing == filters_.end()) {
            filters_.emplace(record.id, record.state ? record.state->makeCopy() : record.shared);
            newFilters.insert(record.id);
        } else if (record.state && existing->second) {
            const Filter &current = *existing->second;
            const Filter &incoming = *record.state;
            if (typeid(current) != typeid(incoming)) {
                auto replacement = record.state->makeCopy();
                replacedFilters.emplace(existing->second.get(), replacement);
                existing->second = std::move(replacement);
                newFilters.insert(record.id);
            }
        }
    }
    for (const auto &record : commit.contents) {
        if (!contents_.contains(record.id) && record.output == 0) {
            contents_.emplace(record.id, record.state ? record.state->makeCopy() : record.shared);
            newContents.insert(record.id);
            if (!record.state) {
                sharedContents_.insert(record.id);
            }
        }
    }

    // State: the frozen state through the setters, so each copy reports what its model did.
    std::vector<std::array<uint64_t, Layer::kLayerChangeKindCount>> countsBefore;
    countsBefore.reserve(commit.layers.size());
    for (const auto &record : commit.layers) {
        auto &copy = *layers_.at(record.id);
        countsBefore.push_back(copy.changeCounts());
        copy.copyRenderState(*record.state);
    }
    for (const auto &record : commit.outputs) {
        const auto existing = outputs_.find(record.id);
        if (existing == outputs_.end()) {
            outputs_.emplace(record.id, std::make_shared<LayerOutput>(layer(record.source), record.mode, record.id));
            outputRevisions_[record.id] = record.updateRevision;
            newOutputs.insert(record.id);
        } else if (outputRevisions_[record.id] != record.updateRevision) {
            outputRevisions_[record.id] = record.updateRevision;
            existing->second->requestUpdate();
        }
    }
    static const std::shared_ptr<void> foreignRenderer = std::make_shared<int>(0);
    for (const uint64_t id : commit.refusedOutputs) {
        if (const auto copy = output(id)) {
            copy->bindRenderer(foreignRenderer);
        }
    }
    for (const auto &record : commit.contents) {
        if (record.output != 0) {
            if (!contents_.contains(record.id)) {
                contents_.emplace(record.id, std::make_shared<LayerOutputContent>(output(record.output), record.id));
            }
            continue;
        }
        if (!record.state || newContents.contains(record.id)) {
            continue;
        }
        auto &content = *contents_.at(record.id);
        content.copyParameters(*record.state);
        content.didChange();
    }
    for (const auto &record : commit.filters) {
        if (!record.state) {
            continue;
        }
        auto &filter = *filters_.at(record.id);
        const bool created = newFilters.contains(record.id);
        if (!created) {
            filter.copyParameters(*record.state);
        }
        std::vector<std::shared_ptr<Layer>> references;
        references.reserve(record.references.size());
        for (const uint64_t id : record.references) {
            references.push_back(layer(id));
        }
        filter.setReferencedLayers(references);
        if (!created) {
            filter.didChange();
        }
    }

    // Structure: filters, content and references by ID, then the sublayer lists. Detaching
    // every sublayer that moved before attaching any keeps each step free of cycles.
    for (const auto &record : commit.layers) {
        auto &copy = *layers_.at(record.id);
        std::vector<std::shared_ptr<Filter>> filters;
        filters.reserve(record.filters.size());
        for (const uint64_t id : record.filters) {
            if (auto value = filter(id)) {
                filters.push_back(std::move(value));
            }
        }
        if (copy.filters() != filters) {
            copy.setFilters(std::move(filters));
        }
        if (!copy.hasIntrinsicContent()) {
            const auto value = content(record.content);
            if (copy.content() != value) {
                copy.setContent(value);
            }
        }
        std::vector<std::shared_ptr<Layer>> references;
        references.reserve(record.references.size());
        for (const uint64_t id : record.references) {
            references.push_back(layer(id));
        }
        if (copy.referencedLayers() != references) {
            copy.setReferencedLayers(references);
        }
    }
    if (!replacedFilters.empty()) {
        for (auto &[id, copy] : layers_) {
            auto list = copy->filters();
            bool changed = false;
            for (auto &entry : list) {
                if (const auto replacement = replacedFilters.find(entry.get()); replacement != replacedFilters.end()) {
                    entry = replacement->second;
                    changed = true;
                }
            }
            if (changed) {
                copy->setFilters(std::move(list));
            }
        }
    }
    for (const auto &record : commit.layers) {
        auto &copy = *layers_.at(record.id);
        std::unordered_set<uint64_t> listed(record.sublayers.begin(), record.sublayers.end());
        const auto current = copy.sublayers();
        for (const auto &sublayer : current) {
            if (!listed.contains(sublayer->renderID())) {
                sublayer->removeFromSuperlayer();
            }
        }
        if (copy.mask() && copy.mask()->renderID() != record.mask) {
            copy.setMask(nullptr);
        }
    }
    // Only the sublayers out of place are inserted or moved: each one reports its attachment,
    // as the model's did.
    for (const auto &record : commit.layers) {
        auto &copy = *layers_.at(record.id);
        size_t position = 0;
        for (const uint64_t id : record.sublayers) {
            auto sublayer = layer(id);
            if (!sublayer) {
                continue;
            }
            const auto &current = copy.sublayers();
            if (position >= current.size() || current[position] != sublayer) {
                copy.insertSublayer(std::move(sublayer), position);
            }
            ++position;
        }
    }
    // Masks after the sublayer lists: a mask taken from another layer leaves it as `setMask` moves it.
    for (const auto &record : commit.layers) {
        auto &copy = *layers_.at(record.id);
        auto mask = layer(record.mask);
        if (copy.mask() != mask) {
            copy.setMask(std::move(mask));
        }
    }

    // Changes the model reported with no new value: each kind the model reported since the last
    // commit and the copy did not report while taking the state is reported once, a sublayer
    // added again where it was among them. Hierarchy changes follow from the sublayer lists.
    constexpr LayerChange repeatedKinds[] = {LayerChange::Layout, LayerChange::Composition, LayerChange::Attachment, LayerChange::Content, LayerChange::Filters};
    for (size_t index = 0; index < commit.layers.size(); ++index) {
        const auto &record = commit.layers[index];
        auto [applied, inserted] = appliedChangeCounts_.try_emplace(record.id, record.changeCounts);
        if (!inserted) {
            auto &copy = *layers_.at(record.id);
            for (const LayerChange kind : repeatedKinds) {
                const auto slot = static_cast<size_t>(kind);
                if (record.changeCounts[slot] != applied->second[slot] && copy.changeCounts()[slot] == countsBefore[index][slot]) {
                    copy.repeatChange(kind);
                }
            }
            applied->second = record.changeCounts;
        }
    }

    // Removal.
    for (const uint64_t id : commit.removedLayers) {
        const auto iterator = layers_.find(id);
        if (iterator == layers_.end()) {
            continue;
        }
        // A removed layer's superlayer is removed too or recorded without it.
        const auto removed = iterator->second;
        layers_.erase(iterator);
        appliedChangeCounts_.erase(id);
        reportedStates_.erase(id);
        if (removed->superlayer() && !layers_.contains(removed->superlayer()->renderID())) {
            removed->removeFromSuperlayer();
        }
    }
    for (const uint64_t id : commit.removedFilters) {
        filters_.erase(id);
    }
    for (const uint64_t id : commit.removedContents) {
        contents_.erase(id);
        sharedContents_.erase(id);
    }
    for (const uint64_t id : commit.removedOutputs) {
        outputs_.erase(id);
        outputRevisions_.erase(id);
    }
    root_ = commit.root;
}

void RenderTree::clear() {
    layers_.clear();
    appliedChangeCounts_.clear();
    filters_.clear();
    contents_.clear();
    sharedContents_.clear();
    outputs_.clear();
    outputRevisions_.clear();
    reportedStates_.clear();
    root_ = 0;
}

std::shared_ptr<Layer> RenderTree::layer(uint64_t id) const {
    return find(layers_, id);
}

std::shared_ptr<Filter> RenderTree::filter(uint64_t id) const {
    return find(filters_, id);
}

std::shared_ptr<LayerContent> RenderTree::content(uint64_t id) const {
    return find(contents_, id);
}

std::shared_ptr<LayerOutput> RenderTree::output(uint64_t id) const {
    return find(outputs_, id);
}

std::shared_ptr<Layer> resolvedLayer(const std::shared_ptr<Layer> &layer, const RenderTree *tree) {
    if (!tree || !layer) {
        return layer;
    }
    auto copy = tree->layer(layer->renderID());
    return copy ? copy : layer;
}

std::vector<std::shared_ptr<Layer>> resolvedSourceLayers(const Filter &filter, const RenderTree *tree) {
    auto sources = filter.sourceLayers();
    if (tree) {
        for (auto &source : sources) {
            source = resolvedLayer(source, tree);
        }
    }
    return sources;
}

std::vector<PreparationReport> RenderTree::takePreparationReports() {
    std::vector<PreparationReport> reports;
    for (const auto &[id, copy] : layers_) {
        const auto &value = copy->content();
        if (!value) {
            continue;
        }
        // Shared content is the model's own.
        if (!copy->hasIntrinsicContent() && sharedContents_.contains(value->renderID())) {
            continue;
        }
        const RenderState state = value->preparationState();
        const auto [reported, inserted] = reportedStates_.try_emplace(id, state);
        if (!inserted && reported->second == state) {
            continue;
        }
        reported->second = state;
        if (inserted && state == RenderState::Ready) {
            continue;
        }
        reports.push_back({id, state});
    }
    return reports;
}

} // namespace ipr::rendering
