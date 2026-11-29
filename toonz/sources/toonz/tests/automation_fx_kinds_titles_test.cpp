#include "automation.h"
#include "automation_fx_kinds_titles.h"
#include "automation_fx_parameter_kinds.h"
#include "automation_fx_profile.h"
#include "automation_fx_profile_types.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "tspectrumparam.h"
#include "toonz/tcolumnfx.h"
#include "toonz/txshcell.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "tstream.h"

#include <QFont>
#include <QFontDatabase>
#include <QFontInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

// The titles family's parameter kinds (T0): range, spectrum, text, font and
// style_index_list read, check, write and survive a native preset and the
// native stream, through rows registered with the test seam on effects that
// carry those parameters.

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

TFxP create(const std::string& type) {
  std::unique_ptr<TPersist> object(TPersist::create(type));
  auto* fx = dynamic_cast<TFx*>(object.get());
  require(fx, "The registry type " + type + " does not create an effect.");
  object.release();
  return TFxP(fx);
}

// A list holding one range. MSVC reads QJsonArray{QJsonArray{a, b}} as a copy
// of the inner array, so the outer one is built by appending.
QJsonArray oneRange(int first, int last) {
  QJsonArray list;
  list.append(QJsonArray{first, last});
  return list;
}

void requireCode(const std::function<void()>& action, const QString& code,
                 const std::string& what) {
  try {
    action();
  } catch (const Error& error) {
    require(error.code == code, what + ": expected " + code.toStdString() +
                                    ", got " + error.code.toStdString() + " (" +
                                    error.message.toStdString() + ")");
    return;
  }
  throw std::runtime_error(what + ": expected " + code.toStdString() +
                           ", nothing was thrown");
}

using Row = AutomationFxTypeProfile;

int nativeVersion(const char* type) { return create(type)->getFxVersion(); }

AutomationFxFamily titleKindFamily() {
  Row levels("STD_adjustLevelsFx", nativeVersion("STD_adjustLevelsFx"),
             AutomationFxFloat::Float, AutomationFxCrossPlatform::Arith);
  levels.bound("gamma_rgb", 0.1, 10)
      .bound("gamma_r", 0.1, 10)
      .bound("gamma_g", 0.1, 10)
      .bound("gamma_b", 0.1, 10)
      .bound("gamma_m", 0.1, 10);
  Row diamond("STD_diamondGradientFx", nativeVersion("STD_diamondGradientFx"),
              AutomationFxFloat::Wrapper, AutomationFxCrossPlatform::Arith);
  diamond.bound("size", 1, 1e4);
  Row text("STD_iwa_TextFx", nativeVersion("STD_iwa_TextFx"),
           AutomationFxFloat::Wrapper, AutomationFxCrossPlatform::FontRaster);
  text.kind("text", "text").bound("center", -1e4, 1e4).bound("width", 1, 2000);
  text.bound("height", 1, 2000).pin("targetType", 2);
  Row filter("STD_paletteFilterFx", nativeVersion("STD_paletteFilterFx"),
             AutomationFxFloat::Palette, AutomationFxCrossPlatform::Arith);
  filter.kind("indexes", "style_index_list");
  return {"test", {levels, diamond, text, filter}, {},
          {},     automationFxTitleKinds(),        {}};
}

struct Probe final {
  TFxP fx;
  TParam* param;
  QString name;
  const AutomationFxParameterKind* kind;

  QJsonObject schema() const {
    return automationFxParameterSchema(fx.getPointer(), param,
                                       name.toStdString());
  }
  AutomationFxEdit edit(int frame = 0, bool key = false) const {
    return automationFxEdit(fx.getPointer(), name, frame, key);
  }
  void check(const QJsonValue& value, int frame = 0, bool key = false) const {
    kind->validateValue(value, schema(), edit(frame, key));
  }
  // Writes value as fx.parameter.set or .set_key would and reads it back.
  void write(const QJsonValue& value, int frame = 0, bool key = false) const {
    check(value, frame, key);
    kind->apply(param, value, edit(frame, key));
    require(kind->value(param, frame) == value,
            name.toStdString() + " reads back what was written");
    require(kind->unchanged(param, value, edit(frame, key)),
            name.toStdString() + " is unchanged after the write");
  }
  void stored() const {
    const QString text = name;
    kind->validateStored(param, schema(), {text, text, edit().keys});
  }
};

Probe probe(const TFxP& fx, const char* name, const char* kind) {
  TParam* param = fx->getParams()->getParam(name);
  require(param, std::string("The effect has parameter ") + name);
  const AutomationFxParameterKind* found =
      automationFxKindOf(fx.getPointer(), param, name);
  require(found && std::string(found->id) == kind,
          std::string(name) + " takes kind " + kind);
  return {fx, param, name, found};
}

void key(TDoubleParam* curve, double frame, double value,
         TDoubleKeyframe::Type type = TDoubleKeyframe::Linear) {
  TDoubleKeyframe keyframe(frame, value);
  keyframe.m_type = type;
  curve->setKeyframe(keyframe);
}

void rangeKind() {
  const Probe range = probe(create("STD_adjustLevelsFx"), "in_rgb", "range");
  const QJsonObject schema = range.schema();
  require(
      schema.value("prefixItems").toArray()[1].toObject().value("maximum") ==
          255,
      "A range end advertises its native bound");
  require(range.kind->defaultValue(range.param) == QJsonArray{0, 255},
          "A range's default is [min, max]");
  range.write(QJsonArray{10, 200});
  requireCode([&] { range.check(QJsonArray{200, 10}); }, "OUT_OF_RANGE",
              "A reversed range");
  requireCode([&] { range.check(QJsonArray{-1, 10}); }, "OUT_OF_RANGE",
              "A range end below its bound");
  requireCode([&] { range.check(QJsonArray{10}); }, "INVALID_PARAMS",
              "A range with one end");
  range.write(QJsonArray{20, 100}, 5, true);
  range.write(QJsonArray{30, 90}, 15, true);
  auto* set = static_cast<TRangeParam*>(range.param);
  require(set->getMin()->isKeyframe(5) && set->getMax()->isKeyframe(5),
          "A range key sets both ends at its frame");
  require(range.kind->value(range.param, 10) == QJsonArray{25, 95},
          "A keyed range interpolates both ends");
  range.stored();
  key(set->getMax().getPointer(), 25, 80);
  requireCode([&] { range.stored(); }, "UNSUPPORTED_PARAMETER",
              "Range ends keyed at different frames");
  key(set->getMin().getPointer(), 25, 85);
  requireCode([&] { range.stored(); }, "OUT_OF_RANGE",
              "A range whose ends cross at a key");
  set->getMin()->deleteKeyframe(25);
  set->getMax()->deleteKeyframe(25);
  range.stored();
}

// A speed segment can cross where its keys do not: its handle points decide.
void rangeSpeedHandles() {
  const Probe range = probe(create("STD_adjustLevelsFx"), "in_r", "range");
  auto* set         = static_cast<TRangeParam*>(range.param);
  for (TDoubleParam* curve :
       {set->getMin().getPointer(), set->getMax().getPointer()}) {
    const double base = curve == set->getMin().getPointer() ? 100 : 110;
    TDoubleKeyframe first(0, base), second(10, base);
    first.m_type           = TDoubleKeyframe::SpeedInOut;
    first.m_speedOut       = TPointD(3, 0);
    second.m_prevType      = TDoubleKeyframe::SpeedInOut;
    second.m_type          = TDoubleKeyframe::Linear;
    second.m_speedIn       = TPointD(-3, 0);
    first.m_linkedHandles  = false;
    second.m_linkedHandles = false;
    curve->setKeyframe(first);
    curve->setKeyframe(second);
  }
  range.stored();
  TDoubleKeyframe low = set->getMin()->getKeyframe(0);
  low.m_speedOut      = TPointD(3, 40);
  set->getMin()->setKeyframe(0, low);
  requireCode([&] { range.stored(); }, "OUT_OF_RANGE",
              "A speed handle that takes the minimum past the maximum");
}

QJsonObject stop(double position, int r, int g, int b, int m) {
  return {{"position", position}, {"color", QJsonArray{r, g, b, m}}};
}

void spectrumKind() {
  const Probe colors =
      probe(create("STD_diamondGradientFx"), "colors", "spectrum");
  require(colors.schema().value("static") == true &&
              colors.schema().value("maxItems") == 16,
          "A spectrum advertises 2 to 16 static stops");
  require(colors.kind->defaultValue(colors.param).toArray().size() >= 2,
          "A spectrum's default lists its stops");
  colors.write(QJsonArray{stop(0, 255, 0, 0, 255), stop(0.25, 0, 255, 0, 128),
                          stop(1, 0, 0, 255, 255)});
  colors.write(QJsonArray{stop(0, 1, 2, 3, 4), stop(1, 5, 6, 7, 8)});
  require(static_cast<TSpectrumParam*>(colors.param)->getKeyCount() == 2,
          "Writing fewer stops removes the others");
  requireCode([&] { colors.check(QJsonArray{stop(0, 0, 0, 0, 255)}); },
              "OUT_OF_RANGE", "A spectrum with one stop");
  QJsonArray many;
  for (int index = 0; index < 17; ++index)
    many.append(stop(index / 16.0, 0, 0, 0, 255));
  requireCode([&] { colors.check(many); }, "OUT_OF_RANGE",
              "A spectrum with 17 stops");
  requireCode(
      [&] {
        colors.check(
            QJsonArray{stop(0.5, 0, 0, 0, 255), stop(0.25, 0, 0, 0, 0)});
      },
      "INVALID_PARAMS", "Decreasing stop positions");
  requireCode(
      [&] {
        colors.check(QJsonArray{stop(0, 0, 0, 0, 255), stop(1.5, 0, 0, 0, 0)});
      },
      "OUT_OF_RANGE", "A stop position past 1");
  requireCode(
      [&] {
        colors.check(QJsonArray{stop(0, 0, 0, 0, 255), stop(1, 0, 0, 0, 0)}, 3,
                     true);
      },
      "NOT_ANIMATABLE", "A key on a spectrum");
  colors.stored();
  key(static_cast<TSpectrumParam*>(colors.param)->getPosition(0).getPointer(),
      4, 0.5);
  requireCode([&] { colors.stored(); }, "NOT_ANIMATABLE",
              "A stored spectrum with keys");
}

void textKind() {
  const TFxP fx    = create("STD_iwa_TextFx");
  const Probe text = probe(fx, "text", "text");
  text.write("Title\nline two");
  text.write(QString::fromUtf8("\xF0\x9F\x8E\xAC Scene"));
  requireCode([&] { text.check(""); }, "OUT_OF_RANGE", "Empty text");
  requireCode([&] { text.check(QString(1001, 'a')); }, "OUT_OF_RANGE",
              "Text past 1000 UTF-16 units");
  text.check(QString(1000, 'a'));
  requireCode([&] { text.check(" \n "); }, "INVALID_PARAMS",
              "Whitespace-only text");
  requireCode([&] { text.check("a\tb"); }, "INVALID_PARAMS", "A tab in text");
  requireCode([&] { text.check(QString(QChar(0xD800)) + "a"); },
              "INVALID_PARAMS", "An unpaired surrogate");
  requireCode([&] { text.check(5); }, "INVALID_PARAMS", "Text as a number");
  static_cast<TStringParam*>(text.param)->setValue(L"   ");
  requireCode([&] { text.stored(); }, "INVALID_PARAMS",
              "Stored whitespace-only text");
  auto* other = fx->getParams()->getParam("columnIndex");
  require(std::string(
              automationFxKindOf(fx.getPointer(), other, "columnIndex")->id) ==
              "integer",
          "Rows give the text kind by name only");
}

// The first installed family with a style, as text.fonts lists them.
QJsonObject installedFont(int pixelSize) {
  const QFontDatabase database;
  for (const QString& family : database.families())
    for (const QString& style : database.styles(family))
      return {{"family", family}, {"style", style}, {"pixel_size", pixelSize}};
  throw std::runtime_error("The worker host lists no installed font");
}

void fontKind() {
  const Probe font = probe(create("STD_iwa_TextFx"), "font", "font");
  font.stored();
  const QJsonObject installed = installedFont(48);
  font.write(installed);
  font.stored();
  QJsonObject missing = installed;
  missing["family"]   = "GroundZero No Such Family";
  requireCode([&] { font.check(missing); }, "FONT_UNAVAILABLE",
              "A family that is not installed");
  missing          = installed;
  missing["style"] = "No Such Style";
  requireCode([&] { font.check(missing); }, "FONT_UNAVAILABLE",
              "A style the family does not have");
  QJsonObject smallFont   = installed;
  smallFont["pixel_size"] = 3;
  requireCode([&] { font.check(smallFont); }, "OUT_OF_RANGE", "Pixel size 3");
  QJsonObject extra = installed;
  extra["weight"]   = 400;
  requireCode([&] { font.check(extra); }, "INVALID_PARAMS",
              "A font with another field");
  requireCode([&] { font.check(QJsonObject(), 2, true); }, "INVALID_PARAMS",
              "An empty font");
}

void styleIndexKind() {
  const Probe indexes =
      probe(create("STD_paletteFilterFx"), "indexes", "style_index_list");
  require(indexes.kind->defaultValue(indexes.param) == QJsonArray{1, 2, 3},
          "The native default list reads as indexes");
  indexes.write(QJsonArray{1, QJsonArray{3, 5}, 4095});
  require(
      static_cast<TStringParam*>(indexes.param)->getValue() == L"1,3-5,4095",
      "The list is stored as the native comma list");
  requireCode([&] { indexes.check(QJsonArray{4096}); }, "OUT_OF_RANGE",
              "Style index 4096");
  requireCode([&] { indexes.check(oneRange(5, 3)); },
              "OUT_OF_RANGE", "A downward index range");
  requireCode([&] { indexes.check(QJsonArray()); }, "OUT_OF_RANGE",
              "An empty list");
  requireCode([&] { indexes.check(QJsonArray{1.5}); }, "INVALID_PARAMS",
              "A fractional index");
  auto* stored = static_cast<TStringParam*>(indexes.param);
  stored->setValue(L"all");
  require(
      indexes.kind->value(indexes.param, 0) == oneRange(0, 4095),
      "The native 'all' reads as every index");
  stored->setValue(L"2; 7 9-11");
  require(indexes.kind->value(indexes.param, 0) ==
              QJsonArray{2, 7, QJsonArray{9, 11}},
          "Native separators are read as the native parser reads them");
  stored->setValue(L"1,abc");
  requireCode([&] { indexes.stored(); }, "OUT_OF_RANGE",
              "An item the native parser would skip");
  stored->setValue(L"9-4");
  requireCode([&] { indexes.stored(); }, "OUT_OF_RANGE",
              "A stored range that runs downwards");
}

// Values written through the kinds survive the native preset stream (the
// path fx.preset.save and scene save share) and pass admission after it.
void presetsKeepTheKinds() {
  QTemporaryDir directory;
  require(directory.isValid(), "A scratch directory for presets");
  const TFxP text = create("STD_iwa_TextFx");
  probe(text, "text", "text").write("Opening title");
  probe(text, "font", "font").write(installedFont(64));
  const TFxP levels = create("STD_adjustLevelsFx");
  probe(levels, "in_rgb", "range").write(QJsonArray{12, 240}, 3, true);
  const TFxP diamond = create("STD_diamondGradientFx");
  probe(diamond, "colors", "spectrum")
      .write(QJsonArray{stop(0, 9, 8, 7, 255), stop(0.5, 1, 1, 1, 1),
                        stop(1, 0, 0, 0, 0)});
  const TFxP filter = create("STD_paletteFilterFx");
  probe(filter, "indexes", "style_index_list")
      .write(QJsonArray{QJsonArray{0, 7}, 12});
  int count = 0;
  for (const TFxP& fx : {text, levels, diamond, filter}) {
    const QString path = directory.filePath(QString("p%1.preset").arg(++count));
    {
      TOStream stream(TFilePath(path.toStdWString()));
      stream.setFullPrecision(true);
      fx->savePreset(stream);
    }
    const TFxP loaded = create(fx->getFxType());
    {
      TIStream stream(TFilePath(path.toStdWString()));
      loaded->loadPreset(stream);
    }
    validateAutomationFxProfile(loaded.getPointer());
    TParamContainer* params = fx->getParams();
    for (int index = 0; index < params->getParamCount(); ++index) {
      const std::string name = params->getParamName(index);
      TParam* before         = params->getParam(index);
      TParam* after          = loaded->getParams()->getParam(name);
      const AutomationFxParameterKind* kind =
          automationFxKindOf(fx.getPointer(), before, name);
      require(kind && kind->value(after, 3) == kind->value(before, 3),
              fx->getFxType() + " keeps " + name + " through a preset");
    }
  }
}

void kindsMatchByTypeOrName() {
  const TFxP filter = create("STD_paletteFilterFx");
  auto* indexes     = filter->getParams()->getParam("indexes");
  const AutomationFxFamily kindsOnly{
      "test", {}, {}, {}, automationFxTitleKinds(), {}};
  ScopedAutomationFxFamilies scope({&kindsOnly});
  require(automationFxRegistryProblems().isEmpty(), "The kinds are sound");
  require(!automationFxParameterKind(nullptr, "indexes", indexes),
          "A string parameter no row names has no kind");
  const TFxP levels = create("STD_adjustLevelsFx");
  require(std::string(
              automationFxParameterKind(nullptr, "in_rgb",
                                        levels->getParams()->getParam("in_rgb"))
                  ->id) == "range",
          "Ranges take the range kind by native type");
}

bool hasDiagnostic(TFx* fx, const char* code) {
  for (const QJsonValue& item : automationFxProfileDiagnostics(fx))
    if (item.toObject().value("code") == code) return true;
  return false;
}

TXshLevelColumnP levelColumn(int type) {
  TXshSimpleLevelP level(new TXshSimpleLevel(L"diagnostic"));
  level->setType(type);
  TXshLevelColumnP column(new TXshLevelColumn());
  column->setCell(0, TXshCell(TXshLevelP(level.getPointer()), TFrameId(1)));
  return column;
}

// TOONZ_LEVEL_SOURCE_REQUIRED (FXR-09 F2), the base-approved FX API hook: a
// palette effect whose Source chain reaches a Toonz raster or vector level
// column, through pass-through effects too, has no diagnostic; one on a
// full-colour level or with no Source has it.
void toonzLevelSourceDiagnostic() {
  const TFxP recolor = create("STD_colourOverrideFx");
  const char* code   = "TOONZ_LEVEL_SOURCE_REQUIRED";
  require(hasDiagnostic(recolor.getPointer(), code),
          "A palette effect with no Source is diagnosed");
  const TXshLevelColumnP toonz = levelColumn(TZP_XSHLEVEL);
  recolor->getInputPort(0)->setFx(toonz->getLevelColumnFx());
  require(!hasDiagnostic(recolor.getPointer(), code),
          "A Toonz raster level column is a palette source");
  const TFxP blur               = create("STD_blurFx");
  const TXshLevelColumnP vector = levelColumn(PLI_XSHLEVEL);
  blur->getInputPort(0)->setFx(vector->getLevelColumnFx());
  recolor->getInputPort(0)->setFx(blur.getPointer());
  require(!hasDiagnostic(recolor.getPointer(), code),
          "A vector level reached through a pass-through effect is a source");
  const TXshLevelColumnP raster = levelColumn(OVL_XSHLEVEL);
  blur->getInputPort(0)->setFx(raster->getLevelColumnFx());
  require(hasDiagnostic(recolor.getPointer(), code),
          "A full-colour raster level is not a palette source");
  const TFxP gradient = create("STD_diamondGradientFx");
  require(!hasDiagnostic(gradient.getPointer(), code),
          "Types without the dependency are never diagnosed");
  recolor->getInputPort(0)->setFx(nullptr);
}

// Every admitted titles type validates at its clamped native defaults, and
// fx.parameter.* can edit each of its public parameters.
void titlesRowsAdmitTheirDefaults() {
  for (const AutomationFxFamily* family : automationFxFamilies()) {
    if (std::string(family->name) != "titles") continue;
    for (const AutomationFxTypeProfile& row : family->types) {
      const TFxP fx = create(row.type);
      clampAutomationFxValues(fx.getPointer());
      validateAutomationFxProfile(fx.getPointer());
      TParamContainer* params = fx->getParams();
      for (int index = 0; index < params->getParamCount(); ++index) {
        const TParamVar* entry = params->getParamVar(index);
        if (entry->isHidden() || entry->isObsolete()) continue;
        require(!automationFxParameterSchema(fx.getPointer(), entry->getParam(),
                                             entry->getName())
                     .isEmpty(),
                std::string(row.type) + " admits " + entry->getName());
      }
    }
  }
}

void cloudsKeepMinBelowMax() {
  const TFxP clouds = create("STD_cloudsFx");
  auto* low = dynamic_cast<TDoubleParam*>(clouds->getParams()->getParam("min"));
  auto* high =
      dynamic_cast<TDoubleParam*>(clouds->getParams()->getParam("max"));
  validateAutomationFxProfile(clouds.getPointer());
  low->setDefaultValue(0.6);
  high->setDefaultValue(0.6);
  requireCode([&] { validateAutomationFxProfile(clouds.getPointer()); },
              "PARAMETER_CONSTRAINT", "Clouds min equal to max");
  low->setDefaultValue(0.2);
  key(high, 0, 0.9);
  key(high, 10, 0.1);
  requireCode([&] { validateAutomationFxProfile(clouds.getPointer()); },
              "PARAMETER_CONSTRAINT", "Clouds max keyed below min");
}

// Every dependency fx.graph diagnoses is one rows may declare, and a row
// naming a dependency nobody declares is a registry problem.
void diagnosedDependenciesAreDeclared() {
  for (const std::string& name : automationFxDiagnosedDependencies()) {
    Row row("STD_blurFx", 1, AutomationFxFloat::Float,
            AutomationFxCrossPlatform::Arith);
    row.dependsOn(name.c_str());
    const AutomationFxFamily family{"test", {row}, {}, {}, {}, {}};
    ScopedAutomationFxFamilies scope({&family});
    require(automationFxRegistryProblems().isEmpty(),
            "Diagnosed dependency " + name + " is a declared dependency");
  }
  require(automationFxDiagnosedDependencies() ==
              std::vector<std::string>{"font", "particle_cache_source",
                                       "particle_replay",
                                       "toonz_level_source"},
          "fx.graph diagnoses the font, particle replay and Toonz level "
          "source dependencies");
  Row unknown("STD_blurFx", 1, AutomationFxFloat::Float,
              AutomationFxCrossPlatform::Arith);
  unknown.dependsOn("no_such_dependency");
  const AutomationFxFamily family{"test", {unknown}, {}, {}, {}, {}};
  ScopedAutomationFxFamilies scope({&family});
  require(
      automationFxRegistryProblems().join(" ").contains("no_such_dependency"),
      "A row naming an undeclared dependency is reported");
}

bool hasCode(const QJsonArray& items, const char* code) {
  for (const QJsonValue& item : items)
    if (item.toObject().value("code") == code) return true;
  return false;
}

// The font dependency (S4b): an installed font has no diagnostic and no
// missing-font refusal; a stored family that is not installed is
// FONT_UNAVAILABLE in fx.graph and named for the missing_font preflight;
// Time Code reports a substitution exactly when the host draws another family.
void fontDiagnostics() {
  const TFxP fresh = create("STD_iwa_TextFx");
  require(!QFontDatabase().families().contains(QFont().family()) ||
              automationFxMissingFont(fresh.getPointer()).isEmpty(),
          "The native default font, which names no style, renders when its "
          "family is installed");
  const TFxP text = create("STD_iwa_TextFx");
  probe(text, "font", "font").write(installedFont(40));
  require(automationFxMissingFont(text.getPointer()).isEmpty() &&
              !hasCode(automationFxProfileDiagnostics(text.getPointer()),
                       "FONT_UNAVAILABLE"),
          "An installed font is neither missing nor diagnosed");
  QFont absent("GroundZero No Such Family");
  absent.setPixelSize(40);
  static_cast<TFontParam*>(text->getParams()->getParam("font"))
      ->setValue(absent.toString().toStdWString());
  const QJsonObject missing = automationFxMissingFont(text.getPointer());
  require(missing.value("family") == "GroundZero No Such Family" &&
              missing.value("field") == "family",
          "A stored family that is not installed is named as missing");
  require(hasCode(automationFxProfileDiagnostics(text.getPointer()),
                  "FONT_UNAVAILABLE"),
          "fx.graph diagnoses a stored font that is not installed");
  const TFxP timeCode = create("STD_iwa_TimeCodeFx");
#ifdef _WIN32
  const QFont fixed("Arial");
#else
  const QFont fixed("Helvetica");
#endif
  const bool substituted = QFontInfo(fixed).family() != fixed.family();
  require(hasCode(automationFxProfileDiagnostics(timeCode.getPointer()),
                  "FONT_SUBSTITUTED") == substituted,
          "Time Code reports a substitution exactly when the host makes one");
  require(automationFxMissingFont(timeCode.getPointer()).isEmpty(),
          "Time Code's fixed family is reported, never refused");
}

}  // namespace

void runAutomationFxTitleKindsTests() {
  kindsMatchByTypeOrName();
  diagnosedDependenciesAreDeclared();
  {
    const AutomationFxFamily family = titleKindFamily();
    ScopedAutomationFxFamilies scope({&family});
    require(automationFxRegistryProblems().isEmpty(),
            "The test rows are sound: " +
                automationFxRegistryProblems().join("; ").toStdString());
    rangeKind();
    rangeSpeedHandles();
    spectrumKind();
    textKind();
    fontKind();
    styleIndexKind();
    presetsKeepTheKinds();
  }
  toonzLevelSourceDiagnostic();
  titlesRowsAdmitTheirDefaults();
  cloudsKeepMinBelowMax();
  fontDiagnostics();
  std::cout << "automation-fx-title-kinds-test: range, spectrum, text, font, "
               "style index list, presets, Toonz level source, titles rows, "
               "clouds order and font diagnostics PASS\n";
}

}  // namespace GroundzeroAutomation
