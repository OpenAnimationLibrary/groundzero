#include "cases.h"

#include "tools/assistant.h"
#include "tools/replicator.h"
#include "tools/strokeselection.h"
#include "tools/vectorbrushbuilder.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/txsheet.h"
#include "toonz/txshcolumn.h"
#include "thidelinesegment.h"
#include "tregion.h"
#include "tstroke.h"
#include "tundo.h"

#include <cmath>

namespace brushstroke {

void paint(Fixture& fixture, Record& record, const char* gesture,
           const Play& how) {
  const Record before = snapshot(fixture);
  TUndoManager::manager()->reset();
  fixture.play(gesture, how);
  recordChange(record, before, snapshot(fixture));
  recordUndo(record, fixture, before);
}

namespace {
TMetaObjectP metaObject(const char* type, const TPointD& a, const TPointD& b) {
  TMetaObjectP object(new TMetaObject(std::string(type)));
  TAssistantBase* handler = object->getHandler<TAssistantBase>();
  require(handler, std::string("meta object type is not registered: ") + type);
  handler->setDefaults();
  // Moving a carries b along, so a goes first.
  handler->movePoint(TStringId("a"), a);
  handler->movePoint(TStringId("b"), b);
  const TAssistantPoint* first  = handler->findPoint(TStringId("a"));
  const TAssistantPoint* second = handler->findPoint(TStringId("b"));
  require(first && second && first->position == a && second->position == b,
          std::string("could not place the points of ") + type);
  return object;
}
}  // namespace

TMetaObjectP mirrorReplicator() {
  return metaObject("replicatorMirror", TPointD(3, 0), TPointD(3, -50));
}

TMetaObjectP lineAssistant() {
  return metaObject("assistantLine", TPointD(-40, -10), TPointD(40, 10));
}

namespace {

// Every option of the vector Brush, so that no case depends on the one run
// before it.
void vectorBrush(Fixture& f) {
  f.newVectorLevel();
  f.useTool("T_Brush");
  f.setPair("Size", 2, 6);
  f.setNumber("Accuracy:", 20);
  f.setNumber("Smooth:", 0);
  f.setEnum("Draw Order", 0);
  f.setEnum("Paint:", 0);
  f.setEnum("Selection Mask:", 0);
  f.setBool("Break", false);
  f.setBool("Pressure", true);
  f.setNumber("Fluid Width:", 0);
  f.setBool("Snap", false);
  f.setEnum("Range:", 0);
  f.setEnum("Sensitivity:", 0);
  f.setBool("Assistants", true);
  f.setBool("Vector Guides", false);
  f.setBool("Auto Close", false);
  f.setBool("Auto Group", false);
  f.setBool("Auto Fill", false);
  f.setEnum("Art Layer:", 0);
  f.setEnum("Cap", 1);
  f.setEnum("Join", 1);
  f.setNumber("Miter:", 4);
  f.setStyle(1);
}

TStroke* strokeThrough(const std::vector<TPointD>& points, double thickness,
                       int style) {
  std::vector<TThickPoint> thick;
  for (const TPointD& point : points) {
    if (!thick.empty())
      thick.push_back(
          TThickPoint((TPointD(thick.back()) + point) * 0.5, thickness));
    thick.push_back(TThickPoint(point, thickness));
  }
  TStroke* stroke = new TStroke(thick);
  stroke->setStyle(style);
  return stroke;
}

// Three crossing lines of styles 4, 1 and 2, bottom to top.
void addLines(Fixture& f) {
  TVectorImageP image = f.image();
  image->addStroke(strokeThrough({{-44, -20}, {44, 20}}, 1.5, 4));
  image->addStroke(strokeThrough({{-44, 20}, {44, -20}}, 1.5, 1));
  image->addStroke(strokeThrough({{-44, 0}, {44, 2}}, 1.5, 2));
  image->findRegions();
}

// A closed rectangle of style 1 filled with style 2.
void addFilledBox(Fixture& f) {
  TVectorImageP image = f.image();
  TStroke* box        = strokeThrough(
      {{-42, -22}, {42, -22}, {42, 22}, {-42, 22}, {-42, -22}}, 1.0, 1);
  box->setSelfLoop(true);
  image->addStroke(box);
  image->findRegions();
  TRegion* region = image->getRegion(TPointD(0, 0));
  require(region, "the fixture box did not make a region");
  region->setStyle(2);
}

void addInputCases(std::vector<Case>& cases) {
  cases.push_back({"vector_mouse", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     Play mouse;
                     mouse.tablet = false;
                     paint(f, r, "curve", mouse);
                   }});
  cases.push_back({"vector_pressure", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"vector_pressure_off", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setBool("Pressure", false);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"vector_smooth", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setNumber("Smooth:", 12);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"vector_accuracy_high", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setNumber("Accuracy:", 100);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"vector_accuracy_low", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setNumber("Accuracy:", 1);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"vector_zoom_in", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.viewer.pixelSize = 0.25;
                     paint(f, r, "curve");
                   }});
  cases.push_back({"vector_zoom_out", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.viewer.pixelSize = 4;
                     paint(f, r, "curve");
                   }});
  cases.push_back({"vector_dot", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     paint(f, r, "dot");
                   }});
  cases.push_back({"vector_shift_line", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     Play shift;
                     shift.shift = true;
                     paint(f, r, "line", shift);
                   }});
  cases.push_back({"vector_fluid_width", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setNumber("Fluid Width:", 70);
                     paint(f, r, "speed");
                   }});
  cases.push_back({"vector_smooth_zoom_fluid", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setNumber("Smooth:", 5);
                     f.setNumber("Fluid Width:", 40);
                     f.viewer.pixelSize = 0.5;
                     paint(f, r, "speed");
                   }});
}

void addStrokeOptionCases(std::vector<Case>& cases) {
  cases.push_back({"vector_break", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setBool("Break", true);
                     f.setNumber("Accuracy:", 100);
                     paint(f, r, "zigzag");
                   }});
  cases.push_back({"vector_break_off", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setNumber("Accuracy:", 100);
                     paint(f, r, "zigzag");
                   }});
  cases.push_back({"vector_cap_join", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setEnum("Cap", 0);
                     f.setEnum("Join", 0);
                     f.setNumber("Miter:", 10);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"vector_colour_art", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setEnum("Art Layer:", 2);
                     paint(f, r, "curve");
                     f.setEnum("Art Layer:", 0);
                   }});
  cases.push_back({"vector_snap_stroke", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     addLines(f);
                     f.setBool("Snap", true);
                     f.setEnum("Sensitivity:", 2);
                     Play shifted;
                     shifted.offset = TPointD(0, 1.5);
                     paint(f, r, "line", shifted);
                   }});
  cases.push_back({"vector_snap_self", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setBool("Snap", true);
                     f.setEnum("Sensitivity:", 2);
                     paint(f, r, "loop");
                   }});
  cases.push_back({"vector_auto_close", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setBool("Auto Close", true);
                     paint(f, r, "loop");
                   }});
  cases.push_back({"vector_auto_group", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setBool("Auto Group", true);
                     f.setBool("Break", true);
                     f.setNumber("Accuracy:", 100);
                     paint(f, r, "zigzag");
                   }});
  cases.push_back({"vector_auto_fill", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.setStyle(2);
                     f.setBool("Auto Fill", true);
                     paint(f, r, "loop");
                   }});
}

void addOrderCases(std::vector<Case>& cases) {
  for (int order = 0; order < 3; ++order) {
    static const char* const names[] = {
        "vector_order_over", "vector_order_under", "vector_order_palette"};
    cases.push_back({names[order], [order](Fixture& f, Record& r) {
                       vectorBrush(f);
                       addLines(f);
                       // Style 4 is last in the palette: Palette Order puts
                       // it below the strokes of styles 1 and 2.
                       f.setStyle(4);
                       f.setEnum("Draw Order", order);
                       paint(f, r, "curve");
                     }});
  }
  // The same orders for a stroke with sharp corners, which takes another
  // branch of the insertion.
  for (int order = 1; order < 3; ++order) {
    static const char* const names[] = {"", "vector_order_under_corners",
                                        "vector_order_palette_corners"};
    cases.push_back({names[order], [order](Fixture& f, Record& r) {
                       vectorBrush(f);
                       addLines(f);
                       f.setStyle(4);
                       f.setEnum("Draw Order", order);
                       f.setNumber("Accuracy:", 100);
                       paint(f, r, "zigzag");
                     }});
  }
  cases.push_back({"vector_order_under_break", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     addLines(f);
                     f.setStyle(4);
                     f.setEnum("Draw Order", 1);
                     f.setBool("Break", true);
                     f.setNumber("Accuracy:", 100);
                     paint(f, r, "zigzag");
                   }});
  cases.push_back({"vector_two_strokes", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     paint(f, r, "curve");
                     f.setStyle(2);
                     f.setEnum("Draw Order", 1);
                     paint(f, r, "across");
                   }});
}

void addPaintModeCases(std::vector<Case>& cases) {
  cases.push_back({"vector_paint_fills", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     addLines(f);
                     f.setStyle(2);
                     f.setEnum("Paint:", 1);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"vector_paint_behind", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     addFilledBox(f);
                     f.setStyle(4);
                     f.setEnum("Paint:", 2);
                     paint(f, r, "across");
                   }});
  cases.push_back({"vector_paint_inside", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     addFilledBox(f);
                     f.setStyle(4);
                     f.setEnum("Paint:", 3);
                     // Starts inside the box and ends outside it.
                     Play wide;
                     wide.scale  = 1.3;
                     wide.offset = TPointD(14, 0);
                     paint(f, r, "curve", wide);
                   }});
  cases.push_back({"vector_paint_selection", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     addFilledBox(f);
                     // The Brush takes its mask from the Selection tool when
                     // that tool is left.
                     TTool* selector = f.useTool("T_Selection");
                     StrokeSelection* selection =
                         dynamic_cast<StrokeSelection*>(
                             selector->getSelection());
                     require(selection, "the Selection tool has no selection");
                     selection->selectNone();
                     selection->select(0, true);
                     selection->makeCurrent();
                     f.useTool("T_Brush");
                     f.setStyle(4);
                     f.setEnum("Paint:", 4);
                     Play wide;
                     wide.scale = 1.3;
                     paint(f, r, "curve", wide);
                   }});
}

void addAssistedCases(std::vector<Case>& cases) {
  cases.push_back({"vector_assistant_line", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.addMetaColumn({lineAssistant()});
                     paint(f, r, "line");
                   }});
  cases.push_back({"vector_assistants_off", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.addMetaColumn({lineAssistant(), mirrorReplicator()});
                     f.setBool("Assistants", false);
                     paint(f, r, "line");
                   }});
  cases.push_back({"vector_replicator_mirror", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.addMetaColumn({mirrorReplicator()});
                     paint(f, r, "curve");
                   }});
  cases.push_back({"vector_range_linear", [](Fixture& f, Record& r) {
                     vectorBrush(f);
                     f.addDrawing();
                     f.addDrawing();
                     f.setEnum("Range:", 1);
                     f.goToRow(0);
                     f.play("curve");
                     f.goToRow(2);
                     Play moved;
                     moved.offset = TPointD(0, 8);
                     moved.scale  = 0.8;
                     paint(f, r, "curve", moved);
                     f.setEnum("Range:", 0);
                   }});
}

}  // namespace

void addVectorBrushCases(std::vector<Case>& cases) {
  addInputCases(cases);
  addStrokeOptionCases(cases);
  addOrderCases(cases);
  addPaintModeCases(cases);
  addAssistedCases(cases);
}

namespace {

// A caller of the builder that has no editor: it records no undo and has
// nothing to refresh.
class Alone final : public VectorBrush::GestureOwner,
                    public VectorBrush::InsertSink {
public:
  VectorBrush::PointSettings point;
  VectorBrush::FitOptions fit;
  VectorBrush::InsertOptions insert;
  VectorBrush::Gesture gesture;
  TVectorImageP image;

  Alone() : gesture(*this, 0), image(new TVectorImage) {
    image->setPalette(makePalette().getPointer());
  }

  VectorBrush::PointSettings gestureSettings() const override { return point; }
  void gestureBusy(bool busy) override {
    if (busy) return;
    gesture.removeEmptyTracks();
    for (TStroke* stroke : gesture.makeStrokes(fit)) {
      VectorBrush::insertStroke(image, stroke, insert, nullptr, TFrameId(1),
                                *this);
      delete stroke;
    }
    gesture.tracks().clear();
  }
  void gesturePainted(const TRectD&, const TPointD&) override {}

  bool recordsUndo() const override { return false; }
  void addUndo(TUndo*) override {
    require(false, "the builder made an undo object for a caller without one");
  }
  void beginUndoBlock() override {}
  void endUndoBlock() override {}
  void imageChanged(const TFrameId&, TXshSimpleLevel*) override {}
  void warning(const QString& message) override {
    require(false, "the builder warned: " + message.toStdString());
  }
};

// Replay through the real Brush with a neighboring PLI. Ordinary assistant
// and replicator results must remain identical with Vector Guides enabled.
void checkVectorGuideInput(Fixture& f) {
  enum Reference { Visible, Hidden, Invisible, ColumnOff, Ruler, Mirror };
  auto draw = [&](Reference reference, bool enabled, bool assistants = true) {
    f.begin();
    f.newVectorLevel();
    TVectorImageP guide = f.image();
    guide->addStroke(strokeThrough({{-80, 0}, {80, 0}}, 1.5, 1));
    if (reference == Hidden || reference == Invisible)
      guide->setHideLineSegments(
          0, {{0., 1.,
               reference == Hidden ? THideLineMode::Hidden
                                   : THideLineMode::Invisible}});
    auto* column = f.app.sheet.getXsheet()->getColumn(0);
    column->setCamstandVisible(reference != ColumnOff);
    column->setPreviewVisible(false);
    vectorBrush(f);
    f.setBool("Assistants", assistants);
    f.setBool("Vector Guides", enabled);
    if (reference == Ruler) f.addMetaColumn({lineAssistant()});
    if (reference == Mirror) f.addMetaColumn({mirrorReplicator()});
    f.play("line");
    Record record;
    recordVector(record, "drawing", f.image());
    require(record.lines.size() > 1, "No vector stroke was committed");
    return record.lines;
  };
  const auto plain = draw(Visible, false);
  require(draw(Visible, true) != plain, "Adjacent PLI did not guide the brush");
  require(draw(Visible, true, false) == plain,
          "Assistants off attracted input");
  for (Reference ref : {Hidden, Invisible, ColumnOff})
    require(draw(ref, true) == plain, "An invisible guide attracted input");
  for (Reference ref : {Ruler, Mirror}) {
    const auto expected = draw(ref, false);
    require(draw(ref, true) == expected,
            "Vector Guides displaced an enabled assistant or replicator");
  }
  f.setBool("Vector Guides", false);
}

struct AloneVariant {
  const char* name;
  const char* gesture;
  int smooth, fluidWidth;
  bool breakAngles;
  // An assistant or a replicator: in a column of the scene for the tool,
  // given as a drawing to the builder.
  TMetaObjectP (*assistance)();
};

}  // namespace

void feed(TInputManager& manager, const Gesture& samples) {
  for (size_t i = 0; i < samples.size(); ++i) {
    const Sample& sample = samples[i];
    manager.trackEvent(
        1, 0, TPointD(sample.x, sample.y), sample.pressure, TPointD(), true,
        false, i + 1 == samples.size(),
        1000000000 + TTimerTicks(std::llround(sample.tMs * 1e6)));
    manager.processTracks();
  }
}

void checkVectorBuilderAlone(Fixture& f) {
  checkVectorGuideInput(f);
  const AloneVariant variants[] = {
      {"pressure", "curve", 0, 0, false, nullptr},
      {"smooth and fluid", "zigzag", 12, 50, true, nullptr},
      {"line assistant", "line", 0, 0, false, &lineAssistant},
      {"mirror replicator", "curve", 0, 0, false, &mirrorReplicator}};
  for (const AloneVariant& variant : variants) {
    f.begin();
    vectorBrush(f);
    f.setNumber("Smooth:", variant.smooth);
    f.setNumber("Fluid Width:", variant.fluidWidth);
    f.setBool("Break", variant.breakAngles);
    if (variant.assistance) f.addMetaColumn({variant.assistance()});
    f.play(variant.gesture);
    Record tool;
    recordVector(tool, "drawing", f.image());
    require(tool.lines.size() > 1,
            std::string("the tool drew nothing: ") + variant.name);

    VectorBrush::GestureSetup setup;
    setup.pixelSize    = f.viewer.pixelSize;
    setup.cameraDpi    = f.app.scene.getScene()->getCurrentCamera()->getDpi().x;
    setup.smoothRadius = variant.smooth;
    setup.assistants   = variant.assistance != nullptr;
    setup.fluidWidth   = variant.fluidWidth;
    std::shared_ptr<TModifierAssistants::FixedSource> assistance;
    if (variant.assistance) {
      TMetaImage* drawing = new TMetaImage;
      {
        TMetaImage::Writer writer(*drawing);
        writer->push_back(variant.assistance());
      }
      assistance = std::make_shared<TModifierAssistants::FixedSource>();
      assistance->sources.push_back({TImageP(drawing), TAffine()});
      TReplicator::scanReplicators(assistance->sources, nullptr,
                                   &setup.replicators, true);
    }
    const Gesture& samples = f.gesture(variant.gesture);

    Record alone;
    withoutApplication(f, [&]() {
      Alone caller;
      caller.point.minSize      = 2;
      caller.point.maxSize      = 6;
      caller.insert.breakAngles = variant.breakAngles;
      caller.gesture.setAssistantSource(assistance);
      caller.gesture.setup(setup);
      feed(caller.gesture.manager(), samples);
      recordVector(alone, "drawing", caller.image);
    });
    require(
        tool.lines == alone.lines,
        std::string("the builder alone and the tool differ: ") + variant.name);
  }
}

}  // namespace brushstroke
