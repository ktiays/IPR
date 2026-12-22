//
//  Created by ktiays on 2026/9/21.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/Layer.h"
#include "Support/TestSupport.h"
#include <iostream>
#include <stdexcept>

using ipr::Layer;
using ipr::LayerProperty;
using iprtest::require;

namespace {

void selectedValues() {
  auto source = std::make_shared<Layer>();
  auto target = std::make_shared<Layer>();
  source->setBounds({4, 5, 100, 90});
  source->setPosition({30, 40});
  source->setAnchorPoint({0.1, 0.2});
  ipr::Transform3D transform;
  transform.m11 = 2;
  transform.m41 = 7;
  source->setTransform(transform);
  source->setOpacity(0.4);
  source->setCornerRadii({1, 2, 3, 4});
  source->setCornerCurve(ipr::CornerCurve::Circular);
  source->setClipToBounds(true);
  source->setCompositesInParent(false);
  source->setCompositingMode(ipr::CompositingMode::DestinationOut);
  source->setIsolatesCompositing(true);
  source->setContentGravity(ipr::ContentGravity::Center);
  source->setMinificationFilter(ipr::ContentFilter::Trilinear);
  source->setMagnificationFilter(ipr::ContentFilter::Nearest);
  target->setPropertyMatch(source, LayerProperty::All);
  require(target->bounds() == source->bounds() &&
              target->position() == source->position(),
          "matched geometry");
  require(target->anchorPoint() == source->anchorPoint() &&
              target->transform() == transform,
          "matched transform and anchor");
  require(target->opacity() == 0.4 &&
              target->cornerRadii() == source->cornerRadii(),
          "matched opacity and corners");
  require(target->cornerCurve() == ipr::CornerCurve::Circular &&
              target->clipToBounds(),
          "matched clipping");
  require(!target->compositesInParent() &&
              target->compositingMode() ==
                  ipr::CompositingMode::DestinationOut &&
              target->isolatesCompositing(),
          "matched composition");
  require(target->contentGravity() == ipr::ContentGravity::Center,
          "matched content gravity");
  require(target->minificationFilter() == ipr::ContentFilter::Trilinear &&
              target->magnificationFilter() == ipr::ContentFilter::Nearest,
          "matched content filters");
  const auto revision = target->rasterRevision();
  source->setNeedsRedraw();
  source->addSublayer(std::make_shared<Layer>());
  require(target->rasterRevision() == revision && target->sublayers().empty(),
          "unrelated changes must not copy or invalidate");
  for (int frame = 0; frame < 100; ++frame) {
    source->setCornerRadius(frame);
    source->setOpacity(frame / 100.0);
    require(target->cornerRadius() == frame &&
                target->opacity() == frame / 100.0,
            "explicit frame values must propagate synchronously");
  }
  target->removePropertyMatches(LayerProperty::Opacity);
  source->setOpacity(0.1);
  require(target->opacity() == 0.99 &&
              !target->propertyMatchSource(LayerProperty::Opacity),
          "removal must preserve last value");
  target->setCornerRadius(123);
  source->setOpacity(0.2);
  require(target->cornerRadius() == 123,
          "unrelated property write must not reapply match");
  source->setCornerRadius(42);
  require(target->cornerRadius() == 42,
          "explicit declaration persists across local writes");
  target->removePropertyMatches();
  source->setCornerRadius(43);
  require(target->cornerRadius() == 42, "remove all detaches dependencies");
}

void dependencies() {
  auto a = std::make_shared<Layer>();
  auto b = std::make_shared<Layer>();
  auto c = std::make_shared<Layer>();
  b->setPropertyMatch(a, LayerProperty::CornerRadii);
  c->setPropertyMatch(b, LayerProperty::CornerRadii);
  a->setCornerRadius(12);
  require(c->cornerRadius() == 12, "transitive match");
  bool rejected = false;
  try {
    a->setPropertyMatch(c, LayerProperty::Opacity | LayerProperty::CornerRadii);
  } catch (const std::invalid_argument &) {
    rejected = true;
  }
  require(rejected && !a->propertyMatchSource(LayerProperty::Opacity),
          "cycle validation must precede mutation");
  a->setPropertyMatch(c, LayerProperty::Opacity);
  c->setOpacity(0.3);
  require(a->opacity() == 0.3,
          "opposite directions for independent properties are valid");
  auto other = std::make_shared<Layer>();
  other->setCornerRadius(7);
  b->setPropertyMatch(other, LayerProperty::CornerRadii);
  a->setCornerRadius(19);
  require(b->cornerRadius() == 7 && c->cornerRadius() == 7,
          "replacement detached old source");
  require(b->propertyMatchSource(LayerProperty::CornerRadii) == other,
          "source query");
  rejected = false;
  try {
    b->setPropertyMatch(b, LayerProperty::Bounds);
  } catch (const std::invalid_argument &) {
    rejected = true;
  }
  require(rejected, "self matching rejected");
  rejected = false;
  try {
    b->setPropertyMatch(other, static_cast<LayerProperty>(1u << 25));
  } catch (const std::invalid_argument &) {
    rejected = true;
  }
  require(rejected, "unknown properties rejected");
  std::weak_ptr<Layer> weak = other;
  other.reset();
  require(weak.expired() &&
              !b->propertyMatchSource(LayerProperty::CornerRadii) &&
              b->cornerRadius() == 7,
          "matching must not retain source");
  weak = b;
  b.reset();
  require(weak.expired() && c->cornerRadius() == 7,
          "matching must not retain target");
}

void reentrancy() {
  const auto source = std::make_shared<Layer>();
  const auto replacement = std::make_shared<Layer>();
  const auto target = std::make_shared<Layer>();
  source->setBounds({0, 0, 10, 20});
  source->setOpacity(0.2);
  replacement->setOpacity(0.7);
  target->setChangeHandler([&](ipr::LayerChange) {
    target->setPropertyMatch(replacement, LayerProperty::Opacity);
  });
  target->setPropertyMatch(source,
                           LayerProperty::Bounds | LayerProperty::Opacity);
  require(target->opacity() == 0.7 &&
              target->propertyMatchSource(LayerProperty::Opacity) ==
                  replacement,
          "stale initial callback overwrote replacement");
  target->setChangeHandler(nullptr);
  target->setPropertyMatch(source, LayerProperty::CornerRadii);
  target->setChangeHandler([&](ipr::LayerChange) {
    target->removePropertyMatches(LayerProperty::CornerRadii);
  });
  source->setCornerRadius(8);
  source->setCornerRadius(9);
  require(target->cornerRadius() == 8,
          "callback removal must cancel later matching");
  target->setChangeHandler(nullptr);
  // Matching observes property changes without suppressing ancestor redraw
  // delivery.
  const auto root = std::make_shared<Layer>();
  root->addSublayer(source);
  int changes = 0;
  root->setChangeHandler([&](ipr::LayerChange) { ++changes; });
  target->setPropertyMatch(source, LayerProperty::CornerRadii);
  source->setCornerRadius(10);
  require(changes > 0 && target->cornerRadius() == 10,
          "matching suppressed renderer invalidation");
}

} // namespace

int main() {
  try {
    selectedValues();
    dependencies();
    reentrancy();
    std::cout << "Layer property matching tests passed\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
