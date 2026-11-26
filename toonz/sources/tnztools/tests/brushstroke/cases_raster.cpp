#include "cases.h"

#include "tools/fullcolorbrushbuilder.h"
#include "tools/toonzrasterbrushbuilder.h"
#include "tools/toolutils.h"
#include "toonz/mypaintbrushstyle.h"
#include "toonz/ttileset.h"
#include "trasterimage.h"
#include "ttoonzimage.h"
#include "tundo.h"

#include <QDir>
#include <QImage>
#include <QRect>

#include <cstdlib>

namespace brushstroke {

namespace {

// Every option of the Toonz raster Brush.
void toonzBrush(Fixture& f) {
  f.newToonzRasterLevel();
  f.useTool("T_Brush");
  f.setPair("Size", 2, 9);
  f.setNumber("Hardness:", 100);
  f.setNumber("Smooth:", 0);
  f.setEnum("Draw Order:", 0);
  f.setNumber("ModifierSize", 0);
  f.setBool("ModifierEraser", false);
  f.setEnum("ModifierEraserMode", 0);
  f.setBool("Lock Alpha", false);
  f.setBool("Pencil", false);
  f.setBool("Pressure", true);
  f.setBool("Assistants", true);
  f.setStyle(1);
}

// Ink of style 3 in a band, ink of style 2 in a column with a soft edge, and
// paint of style 4 in a block.
void addInkAndPaint(Fixture& f) {
  TToonzImageP image  = f.image();
  TRasterCM32P raster = image->getRaster();
  for (int y = 54; y < 62; ++y)
    for (int x = 20; x < 172; ++x) raster->pixels(y)[x] = TPixelCM32(3, 0, 0);
  for (int y = 30; y < 100; ++y)
    for (int x = 90; x < 100; ++x)
      raster->pixels(y)[x] = TPixelCM32(2, 0, x < 92 ? 128 : 0);
  for (int y = 66; y < 96; ++y)
    for (int x = 110; x < 160; ++x)
      raster->pixels(y)[x] = TPixelCM32(0, 4, 255);
  image->setSavebox(TRect(20, 30, 171, 99));
}

// The MyPaint style of the fixtures: libmypaint's default brush with a size
// that covers a few pixels.
int addMyPaintStyle(Fixture& f) {
  TMyPaintBrushStyle* style = new TMyPaintBrushStyle;
  style->setBaseValue(MYPAINT_BRUSH_SETTING_RADIUS_LOGARITHMIC, 1.2f);
  style->setMainColor(TPixel32(30, 60, 200));
  TPalette* palette = f.level()->getPalette();
  const int id      = palette->addStyle(style);
  palette->getPage(0)->addStyle(id);
  return id;
}

void addToonzPencilCases(std::vector<Case>& cases) {
  cases.push_back({"toonz_pencil", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     f.setBool("Pencil", true);
                     f.setBool("Pressure", false);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"toonz_pencil_pressure", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     f.setBool("Pencil", true);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"toonz_hard", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"toonz_hard_mouse", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     Play mouse;
                     mouse.tablet = false;
                     paint(f, r, "curve", mouse);
                   }});
  cases.push_back({"toonz_hard_smooth", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     f.setNumber("Smooth:", 10);
                     paint(f, r, "zigzag");
                   }});
  cases.push_back({"toonz_hard_dot", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     paint(f, r, "dot");
                   }});
  cases.push_back({"toonz_hard_shift_line", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     Play shift;
                     shift.shift = true;
                     paint(f, r, "line", shift);
                   }});
  cases.push_back({"toonz_hard_lock_alpha", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     addInkAndPaint(f);
                     f.setBool("Lock Alpha", true);
                     paint(f, r, "curve");
                   }});
  for (int order = 0; order < 3; ++order) {
    static const char* const names[] = {"toonz_hard_order_over",
                                        "toonz_hard_order_under",
                                        "toonz_hard_order_palette"};
    cases.push_back({names[order], [order](Fixture& f, Record& r) {
                       toonzBrush(f);
                       addInkAndPaint(f);
                       f.setEnum("Draw Order:", order);
                       paint(f, r, "curve");
                     }});
  }
}

void addToonzSoftCases(std::vector<Case>& cases) {
  cases.push_back({"toonz_soft", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     f.setNumber("Hardness:", 40);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"toonz_soft_pressure_off", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     f.setNumber("Hardness:", 70);
                     f.setBool("Pressure", false);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"toonz_soft_lock_alpha", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     addInkAndPaint(f);
                     f.setNumber("Hardness:", 40);
                     f.setBool("Lock Alpha", true);
                     paint(f, r, "curve");
                   }});
  for (int order = 0; order < 3; ++order) {
    static const char* const names[] = {"toonz_soft_order_over",
                                        "toonz_soft_order_under",
                                        "toonz_soft_order_palette"};
    cases.push_back({names[order], [order](Fixture& f, Record& r) {
                       toonzBrush(f);
                       addInkAndPaint(f);
                       f.setNumber("Hardness:", 40);
                       f.setEnum("Draw Order:", order);
                       paint(f, r, "curve");
                     }});
  }
  cases.push_back({"toonz_soft_mirror", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     f.addMetaColumn({mirrorReplicator()});
                     f.setNumber("Hardness:", 40);
                     paint(f, r, "line");
                   }});
  cases.push_back({"toonz_pencil_assistant", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     f.addMetaColumn({lineAssistant()});
                     f.setBool("Pencil", true);
                     paint(f, r, "line");
                   }});
}

void addToonzMyPaintCases(std::vector<Case>& cases) {
  cases.push_back({"toonz_mypaint", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     addInkAndPaint(f);
                     f.setStyle(addMyPaintStyle(f));
                     paint(f, r, "curve");
                   }});
  cases.push_back({"toonz_mypaint_size_lock", [](Fixture& f, Record& r) {
                     toonzBrush(f);
                     addInkAndPaint(f);
                     f.setStyle(addMyPaintStyle(f));
                     f.setNumber("ModifierSize", 1.5);
                     f.setBool("Lock Alpha", true);
                     paint(f, r, "curve");
                   }});
  for (int mode = 0; mode < 3; ++mode) {
    static const char* const names[] = {"toonz_mypaint_erase_lines",
                                        "toonz_mypaint_erase_areas",
                                        "toonz_mypaint_erase_all"};
    cases.push_back({names[mode], [mode](Fixture& f, Record& r) {
                       toonzBrush(f);
                       addInkAndPaint(f);
                       f.setStyle(addMyPaintStyle(f));
                       f.setBool("ModifierEraser", true);
                       f.setEnum("ModifierEraserMode", mode);
                       f.setNumber("ModifierSize", 1);
                       paint(f, r, "across");
                     }});
  }
}

//-----------------------------------------------------------------------------

// Every option of the raster Brush except the tip, which is the round dab.
void fullColorBrush(Fixture& f) {
  f.newFullColorLevel();
  f.useTool("T_Brush");
  f.setPair("Size", 3, 9);
  f.setNumber("Hardness:", 100);
  f.setPair("Opacity", 100, 100);
  f.setNumber("ModifierSize", 0);
  f.setNumber("ModifierOpacity", 100);
  f.setBool("ModifierEraser", false);
  f.setBool("Lock Alpha", false);
  f.setBool("Pressure", true);
  f.setBool("Assistants", true);
  f.setEnumValue("Tip:", L"<round>");
  f.setStyle(2);
}

// An opaque block, a half transparent block and nothing elsewhere.
void addColour(Fixture& f) {
  TRasterImageP image = f.image();
  TRaster32P raster   = image->getRaster();
  for (int y = 40; y < 90; ++y) {
    for (int x = 30; x < 90; ++x) raster->pixels(y)[x] = TPixel32(20, 150, 60);
    for (int x = 100; x < 160; ++x)
      raster->pixels(y)[x] = TPixel32(60, 30, 100, 128);
  }
}

void addFullColorCases(std::vector<Case>& cases) {
  cases.push_back({"raster_hard", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     f.setBool("Pressure", false);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"raster_pressure", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     f.setPair("Opacity", 30, 100);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"raster_mouse", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     Play mouse;
                     mouse.tablet = false;
                     paint(f, r, "curve", mouse);
                   }});
  cases.push_back({"raster_soft", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     f.setNumber("Hardness:", 30);
                     f.setPair("Size", 6, 14);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"raster_over_colour", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     addColour(f);
                     f.setPair("Opacity", 60, 60);
                     paint(f, r, "across");
                   }});
  cases.push_back({"raster_lock_alpha", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     addColour(f);
                     f.setBool("Lock Alpha", true);
                     paint(f, r, "across");
                   }});
  cases.push_back({"raster_dot", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     paint(f, r, "dot");
                   }});
  cases.push_back({"raster_shift_line", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     Play shift;
                     shift.shift = true;
                     paint(f, r, "line", shift);
                   }});
  cases.push_back({"raster_tip", [](Fixture& f, Record& r) {
                     const std::wstring tip = f.addBrushTip();
                     fullColorBrush(f);
                     f.setPair("Size", 10, 16);
                     f.setEnumValue("Tip:", tip);
                     paint(f, r, "curve");
                     f.setEnumValue("Tip:", L"<round>");
                   }});
  cases.push_back({"raster_mirror", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     f.addMetaColumn({mirrorReplicator()});
                     paint(f, r, "line");
                   }});
  cases.push_back({"raster_assistant", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     f.addMetaColumn({lineAssistant()});
                     paint(f, r, "line");
                   }});
}

void addFullColorMyPaintCases(std::vector<Case>& cases) {
  cases.push_back({"raster_mypaint", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     addColour(f);
                     f.setStyle(addMyPaintStyle(f));
                     paint(f, r, "curve");
                   }});
  cases.push_back({"raster_mypaint_modifiers", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     addColour(f);
                     f.setStyle(addMyPaintStyle(f));
                     f.setNumber("ModifierSize", 1);
                     f.setNumber("ModifierOpacity", 50);
                     paint(f, r, "curve");
                   }});
  cases.push_back({"raster_mypaint_eraser", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     addColour(f);
                     f.setStyle(addMyPaintStyle(f));
                     f.setBool("ModifierEraser", true);
                     f.setNumber("ModifierSize", 1);
                     paint(f, r, "across");
                   }});
  cases.push_back({"raster_mypaint_lock_alpha", [](Fixture& f, Record& r) {
                     fullColorBrush(f);
                     addColour(f);
                     f.setStyle(addMyPaintStyle(f));
                     f.setBool("Lock Alpha", true);
                     f.setNumber("ModifierSize", 1);
                     paint(f, r, "across");
                   }});
}

}  // namespace

void addToonzRasterBrushCases(std::vector<Case>& cases) {
  addToonzPencilCases(cases);
  addToonzSoftCases(cases);
  addToonzMyPaintCases(cases);
}

void addFullColorBrushCases(std::vector<Case>& cases) {
  addFullColorCases(cases);
  addFullColorMyPaintCases(cases);
}

namespace {

// Callers of the raster builders that have no editor: they keep no undo and
// have nothing to refresh.
class ToonzAlone final : public ToonzRasterBrush::GestureOwner {
public:
  ToonzRasterBrush::Start start;
  ToonzRasterBrush::PointSettings point;
  ToonzRasterBrush::Gesture gesture;

  ToonzAlone() : gesture(*this, 0) {}

  ToonzRasterBrush::PointSettings gestureSettings() override { return point; }
  TToonzImageP gestureSourceImage() override { return point.image; }
  void gestureBusy(bool busy) override {
    if (busy) {
      gesture.setActive(true);
      gesture.prepareRasters(point.image);
      gesture.begin(start);
      return;
    }
    TRect affected;
    delete gesture.takeTiles(affected);
    gesture.end();
  }
};

class FullColorAlone final : public FullColorBrush::GestureOwner {
public:
  FullColorBrush::PointSettings point;
  FullColorBrush::BrushSettings brush;
  FullColorBrush::Gesture gesture;

  FullColorAlone() : gesture(*this, 0) {}

  FullColorBrush::PointSettings gestureSettings() override { return point; }
  FullColorBrush::BrushSettings gestureBrush() override { return brush; }
  TRasterImageP gestureSourceImage() override { return point.image; }
  void gestureBusy(bool busy) override {
    if (busy) {
      gesture.prepareRasters(point.image);
      gesture.begin(point.image);
      gesture.setActive(true);
      return;
    }
    TRect affected;
    delete gesture.takeTiles(affected);
    gesture.end();
  }
};

struct ToonzAloneVariant {
  const char* name;
  double hardness;
  bool myPaint;
};

// Sets the fixture up as the cases do and returns the MyPaint style, if any.
int toonzAloneFixture(Fixture& f, const ToonzAloneVariant& variant) {
  f.begin();
  toonzBrush(f);
  addInkAndPaint(f);
  f.setNumber("Hardness:", variant.hardness);
  int style = 1;
  if (variant.myPaint) f.setStyle(style = addMyPaintStyle(f));
  return style;
}

void requireSamePixels(const TImageP& tool, const TImageP& alone,
                       const char* name) {
  Record a, b;
  recordRaster(a, "drawing", tool);
  recordRaster(b, "drawing", alone);
  require(a.images == b.images,
          std::string("the builder alone and the tool differ: ") + name);
}

}  // namespace

void checkRasterBrushBuildersAlone(Fixture& f) {
  const ToonzAloneVariant variants[] = {
      {"Toonz raster, pencil engine", 100, false},
      {"Toonz raster, blurred engine", 50, false},
      {"Toonz raster, MyPaint style", 100, true}};
  for (const ToonzAloneVariant& variant : variants) {
    // The same drawing twice: one for the builder, one for the tool.
    toonzAloneFixture(f, variant);
    const TToonzImageP image = f.image();
    const int style          = toonzAloneFixture(f, variant);
    f.play("curve");

    ToonzRasterBrush::GestureSetup setup;
    setup.assistants                  = false;
    const Gesture& samples            = f.gesture("curve");
    const TMyPaintBrushStyle* myPaint = dynamic_cast<TMyPaintBrushStyle*>(
        f.level()->getPalette()->getStyle(style));
    require(!variant.myPaint || myPaint, "the MyPaint style is missing");

    withoutApplication(f, [&]() {
      ToonzAlone caller;
      caller.point.image = image;
      // the drawing has an even size: the tool centres the cursor on a pixel
      caller.point.offset  = variant.myPaint ? TPointD() : TPointD(-0.5, -0.5);
      caller.point.minSize = 2;
      caller.point.maxSize = 9;
      caller.point.brushPad =
          ToolUtils::getBrushPad(9, variant.hardness * 0.01);
      caller.start.image   = image;
      caller.start.styleId = style;
      if (variant.myPaint) {
        caller.start.engine     = ToonzRasterBrush::MyPaintEngine;
        caller.start.styleBrush = &myPaint->getBrush();
      } else if (variant.hardness == 100) {
        caller.start.engine = ToonzRasterBrush::PencilEngine;
      } else {
        caller.start.engine = ToonzRasterBrush::BlurredEngine;
      }
      caller.gesture.setup(setup);
      feed(caller.gesture.manager(), samples);
    });
    requireSamePixels(f.image(), TImageP(image.getPointer()), variant.name);
  }

  {
    f.begin();
    fullColorBrush(f);
    addColour(f);
    const TRasterImageP image = f.image();
    f.begin();
    fullColorBrush(f);
    addColour(f);
    f.play("curve");

    FullColorBrush::GestureSetup setup;
    setup.assistants       = false;
    const Gesture& samples = f.gesture("curve");
    const TPixel32 colour =
        f.level()->getPalette()->getStyle(2)->getMainColor();

    withoutApplication(f, [&]() {
      FullColorAlone caller;
      caller.point.image   = image;
      caller.brush.color   = colour;
      caller.brush.minSize = 3;
      caller.brush.maxSize = 9;
      caller.gesture.setup(setup);
      feed(caller.gesture.manager(), samples);
    });
    requireSamePixels(f.image(), TImageP(image.getPointer()), "raster Brush");
  }
}

namespace {

// The pixels of a drawing that a click changed, and the box around them.
struct Mark {
  int pixels = 0;
  QRect box;
};

Mark markOf(const QImage& before, const QImage& after) {
  require(before.size() == after.size(), "the drawing changed its size");
  Mark mark;
  for (int y = 0; y < after.height(); ++y) {
    const QRgb* a = reinterpret_cast<const QRgb*>(before.constScanLine(y));
    const QRgb* b = reinterpret_cast<const QRgb*>(after.constScanLine(y));
    for (int x = 0; x < after.width(); ++x) {
      if (a[x] == b[x]) continue;
      ++mark.pixels;
      mark.box = mark.box.united(QRect(x, y, 1, 1));
    }
  }
  return mark;
}

struct ClickVariant {
  const char* name;
  bool fullColor;
  double hardness;  // of the Toonz raster Brush
  bool myPaint;
};

void setUpClick(Fixture& f, const ClickVariant& variant) {
  f.begin();
  if (variant.fullColor) {
    fullColorBrush(f);
  } else {
    toonzBrush(f);
    f.setNumber("Hardness:", variant.hardness);
  }
  if (variant.myPaint) f.setStyle(addMyPaintStyle(f));
}

std::string sizeOf(const QRect& box) {
  return std::to_string(box.width()) + "x" + std::to_string(box.height());
}

}  // namespace

void checkRasterClickLaysOneDab(Fixture& f) {
  const ClickVariant variants[] = {
      {"Toonz raster, pencil engine", false, 100, false},
      {"Toonz raster, blurred engine", false, 50, false},
      {"Toonz raster, MyPaint style", false, 100, true},
      {"raster, classic brush", true, 100, false},
      {"raster, MyPaint style", true, 100, true}};
  for (const ClickVariant& variant : variants) {
    const std::string name = variant.name;
    setUpClick(f, variant);
    const Record before = snapshot(f);
    TUndoManager* undo  = TUndoManager::manager();
    undo->reset();
    f.play("dot");
    const Record after = snapshot(f);
    require(before.images.size() == 1 && after.images.size() == 1,
            name + ": the level should have one raster drawing");

    const Mark mark = markOf(before.images[0], after.images[0]);
    require(mark.pixels > 0, name + ": a click paints nothing");
    // The dot gesture presses and releases at (5, -3): pixel (101, 61) of the
    // 192 x 128 drawing. One dab is no wider than the largest Size plus the
    // soft edge or the radius of the MyPaint style.
    require(mark.box.width() <= 14 && mark.box.height() <= 14,
            name + ": a click paints more than one dab, " + sizeOf(mark.box));
    require(std::abs(mark.box.center().x() - 101) <= 3 &&
                std::abs(mark.box.center().y() - 61) <= 3,
            name + ": the dab is not where the click was, around (" +
                std::to_string(mark.box.center().x()) + ", " +
                std::to_string(mark.box.center().y()) + ")");

    require(undo->getHistoryCount() == 1,
            name + ": a click should make one undo step");
    require(undo->undo() && snapshot(f).images == before.images,
            name + ": undo does not remove the dab");
    require(undo->redo() && snapshot(f).images == after.images,
            name + ": redo does not give the dab again");
  }
}

}  // namespace brushstroke
