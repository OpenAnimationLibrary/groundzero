#include "automation.h"
#include "automation_deformer.h"
#include "automation_fx.h"

#include "tfx.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "trasterfx.h"
#include "toonz/stage.h"
#include "toonz/tdeformerstack.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace GroundzeroAutomation {
namespace {

constexpr int kMaxSide      = 256;
constexpr double kMaxInches = 1000;
// The editor's painter: 64 cells on the long side, at least 8 on the other
// (tnztools/weightpainter.cpp).
constexpr int kEditorCells   = 64;
const char* const kStackType = "STD_deformerStackFx";

QJsonObject handleSchema() {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
}

QJsonObject numberSchema(double minimum, double maximum) {
  return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject integerSchema(int minimum, int maximum) {
  return {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject strictSchema(const QJsonObject& properties,
                         const QJsonArray& required) {
  return {{"type", "object"},
          {"properties", properties},
          {"required", required},
          {"additionalProperties", false}};
}

QJsonObject layerSchema() {
  return {{"type", "string"}, {"enum", QJsonArray{"a", "b", "c"}}};
}

QJsonObject gridSchema() {
  const QJsonObject coordinate = numberSchema(-kMaxInches, kMaxInches);
  const QJsonObject inch =
      strictSchema({{"kind", QJsonObject{{"const", "inch"}}},
                    {"x0", coordinate},
                    {"y0", coordinate},
                    {"x1", coordinate},
                    {"y1", coordinate}},
                   {"kind", "x0", "y0", "x1", "y1"});
  const QJsonObject editor =
      strictSchema({{"kind", QJsonObject{{"const", "editor_default"}}},
                    {"frame", integerSchema(0, 999999)}},
                   {"kind"});
  const QJsonObject grid =
      strictSchema({{"kind", QJsonObject{{"const", "grid"}}},
                    {"width", integerSchema(1, kMaxSide)},
                    {"height", integerSchema(1, kMaxSide)},
                    {"rect", QJsonObject{{"oneOf", QJsonArray{inch, editor}}}},
                    {"values", QJsonObject{{"type", "array"},
                                           {"items", integerSchema(0, 255)},
                                           {"minItems", 1},
                                           {"maxItems", kMaxSide * kMaxSide}}}},
                   {"kind", "width", "height", "rect", "values"});
  const QJsonObject clear =
      strictSchema({{"kind", QJsonObject{{"const", "clear"}}}}, {"kind"});
  return {{"oneOf", QJsonArray{grid, clear}}};
}

QJsonObject weightTool(const QString& name, const QString& description,
                       QJsonObject fields, QJsonArray required, bool writes) {
  fields.insert("document_id", handleSchema());
  fields.insert("expected_revision", handleSchema());
  fields.insert("fx_id", handleSchema());
  fields.insert("layer", layerSchema());
  required.prepend("layer");
  required.prepend("fx_id");
  required.prepend("expected_revision");
  required.prepend("document_id");
  if (writes) {
    fields.insert("operation_id", handleSchema());
    required.insert(2, "operation_id");
  }
  QJsonObject descriptor = operation(name, description, {}, {}, writes);
  descriptor.insert("inputSchema", strictSchema(fields, required));
  return descriptor;
}

// The Deformer Stack whose weight painting a call names, and the painting's
// text parameter.
TStringParam* paintingOf(Document& document, const QJsonObject& params,
                         TFx** stack = nullptr) {
  TFx* fx = automationParameterFx(
      automationOwnedFx(document, params.value("fx_id").toString()));
  if (fx->getFxType() != kStackType)
    throw Error("unsupported_target",
                "Weight paintings belong to Deformer Stack effects.",
                {{"reason", "not_a_deformer_stack"},
                 {"type", QString::fromStdString(fx->getFxType())}});
  auto* paint = dynamic_cast<TStringParam*>(fx->getParams()->getParam(
      params.value("layer").toString().toStdString() + "_paint"));
  if (!paint)
    throw Error("native_error", "The stack has no weight painting there.");
  if (stack) *stack = fx;
  return paint;
}

std::string narrow(const std::wstring& text) {
  return std::string(text.begin(), text.end());
}

QJsonObject inchRect(const TRectD& rect) {
  return {{"x0", rect.x0 / Stage::inch},
          {"y0", rect.y0 / Stage::inch},
          {"x1", rect.x1 / Stage::inch},
          {"y1", rect.y1 / Stage::inch}};
}

QJsonValue weightsJson(const TDeformerWeightPainting& painting) {
  if (painting.isEmpty()) return QJsonValue();
  if (painting.m_lx > kMaxSide || painting.m_ly > kMaxSide)
    throw Error("resource_limit",
                "The painting has more than 256 cells on a side; the editor "
                "made it, the worker reads at most 256.",
                {{"width", painting.m_lx}, {"height", painting.m_ly}});
  QJsonArray values;
  for (unsigned char value : painting.m_values) values.append(value);
  return QJsonObject{{"kind", "grid"},
                     {"width", painting.m_lx},
                     {"height", painting.m_ly},
                     {"rect_inch", inchRect(painting.m_rect)},
                     {"values", values}};
}

// The rectangle the editor's painter starts from: the Source's box at frame
// with a quarter of its long side around it, or 500 units either way.
TRectD editorRect(TFx* stack, int frame) {
  TRectD rect(-500.0, -500.0, 500.0, 500.0);
  auto* source = stack->getInputPortCount() > 0
                     ? dynamic_cast<TRasterFx*>(stack->getInputPort(0)->getFx())
                     : nullptr;
  TRectD box;
  if (source && source->getBBox(frame, box, TRenderSettings()) &&
      box != TConsts::infiniteRectD && box.getLx() > 0.0 && box.getLy() > 0.0 &&
      box.getLx() < 1e5 && box.getLy() < 1e5)
    rect = box.enlarge(0.25 * std::max(box.getLx(), box.getLy()));
  return rect;
}

TRectD requestedRect(TFx* stack, const QJsonObject& rect) {
  if (rect.value("kind") == "editor_default")
    return editorRect(stack, rect.value("frame").toInt(0));
  const TRectD result(rect.value("x0").toDouble() * Stage::inch,
                      rect.value("y0").toDouble() * Stage::inch,
                      rect.value("x1").toDouble() * Stage::inch,
                      rect.value("y1").toDouble() * Stage::inch);
  if (!(result.x0 < result.x1) || !(result.y0 < result.y1))
    throw Error("invalid_params",
                "The weight rectangle needs x0 < x1 and y0 < y1.");
  return result;
}

// The painting a grid argument asks for, written as the native writer writes
// it and read back by the native parser, which reads a damaged text as no
// painting without saying so (DA-3).
std::string requestedText(TFx* stack, const QJsonObject& grid) {
  if (grid.value("kind") == "clear") return std::string();
  const int width         = grid.value("width").toInt();
  const int height        = grid.value("height").toInt();
  const QJsonArray values = grid.value("values").toArray();
  if (values.size() != width * height)
    throw Error("invalid_params", "values must hold width * height cells.",
                {{"expected", width * height}, {"actual", values.size()}});
  TDeformerWeightPainting painting = TDeformerWeightPainting::make(
      requestedRect(stack, grid.value("rect").toObject()), width, height);
  if (painting.isEmpty())
    throw Error("invalid_params", "The weight grid geometry is not valid.");
  for (int index = 0; index < values.size(); ++index)
    painting.m_values[index] =
        static_cast<unsigned char>(values[index].toInt());
  const std::string text = painting.toString();
  const TDeformerWeightPainting reread =
      TDeformerWeightPainting::fromString(text);
  if (reread.isEmpty() || reread.m_values != painting.m_values ||
      reread.m_rect != painting.m_rect || reread.toString() != text)
    throw Error("invalid_params",
                "The native parser does not read the weight grid back.",
                {{"reason", "native_reparse"}});
  return text;
}

QJsonObject setResult(Document& document, const QJsonObject& params,
                      const std::string& text) {
  const TDeformerWeightPainting painting =
      TDeformerWeightPainting::fromString(text);
  const bool empty = painting.isEmpty();
  return {{"document_id", document.id},
          {"revision", document.revisionText()},
          {"operation_id", params.value("operation_id")},
          {"fx_id", params.value("fx_id")},
          {"layer", params.value("layer")},
          {"width", empty ? 0 : painting.m_lx},
          {"height", empty ? 0 : painting.m_ly},
          {"rect_inch",
           empty ? QJsonValue() : QJsonValue(inchRect(painting.m_rect))},
          {"weight_combination", "multiply"}};
}

}  // namespace

void addDeformerWeightTools(QJsonArray& catalog) {
  catalog.append(weightTool(
      "deformer.weights.get",
      "Read a Deformer Stack layer's painted weights as a grid of 0-255 "
      "cells over a rectangle in inches, or null when none are painted.",
      {}, {}, false));
  catalog.append(weightTool(
      "deformer.weights.set",
      "Replace or clear a Deformer Stack layer's painted weights: a grid of "
      "0-255 cells, rows from the bottom, over a rectangle in inches; they "
      "multiply the layer's weight.",
      {{"grid", gridSchema()}}, {"grid"}, true));
}

QJsonValue getDeformerWeights(Context& context, const QJsonObject& params) {
  Document& document  = automationDeformerDocument(context, params);
  TStringParam* paint = paintingOf(document, params);
  return QJsonObject{
      {"document_id", document.id},
      {"revision", document.revisionText()},
      {"fx_id", params.value("fx_id")},
      {"layer", params.value("layer")},
      {"weights", weightsJson(TDeformerWeightPainting::fromString(
                      narrow(paint->getValue())))}};
}

QJsonValue setDeformerWeights(Context& context, const QJsonObject& params) {
  Document& document  = automationDeformerDocument(context, params);
  TFx* stack          = nullptr;
  TStringParam* paint = paintingOf(document, params, &stack);
  if (stack->getLinkedFx() != stack)
    throw Error("unsupported_target",
                "The stack shares its parameters with linked effects; unlink "
                "it first.",
                {{"reason", "linked_parameters"}});
  automationRequireColumnEditable(document, stack);
  const std::string text =
      requestedText(stack, params.value("grid").toObject());
  if (narrow(paint->getValue()) != text) {
    context.markMutationStarted();
    paint->setValue(std::wstring(text.begin(), text.end()));
  }
  return setResult(document, params, text);
}

}  // namespace GroundzeroAutomation
