#include "automation_style_keys.h"

#include "automation_drawing.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tsimplecolorstyles.h"
#include "tstream.h"
#include "toonz/toonzscene.h"
#include "toonz/txshlevel.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonArray>
#include <QTemporaryDir>

#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace GroundzeroAutomation {
namespace {

using Timing = TPaletteKeyInterpolation::Timing;
using Space  = TPaletteKeyInterpolation::Space;

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error(message);
}

QJsonObject rgba(int r, int g, int b, int a = 255) {
  return {{"r", r}, {"g", g}, {"b", b}, {"a", a}};
}

QJsonObject solid(int r, int g, int b, int a = 255) {
  return {{"kind", "solid"}, {"color", rgba(r, g, b, a)}};
}

struct Fixture final {
  Context& context;
  Document* document = nullptr;
  QString levelId;
  TPalette* palette = nullptr;
  int style         = 0;

  QJsonObject call(const QString& method, QJsonObject params) {
    params.insert("document_id", document->id);
    if (!params.contains("level_id") && method != "palette.keys.copy")
      params.insert("level_id", levelId);
    context.resetMutationStarted();
    return executeStyleKeys(context, method, params).toObject();
  }

  QJsonObject keyed(const QString& method, QJsonObject params) {
    params.insert("style_id", style);
    return call(method, params);
  }

  void refused(const QString& method, const QJsonObject& params,
               const QString& code, const std::string& what) {
    try {
      keyed(method, params);
    } catch (const Error& error) {
      require(error.code == code, what + ": expected " + code.toStdString() +
                                      ", got " + error.code.toStdString() +
                                      " (" + error.message.toStdString() + ")");
      require(!context.mutationStarted(), what + ": a refusal changed state");
      return;
    }
    throw std::runtime_error(what + ": was not refused");
  }
};

// Documents the fixtures made; each test's are removed after it.
std::vector<QString>& fixtureDocuments() {
  static std::vector<QString> documents;
  return documents;
}

Fixture vectorFixture(Context& context, const QString& name,
                      const QString& format = "vector") {
  Fixture fixture{context};
  fixture.document = &context.addDocument(std::make_unique<ToonzScene>());
  fixtureDocuments().push_back(fixture.document->id);
  const auto created = executeScene(context, "level.create",
                                    {{"document_id", fixture.document->id},
                                     {"name", name},
                                     {"format", format}})
                           .toObject();
  fixture.levelId    = created.value("level_id").toString();
  auto* level      = fixture.document->level(fixture.levelId)->getSimpleLevel();
  fixture.palette  = level->getPalette();
  const auto style = executeDrawing(context, "palette.create_style",
                                    {{"document_id", fixture.document->id},
                                     {"level_id", fixture.levelId},
                                     {"name", "Paint"},
                                     {"color", rgba(255, 0, 0)}})
                         .toObject();
  fixture.style    = style.value("style_id").toInt();
  return fixture;
}

QJsonObject key(int frame, const QJsonObject& value, const QString& timing,
                const QString& space = "palette_rgb") {
  return {{"frame", frame},
          {"value", value},
          {"timing", timing},
          {"color_space", space}};
}

TPixel32 mainColor(TPalette* palette, int id, double frame) {
  return palette->sampleStyle(id, frame)->getMainColor();
}

// P-DT-8: keys with every timing and both color spaces, the evaluated base
// style and the sampled values survive the native palette serializer.
void animatedPaletteSurvivesSaveAndReopen() {
  TPaletteP palette(new TPalette());
  const int id = palette->addStyle(new TSolidColorStyle(TPixel32::Red));
  palette->getPage(0)->addStyle(id);
  TPalette::StyleAnimation keys;
  const Timing timings[] = {Timing::Linear, Timing::Hold, Timing::EaseIn,
                            Timing::EaseOut, Timing::EaseInOut};
  for (int index = 0; index < 6; ++index) {
    TColorStyleP style(new TSolidColorStyle(
        TPixel32(40 * index, 255 - 40 * index, 17 * index, 255 - 30 * index)));
    TPaletteKeyInterpolation interpolation;
    interpolation.timing = timings[index % 5];
    interpolation.space  = index % 2 ? Space::LinearLight : Space::PaletteRgb;
    keys.emplace(index * 10 + 3, TPalette::StyleKey{style, interpolation});
  }
  palette->replaceStyleAnimation(id, keys, *palette->getStyle(id));
  require(palette->getFrame() == -1, "P-DT-8: a new palette is not at -1");
  QTemporaryDir directory;
  require(directory.isValid(), "P-DT-8: no scratch directory");
  const TFilePath path(directory.filePath("animated.xml").toStdWString());
  {
    TOStream output(path);
    palette->saveData(output);
  }
  TPaletteP reopened(new TPalette());
  {
    TIStream input(path);
    reopened->loadData(input);
  }
  require(StyleKeys::keysJson(palette.getPointer(), id) ==
              StyleKeys::keysJson(reopened.getPointer(), id),
          "P-DT-8: keys, timing or color space changed through save");
  for (int frame = 0; frame <= 60; ++frame)
    require(mainColor(palette.getPointer(), id, frame) ==
                mainColor(reopened.getPointer(), id, frame),
            "P-DT-8: a sampled value changed through save at frame " +
                std::to_string(frame));
  require(reopened->getStyle(id)->getMainColor() ==
              keys.begin()->second.style->getMainColor(),
          "P-DT-8: the saved base style is not the first key");
}

void sampleReportsSegments(Context& context) {
  auto fixture = vectorFixture(context, "Sample");
  fixture.keyed("palette.keys.set",
                {{"keys", QJsonArray{key(0, solid(0, 0, 0), "slow_start"),
                                     key(10, solid(200, 100, 50), "hold",
                                         "linear_light")}}});
  const auto sampled =
      fixture.call("palette.style.sample",
                   {{"expected_revision", fixture.document->revisionText()},
                    {"style_ids", QJsonArray{fixture.style}},
                    {"frames", QJsonArray{0, 5, 10, 12}}});
  const auto samples = sampled.value("samples").toArray();
  require(samples.size() == 4, "sample count");
  const auto middle = samples[1].toObject();
  // slow_start is t squared: at t = 0.5 the weight is 0.25.
  require(middle.value("value").toObject().value("color").toObject() ==
              rgba(50, 25, 13),
          "slow_start sample at the middle frame");
  require(middle.value("segment").toObject().value("timing") == "slow_start",
          "segment timing");
  require(samples[0].toObject().value("keyed").toBool() &&
              samples[0].toObject().value("segment").isNull(),
          "a key has no segment");
  require(samples[3].toObject().value("segment").isNull(),
          "after the last key there is no segment");
  try {
    fixture.call("palette.style.sample",
                 {{"expected_revision", "999"},
                  {"style_ids", QJsonArray{fixture.style}},
                  {"frames", QJsonArray{0}}});
    require(false, "a stale revision was sampled");
  } catch (const Error& error) {
    require(error.code == "stale_revision", "stale sample code");
  }
}

void setKeepsOmittedFields(Context& context) {
  auto fixture     = vectorFixture(context, "Set");
  const auto first = fixture.keyed(
      "palette.keys.set",
      {{"keys",
        QJsonArray{key(2, solid(10, 20, 30), "slow_end", "linear_light"),
                   key(8, solid(40, 50, 60), "linear")}}});
  require(first.value("created_frames").toArray() == QJsonArray({2, 8}),
          "created frames");
  require(fixture.context.mutationStarted(), "set did not change the palette");
  const auto changed = fixture.keyed(
      "palette.keys.set",
      {{"keys", QJsonArray{QJsonObject{{"frame", 2}, {"timing", "hold"}}}}});
  const auto keys = changed.value("style").toObject().value("keys").toArray();
  const auto kept = keys[0].toObject();
  require(kept.value("timing") == "hold" &&
              kept.value("color_space") == "linear_light" &&
              kept.value("value") == solid(10, 20, 30),
          "an existing key lost a field the request omitted");
  fixture.keyed(
      "palette.keys.set",
      {{"keys", QJsonArray{QJsonObject{{"frame", 2}, {"timing", "hold"}}}}});
  require(!fixture.context.mutationStarted(), "an identical key is a no-op");
  const auto sampled = fixture.keyed(
      "palette.keys.set",
      {{"keys", QJsonArray{key(
                    5, QJsonObject{{"kind", "sample_at_frame"}, {"frame", 8}},
                    "linear")}}});
  require(sampled.value("style")
                  .toObject()
                  .value("keys")
                  .toArray()[1]
                  .toObject()
                  .value("value") == solid(40, 50, 60),
          "sample_at_frame took another value");
  fixture.refused(
      "palette.keys.set",
      {{"keys", QJsonArray{QJsonObject{{"frame", 9}, {"timing", "linear"}}}}},
      "invalid_params", "a new key without a value");
  fixture.refused("palette.keys.set",
                  {{"keys", QJsonArray{key(70000, solid(1, 1, 1), "linear")}}},
                  "invalid_params", "a vector frame past 65535");
  fixture.refused("palette.keys.set",
                  {{"keys", QJsonArray{key(1, solid(1, 1, 1), "linear"),
                                       key(1, solid(1, 1, 1), "linear")}}},
                  "invalid_params", "a frame twice");
  fixture.palette->setIsLocked(true);
  fixture.refused("palette.keys.set",
                  {{"keys", QJsonArray{key(1, solid(1, 1, 1), "linear")}}},
                  "locked", "a locked palette");
  fixture.palette->setIsLocked(false);
}

void unsupportedStylesAreRefused(Context& context) {
  auto fixture        = vectorFixture(context, "Unsupported");
  TColorStyle* linked = fixture.palette->getStyle(1);
  linked->setGlobalName(L"-1_1");
  fixture.style = 1;
  fixture.refused("palette.keys.set",
                  {{"keys", QJsonArray{key(1, solid(1, 1, 1), "linear")}}},
                  "unsupported_style", "a linked style");
  linked->setGlobalName(L"");
  // A linear gradient, a kind the solid-only key tools refuse.
  TColorStyle* gradient = TColorStyle::create(1138);
  require(gradient != nullptr, "the linear gradient style is not registered");
  const int other = fixture.palette->addStyle(gradient);
  fixture.palette->getPage(0)->addStyle(other);
  fixture.style = other;
  fixture.refused("palette.keys.set",
                  {{"keys", QJsonArray{key(1, solid(1, 1, 1), "linear")}}},
                  "unsupported_style", "a style of another kind");
  fixture.style = 4000;
  fixture.refused("palette.keys.set",
                  {{"keys", QJsonArray{key(1, solid(1, 1, 1), "linear")}}},
                  "not_found", "a missing style");
}

// D-DT-7: the last key never leaves an unchosen sampled value.
void lastKeyNeedsExplicitValue(Context& context) {
  auto fixture = vectorFixture(context, "Delete");
  fixture.keyed("palette.keys.set",
                {{"keys", QJsonArray{key(0, solid(10, 0, 0), "linear"),
                                     key(4, solid(0, 10, 0), "linear"),
                                     key(9, solid(0, 0, 10), "linear")}}});
  fixture.refused("palette.keys.delete", {{"frames", QJsonArray{0, 3}}},
                  "missing_key", "a frame that is no key");
  fixture.refused("palette.keys.delete", {{"frames", QJsonArray{0, 4, 9}}},
                  "invalid_params", "the last key without a value");
  fixture.refused(
      "palette.keys.delete",
      {{"frames", QJsonArray{0}},
       {"when_last_key_removed",
        QJsonObject{{"kind", "keep_value_of_frame"}, {"frame", 0}}}},
      "invalid_params", "a last-key value while keys remain");
  fixture.refused(
      "palette.keys.delete",
      {{"frames", QJsonArray{0, 4, 9}},
       {"when_last_key_removed",
        QJsonObject{{"kind", "keep_value_of_frame"}, {"frame", 5}}}},
      "invalid_params", "a kept frame that is not deleted");
  // A palette frame left at a key must not decide the static value.
  fixture.palette->setFrame(9);
  const auto kept = fixture.keyed(
      "palette.keys.delete",
      {{"frames", QJsonArray{0, 4, 9}},
       {"when_last_key_removed",
        QJsonObject{{"kind", "keep_value_of_frame"}, {"frame", 4}}}});
  fixture.palette->setFrame(-1);
  const auto style = kept.value("style").toObject();
  require(!style.value("animated").toBool() &&
              style.value("static_value") == solid(0, 10, 0) &&
              kept.value("static_value_source") == "deleted_key",
          "keep_value_of_frame did not install the deleted key's value");
  require(fixture.palette->getStyle(fixture.style)->getName() == L"Paint",
          "the static value lost the style's name");
  fixture.keyed("palette.keys.set",
                {{"keys", QJsonArray{key(3, solid(1, 2, 3), "linear")}}});
  const auto given = fixture.keyed(
      "palette.keys.delete",
      {{"frames", QJsonArray{3}},
       {"when_last_key_removed",
        QJsonObject{{"kind", "explicit"}, {"value", solid(7, 8, 9, 10)}}}});
  require(given.value("style").toObject().value("static_value") ==
                  solid(7, 8, 9, 10) &&
              given.value("static_value_source") == "explicit",
          "an explicit last value was not installed");
}

void retimeMovesKeysAtOnce(Context& context) {
  auto fixture = vectorFixture(context, "Retime");
  fixture.keyed("palette.keys.set",
                {{"keys", QJsonArray{key(0, solid(10, 0, 0), "hold"),
                                     key(4, solid(0, 10, 0), "slow_both"),
                                     key(9, solid(0, 0, 10), "linear")}}});
  const auto swapped = fixture.keyed(
      "palette.keys.retime",
      {{"moves", QJsonArray{QJsonObject{{"frame", 0}, {"to_frame", 4}},
                            QJsonObject{{"frame", 4}, {"to_frame", 0}}}}});
  const auto keys = swapped.value("style").toObject().value("keys").toArray();
  require(keys[0].toObject().value("timing") == "slow_both" &&
              keys[1].toObject().value("timing") == "hold" &&
              swapped.value("moved").toInt() == 2,
          "a swap did not keep each key's value and timing");
  fixture.refused(
      "palette.keys.retime",
      {{"moves", QJsonArray{QJsonObject{{"frame", 0}, {"to_frame", 9}}}}},
      "already_exists", "a destination held by an unmoved key");
  fixture.refused(
      "palette.keys.retime",
      {{"moves", QJsonArray{QJsonObject{{"frame", 1}, {"to_frame", 2}}}}},
      "missing_key", "a source that is no key");
  fixture.keyed(
      "palette.keys.retime",
      {{"moves", QJsonArray{QJsonObject{{"frame", 9}, {"to_frame", 9}}}}});
  require(!fixture.context.mutationStarted(), "an unmoved retime changed");
}

void copyKeepsTargetIdentity(Context& context) {
  auto fixture      = vectorFixture(context, "Copy");
  const auto second = executeDrawing(context, "palette.create_style",
                                     {{"document_id", fixture.document->id},
                                      {"level_id", fixture.levelId},
                                      {"name", "Shadow"},
                                      {"color", rgba(0, 0, 255)}})
                          .toObject()
                          .value("style_id")
                          .toInt();
  fixture.keyed("palette.keys.set",
                {{"keys", QJsonArray{key(0, solid(10, 0, 0), "hold"),
                                     key(4, solid(0, 10, 0), "linear")}}});
  const QJsonObject source{{"level_id", fixture.levelId},
                           {"style_id", fixture.style},
                           {"frames", QJsonArray{}}};
  const QJsonObject target{{"level_id", fixture.levelId}, {"style_id", second}};
  auto copy = [&](const QString& mode, int offset) {
    return fixture.call("palette.keys.copy", {{"source", source},
                                              {"target", target},
                                              {"frame_offset", offset},
                                              {"mode", mode}});
  };
  const auto copied = copy("merge_reject_conflicts", 2);
  require(copied.value("copied_frames").toArray() == QJsonArray({2, 6}),
          "copied frames");
  require(fixture.palette->getStyleAnimation(second).at(2).style->getName() ==
              L"Shadow",
          "a copied key took the source's name");
  try {
    copy("merge_reject_conflicts", 2);
    require(false, "a conflicting copy was accepted");
  } catch (const Error& error) {
    require(error.code == "already_exists", "conflict code");
  }
  copy("merge_replace_conflicts", 2);
  require(!fixture.context.mutationStarted(), "an identical copy changed");
  const auto replaced = copy("replace_all", 10);
  require(
      replaced.value("replaced_frames").toArray() == QJsonArray({2, 6}) &&
          replaced.value("style").toObject().value("keys").toArray().size() ==
              2,
      "replace_all kept old target keys");
}

}  // namespace

void runAutomationStyleKeyTests(Context& context) {
  animatedPaletteSurvivesSaveAndReopen();
  for (const auto& test :
       {sampleReportsSegments, setKeepsOmittedFields,
        unsupportedStylesAreRefused, lastKeyNeedsExplicitValue,
        retimeMovesKeysAtOnce, copyKeepsTargetIdentity}) {
    test(context);
    for (const QString& id : fixtureDocuments()) context.removeDocument(id);
    fixtureDocuments().clear();
  }
  std::cout << "automation-style-key-test: probe P-DT-8, sample, set, delete, "
               "retime, copy PASS"
            << std::endl;
}

}  // namespace GroundzeroAutomation
