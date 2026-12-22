//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <array>
#include "Scene/ChangeObservers.h"
#include "Scene/Color.h"
#include "Scene/CornerRadii.h"
#include "Scene/LayerProperty.h"
#include "Scene/Transform3D.h"
#include "Path/PathGeometry.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>
#include <utility>
#include <optional>
#include <string>

namespace ipr {

enum class CornerCurve : uint8_t {
    Circular,
    Continuous,
};

/// A layer's compositing filter. Every mode but source-over draws the layer as a group.
enum class CompositingMode : uint8_t {
    SourceOver,
    DestinationOut,
    DestinationIn,
    Multiply,
};

struct Point {
    double x = 0;
    double y = 0;
    bool operator==(const Point &) const = default;
};

struct Size {
    double width = 0;
    double height = 0;
    bool operator==(const Size &) const = default;
};

struct Rect {
    Point origin;
    Size size;

    Rect() = default;

    Rect(double x, double y, double width, double height) : origin{x, y}, size{width, height} {}

    bool operator==(const Rect &) const = default;
};

enum class ContentGravity {
    Bottom,
    BottomLeft,
    BottomRight,
    Center,
    Left,
    Resize,
    ResizeAspect,
    ResizeAspectFill,
    Right,
    Top,
    TopLeft,
    TopRight,
};

/// How a layer's content is sampled where it is drawn smaller (minification) or larger
/// (magnification) than its raster.
enum class ContentFilter : uint8_t {
    /// Bilinear sampling of the full raster (the default for both): a minified image keeps
    /// high-frequency detail and aliases without mipmap filtering.
    Linear,
    /// The nearest texel.
    Nearest,
    /// Bilinear sampling of a mipmapped raster, averaging a minified image; for magnification it
    /// samples as Linear.
    Trilinear,
};

/// The edges of a layer's content that are antialiased when the layer allows edge antialiasing
/// (bitmask: min-x = 1, max-x = 2, min-y = 4, max-y = 8; IPR's y axis points down).
enum EdgeAntialiasingMask : uint8_t {
    EdgeAntialiasingMinXEdge = 1,
    EdgeAntialiasingMaxXEdge = 2,
    EdgeAntialiasingMinYEdge = 4,
    EdgeAntialiasingMaxYEdge = 8,
    EdgeAntialiasingAllEdges = 15,
};

enum class LayerChange {
    Layout,
    Composition,
    Hierarchy,
    Attachment,
    Content,
    Filters,
};

class Filter;
class LayerContent;
class MeshTransform;

/// A process-unique, never reused identity, shared by layers, filters, contents and layer
/// outputs.
uint64_t nextRenderID();

class Layer : public std::enable_shared_from_this<Layer> {
    public:
    Layer();
    virtual ~Layer();

    virtual bool hasIntrinsicContent() const {
        return false;
    }

    /// A process-unique, never reused identity for diagnostics and render instance keys; unlike
    /// the address, it cannot collide with a layer destroyed earlier. A render copy keeps its
    /// model's.
    uint64_t renderID() const {
        return renderID_;
    }

    const std::optional<std::string> &name() const {
        return name_;
    }

    void setName(std::optional<std::string> name);

    /// Advances on every change the layer reports and on a new name: a scene commit copies the
    /// layer when it moved.
    uint64_t commitRevision() const {
        return commitRevision_;
    }

    /// A layer of this type with this layer's render ID and intrinsic content kind but no other
    /// state: the render copy of this layer, or the frozen copy of its state. A subclass that
    /// does not override it cannot be committed.
    virtual std::shared_ptr<Layer> makeRenderCopy() const;
    /// Copies the render state of `source`, a layer of this type, through the setters, so the
    /// copy reports the changes the model reported. Sublayers, content, filters and referenced
    /// layers are not copied.
    virtual void copyRenderState(const Layer &source);

    /// The other layers this layer reads, one slot each whether or not it is set, in a fixed
    /// order: a portal's source. Commits freeze them by render ID.
    virtual std::vector<std::shared_ptr<Layer>> referencedLayers() const {
        return {};
    }

    virtual void setReferencedLayers(const std::vector<std::shared_ptr<Layer>> &layers) {}

    static constexpr size_t kLayerChangeKindCount = 6;

    /// The changes of each kind the layer reported, by `LayerChange`. A layer reports some with
    /// no new value (`setNeedsContentUpdate`, a path set again); a scene commit repeats on the
    /// render copy each kind the model reported and copying its state did not.
    const std::array<uint64_t, kLayerChangeKindCount> &changeCounts() const {
        return changeCounts_;
    }

    /// Reports a change of `change`'s kind without a new value.
    void repeatChange(LayerChange change);

    virtual bool capturesBackdrop() const {
        return false;
    }

    Layer(const Layer &) = delete;
    Layer &operator=(const Layer &) = delete;

    // Explicit, synchronous value matching on the owning thread. Source ownership is weak.
    // Installing copies current values. Later source writes update only the changed properties.
    // Direct target writes keep the declaration and last until the next matching source change.
    // Removing a match or destroying its source leaves the last actual target values in place.
    void setPropertyMatch(const std::shared_ptr<Layer> &source, LayerProperty properties);

    void removePropertyMatches(LayerProperty properties = LayerProperty::All);

    std::shared_ptr<Layer> propertyMatchSource(LayerProperty property) const;

    // The platform bridge receives redraw requests from changes made through either API.
    void setChangeHandler(std::function<void(LayerChange)> handler) {
        changeObservers_.set(this, std::move(handler));
    }

    const std::shared_ptr<LayerContent> &content() const {
        return content_;
    }

    void setContent(std::shared_ptr<LayerContent> content);
    void initializeIntrinsicContent(std::shared_ptr<LayerContent> content);

    const std::vector<std::shared_ptr<Filter>> &filters() const {
        return filters_;
    }

    void setFilters(std::vector<std::shared_ptr<Filter>> filters);

    void addChangeObserver(const void *owner, std::function<void(LayerChange)> handler) {
        changeObservers_.set(owner, std::move(handler));
    }

    void removeChangeObserver(const void *owner) {
        changeObservers_.remove(owner);
    }

    void addRenderingObserver(const void *owner, std::function<void(Layer &, LayerChange)> handler) {
        renderingObservers_.set(owner, std::move(handler));
    }

    void removeRenderingObserver(const void *owner) {
        renderingObservers_.remove(owner);
    }

    void setRenderingChangeHandler(std::function<void(Layer &, LayerChange)> handler) {
        renderingObservers_.set(this, std::move(handler));
    }

    uint64_t rasterRevision() const {
        return rasterRevision_;
    }

    /// Counts the invalidations that started at this layer: its own content, geometry, filters
    /// and composition changes. A sublayer's changes reach `rasterRevision` but not this count,
    /// so a renderer can describe the layer's own content without its subtree.
    uint64_t localRevision() const {
        return localRevision_;
    }

    void invalidateRaster();
    void setNeedsRedraw();
    void setNeedsContentUpdate();
    /// Delivers a change observed on another layer, typically a portal's source outside this
    /// layer's tree, to this layer's rendering observers and to those of its ancestors. The changed
    /// layer and the kind are preserved so a renderer can invalidate exactly what changed. Raster
    /// revisions and change observers are not touched: a consumer requests its own redraw first.
    /// `changed` may be in its destructor (`LayerChange::Hierarchy`); observers must not take
    /// ownership of it.
    void forwardChange(Layer &changed, LayerChange change, bool notifiesChangeObservers = false);

    Layer *superlayer() const {
        return superlayer_;
    }

    const std::vector<std::shared_ptr<Layer>> &sublayers() const {
        return sublayers_;
    }

    /// The color drawn under the layer's content over its bounds:
    /// rounded with the layer's corner radii and curve whether or not the layer clips to its
    /// bounds, and clear by default. The content and the sublayers draw over it.
    const Color &backgroundColor() const {
        return backgroundColor_;
    }

    bool setBackgroundColor(Color color);

    /// The shape layer the background color is drawn with, from the first visible background
    /// color on: it fills the bounds with the color, matching the corner radii and curve. It is
    /// not a sublayer; renderers draw it first, under the layer's own content, and reach it with
    /// `forEachRenderedSublayer`.
    const std::shared_ptr<Layer> &backgroundLayer() const {
        return backgroundLayer_;
    }

    /// Visits the layers drawn inside this one in drawing order: the background layer, which
    /// draws under the layer's own content, and then the sublayers.
    template <typename Visit> void forEachRenderedSublayer(Visit &&visit) const {
        if (backgroundLayer_) {
            visit(backgroundLayer_);
        }
        for (const auto &sublayer : sublayers_) {
            visit(sublayer);
        }
    }

    const std::shared_ptr<Layer> &mask() const {
        return mask_;
    }

    bool setMask(std::shared_ptr<Layer> mask);

    /// The layer this layer is the mask of: its superlayer when this layer is that layer's mask,
    /// otherwise null.
    Layer *maskedLayer() const;

    /// Whether the mask's complement masks the layer (multiplied by one minus the mask's alpha).
    /// False by default.
    bool invertsMask() const {
        return invertsMask_;
    }

    bool setInvertsMask(bool inverts);

    bool isDescendantOfLayer(const Layer *layer) const;
    void addSublayer(std::shared_ptr<Layer> sublayer);
    /// Inserts `sublayer` at `index` of the sublayers: a
    /// sublayer of this layer moves; an index past the end appends. The index counts the list
    /// without `sublayer`.
    void insertSublayer(std::shared_ptr<Layer> sublayer, size_t index);
    void removeFromSuperlayer();

    const Rect &bounds() const {
        return bounds_;
    }

    Point position() const {
        return position_;
    }

    Point anchorPoint() const {
        return anchorPoint_;
    }

    const Transform3D &transform() const {
        return transform_;
    }

    bool flipsHorizontalAxis() const {
        return flipsHorizontalAxis_;
    }

    /// `transform()` with the horizontal flip applied before it, relative to the anchor point, in
    /// the same row-vector form: the transform geometry and rendering place the layer with.
    /// Equal to `transform()` when the layer does not flip.
    Transform3D geometryTransform() const;

    /// `transform` with the horizontal flip of a layer of `boundsWidth` and `anchorPointX` applied
    /// before it, as `geometryTransform` forms it for a layer that flips.
    static Transform3D
    horizontallyFlippedTransform(const Transform3D &transform, double boundsWidth, double anchorPointX);

    bool compositesInParent() const {
        return compositesInParent_;
    }

    bool setCompositesInParent(bool value) {
        return assign(compositesInParent_, value, LayerChange::Layout, LayerProperty::CompositesInParent);
    }

    CompositingMode compositingMode() const {
        return compositingMode_;
    }

    bool isolatesCompositing() const {
        return isolatesCompositing_;
    }

    bool setCompositingMode(CompositingMode mode);
    bool setIsolatesCompositing(bool isolates);

    /// Whether the layer is drawn as a group when one of its sublayers composites with a mode other
    /// than source over, so that the blend reaches only what the layer draws. Without it the blend reaches the target the layer is drawn into. `SceneNode::groupsBlending` applies it.
    bool allowsGroupBlending() const {
        return allowsGroupBlending_;
    }

    bool setAllowsGroupBlending(bool allows);

    double opacity() const {
        return opacity_;
    }

    // Layer shadow model getters and setters.
    // Model opacity is float; radius and offset retain double precision until rendering.
    float shadowOpacity() const {
        return shadowOpacity_;
    }

    const std::optional<Color> &shadowColor() const {
        return shadowColor_;
    }

    Point shadowOffset() const {
        return shadowOffset_;
    }

    double shadowRadius() const {
        return shadowRadius_;
    }

    const std::optional<path::Data> &shadowPath() const {
        return shadowPath_;
    }

    bool shadowPathIsBounds() const {
        return shadowPathIsBounds_;
    }

    bool invertsShadow() const {
        return invertsShadow_;
    }

    bool punchoutShadow() const {
        return punchoutShadow_;
    }

    // The model's raster resolution, independent of the renderer's destination pixel scale.
    double contentsScale() const {
        return contentsScale_;
    }

    bool setShadowOpacity(float opacity);

    bool setShadowColor(std::optional<Color> color);

    bool setShadowColor(Color color) {
        return setShadowColor(std::optional<Color>{color});
    }

    bool setShadowOffset(Point offset);

    bool setShadowRadius(double radius);

    // Copies the path so subsequent mutations to the caller's path do not affect the layer. Null and an empty
    // explicit path are distinct, and later mutation of the source cannot affect it.
    bool setShadowPath(std::optional<path::Data> path);

    bool setShadowPathIsBounds(bool value);

    bool setInvertsShadow(bool value);

    bool setPunchoutShadow(bool value);

    bool setContentsScale(double scale);

    const CornerRadii &cornerRadii() const {
        return cornerRadii_;
    }

    bool setCornerRadii(CornerRadii radii);

    /// Preserves the explicit-array branch of MaskCorners::begin, even when all four radii are equal.
    bool hasExplicitCornerRadii() const {
        return hasExplicitCornerRadii_;
    }

    bool hasRoundedCorners() const {
        return cornerRadii_.hasRoundedCorners();
    }

    double cornerRadius() const {
        return cornerRadii_.uniformRadius();
    }

    CornerCurve cornerCurve() const {
        return cornerCurve_;
    }

    bool setCornerRadius(double radius);
    bool setCornerCurve(CornerCurve curve);

    bool clipToBounds() const {
        return clipToBounds_;
    }

    ContentGravity contentGravity() const {
        return contentGravity_;
    }

    /// The transform applied to the content after its gravity has placed it in the bounds.
    /// Identity by default. Content is drawn axis aligned, so only transforms
    /// that scale by positive factors and translate are accepted.
    const AffineTransform &contentTransform() const {
        return contentTransform_;
    }

    ContentFilter minificationFilter() const {
        return minificationFilter_;
    }

    bool allowsEdgeAntialiasing() const {
        return allowsEdgeAntialiasing_;
    }

    /// Edge antialiasing bitmask, all edges by default.
    uint8_t edgeAntialiasingMask() const {
        return edgeAntialiasingMask_;
    }

    ContentFilter magnificationFilter() const {
        return magnificationFilter_;
    }

    /// The mesh that deforms the layer and its sublayers where they are drawn: null by default. A mesh
    /// is mapped into the layer's bounds as its depth normalization says, and an invalid mesh is
    /// drawn as no mesh. The value is the mesh drawn in this frame: an animation
    /// commits the mesh it evaluates for the frame (MeshTransform::mix).
    const std::shared_ptr<const MeshTransform> &meshTransform() const {
        return meshTransform_;
    }

    virtual bool setBounds(Rect bounds);
    void setFrame(Rect frame);
    bool setPosition(Point position);
    bool setAnchorPoint(Point anchorPoint);
    bool setTransform(Transform3D transform);
    bool setFlipsHorizontalAxis(bool flips);
    bool setOpacity(double opacity);
    bool setClipToBounds(bool clipToBounds);
    bool setContentGravity(ContentGravity contentGravity);
    /// Returns false, and reports misuse, for a transform that rotates, shears, mirrors or
    /// collapses the content or is not finite.
    bool setContentTransform(AffineTransform transform);
    bool setMinificationFilter(ContentFilter filter);
    bool setAllowsEdgeAntialiasing(bool allows);
    /// Only the four edge bits are kept.
    bool setEdgeAntialiasingMask(uint8_t mask);
    bool setMagnificationFilter(ContentFilter filter);
    /// Changes where the layer is drawn in its superlayer, as the transform does: the layer's own
    /// raster is unchanged. A mesh is compared by identity.
    bool setMeshTransform(std::shared_ptr<const MeshTransform> meshTransform);

    Point anchor() const;
    Point layoutOrigin() const;
    Rect contentBounds(Size contentPixelSize, double renderScale) const;

    protected:
    struct RenderCopy {
        uint64_t renderID;
    };

    explicit Layer(RenderCopy copy);
    void didChange(LayerChange change, LayerProperty property = LayerProperty::None);

    /// Stores `value` in `slot` and reports the change; returns whether the value changed.
    template <typename T, typename U>
    bool assign(T &slot, U &&value, LayerChange change, LayerProperty property = LayerProperty::None) {
        if (slot == value) {
            return false;
        }
        slot = std::forward<U>(value);
        didChange(change, property);
        return true;
    }

    void notifyChange(LayerChange change);

    private:
    struct PropertyMatch;
    std::vector<std::shared_ptr<PropertyMatch>> propertyMatches_;
    ChangeObservers<LayerProperty> propertyObservers_;

    void applyPropertyMatch(const std::shared_ptr<PropertyMatch> &match);

    struct Ancestor {
        Layer *layer;
        std::shared_ptr<Layer> ownership;
    };

    /// Ancestors retained for the duration of a notification, nearest first. Trees are shallow,
    /// so the common case lives on the stack.
    struct RetainedAncestors {
        static constexpr size_t kInline = 24;
        Ancestor inlineStorage[kInline];
        size_t inlineCount = 0;
        std::vector<Ancestor> overflow;

        template <typename Visit> void forEach(Visit visit) const {
            for (size_t index = 0; index < inlineCount; ++index) {
                visit(inlineStorage[index]);
            }
            for (const auto &ancestor : overflow) {
                visit(ancestor);
            }
        }
    };

    void retainAncestors(RetainedAncestors &ancestors) const;
    /// Removes `child` from the sublayers or the mask, without reporting the change.
    void detachChild(Layer &child);
    void notifyRenderingObservers(Layer &changed, LayerChange change, const RetainedAncestors &ancestors);
    /// Places the background layer over the bounds and gives it their rectangle.
    void updateBackgroundLayerGeometry();
    Layer *superlayer_ = nullptr;
    std::vector<std::shared_ptr<Layer>> sublayers_;
    ChangeObservers<LayerChange> changeObservers_;
    ChangeObservers<Layer &, LayerChange> renderingObservers_;
    uint64_t renderID_;
    uint64_t commitRevision_ = 0;
    std::array<uint64_t, kLayerChangeKindCount> changeCounts_{};
    uint64_t rasterRevision_ = 0;
    uint64_t localRevision_ = 0;
    std::shared_ptr<LayerContent> content_;
    Color backgroundColor_{0, 0, 0, 0};
    std::shared_ptr<Layer> backgroundLayer_;
    std::optional<std::string> name_;
    std::vector<std::shared_ptr<Filter>> filters_;
    Rect bounds_;
    Point position_;
    Point anchorPoint_{0.5, 0.5};
    Transform3D transform_;
    bool flipsHorizontalAxis_ = false;
    bool compositesInParent_ = true;
    CompositingMode compositingMode_ = CompositingMode::SourceOver;
    bool isolatesCompositing_ = false;
    bool allowsGroupBlending_ = true;
    double opacity_ = 1;
    float shadowOpacity_ = 0;
    std::optional<Color> shadowColor_{Color{0, 0, 0, 1}};
    Point shadowOffset_{0, -3};
    double shadowRadius_ = 3;
    std::optional<path::Data> shadowPath_;
    bool shadowPathIsBounds_ = false;
    bool invertsShadow_ = false;
    bool punchoutShadow_ = false;
    double contentsScale_ = 1;
    CornerRadii cornerRadii_;
    bool hasExplicitCornerRadii_ = false;
    CornerCurve cornerCurve_ = CornerCurve::Continuous;
    bool clipToBounds_ = false;
    ContentGravity contentGravity_ = ContentGravity::Resize;
    AffineTransform contentTransform_;
    ContentFilter minificationFilter_ = ContentFilter::Linear;
    bool allowsEdgeAntialiasing_ = false;
    uint8_t edgeAntialiasingMask_ = EdgeAntialiasingAllEdges;
    ContentFilter magnificationFilter_ = ContentFilter::Linear;
    std::shared_ptr<const MeshTransform> meshTransform_;
    std::shared_ptr<Layer> mask_;
    bool invertsMask_ = false;
};

} // namespace ipr
