#include "automation_expression.h"

#include "automation.h"
#include "automation_expression_graph.h"
#include "automation_scene_shared.h"
#include "automation_subxsheet.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txshcolumn.h"

#include <QElapsedTimer>
#include <QSet>

#include <cmath>
#include <memory>

namespace GroundzeroAutomation {
using namespace SceneShared;
namespace {

// ---- naming ---------------------------------------------------------------

QJsonValue expressionObjectHandle(Document* document, TStageObject* object) {
  if (!object) return QJsonValue();
  if (!document) return nativeObjectToken(object);
  return document->idForObject(object);
}

QJsonObject curveName(Document* document, const ExpressionCurveId& id) {
  return {{"object_id", expressionObjectHandle(document, id.object)},
          {"channel", expressionChannelName(id.channel)}};
}

QJsonArray cyclePath(Document* document,
                     const std::vector<ExpressionCurveId>& path) {
  QJsonArray result;
  for (const ExpressionCurveId& id : path)
    result.append(curveName(document, id));
  return result;
}

QJsonObject referenceRecord(Document* document, TXsheet& sheet,
                            const ExpressionReference& reference,
                            TStageObject* target) {
  QJsonValue column;
  if (document && reference.object == ExpressionReference::Object::Column) {
    TXshColumn* native = sheet.getColumn(reference.index);
    if (native) column = document->idForColumn(native);
  }
  return {{"token", reference.nativeToken()},
          {"object_id", expressionObjectHandle(document, target)},
          {"column_id", column},
          {"channel", reference.channel},
          {"frame_argument", reference.frameArgument}};
}

// The error a failed segment diagnostic is refused with.
QString errorCode(const QString& status) {
  static const QMap<QString, QString> codes{
      {"parse_error", "parse_error"},
      {"unresolved_reference", "unsupported_reference"},
      {"unsupported_reference", "unsupported_reference"},
      {"unsupported_function", "invalid_params"},
      {"cycle", "cycle"},
      {"limit", "resource_limit"},
      {"non_finite", "invalid_params"},
      {"invalid_unit", "invalid_unit"},
      {"missing_end_key", "invalid_params"},
      {"unsupported_channel", "unsupported_channel"},
      {"unsupported_key", "unsupported_interpolation"}};
  return codes.value(status, "invalid_params");
}

[[noreturn]] void refuseSegment(Document* document,
                                const ExpressionCurveInfo& curve,
                                const ExpressionSegment& segment) {
  QJsonObject details = curveName(document, curve.id);
  details.insert("frame", segment.start);
  details.insert("status", segment.status);
  if (!segment.reason.isEmpty()) details.insert("reason", segment.reason);
  if (segment.position >= 0) details.insert("position", segment.position);
  if (!curve.cyclePath.empty())
    details.insert("path", cyclePath(document, curve.cyclePath));
  throw Error(errorCode(segment.status), segment.message, details);
}

// The first refusal of the graph: a failed segment of the named curve when
// given, else of any curve; then the document count.
void requireAdmitted(Document* document, const ExpressionGraph& graph,
                     const ExpressionCurveId* first) {
  if (first) {
    const ExpressionCurveInfo* curve = graph.curveOf(*first);
    if (curve)
      for (const ExpressionSegment& segment : curve->segments)
        if (segment.status != "ok") refuseSegment(document, *curve, segment);
  }
  for (const ExpressionCurveInfo& curve : graph.curves())
    for (const ExpressionSegment& segment : curve.segments)
      if (segment.status != "ok") refuseSegment(document, curve, segment);
  if (graph.expressionCurveCount() > MaxExpressionCurves)
    throw Error("resource_limit",
                "A document holds at most 1024 expression curves.",
                {{"limit", MaxExpressionCurves},
                 {"value", graph.expressionCurveCount()}});
}

struct SegmentSample final {
  double minimum   = 0;
  double maximum   = 0;
  int failingFrame = -1;
  QString failure;
};

// Checked evaluation of one segment at every integer frame it spans.
SegmentSample sampleSegment(const TDoubleParam& curve,
                            const ExpressionSegment& segment) {
  SegmentSample sample;
  bool first = true;
  for (int frame = int(segment.start); frame < int(segment.end); ++frame) {
    double value = 0;
    std::string error;
    if (!curve.getValueChecked(frame, value, error) || !std::isfinite(value)) {
      sample.failingFrame = frame;
      sample.failure      = QString::fromStdString(error);
      return sample;
    }
    sample.minimum = first ? value : std::min(sample.minimum, value);
    sample.maximum = first ? value : std::max(sample.maximum, value);
    first          = false;
  }
  return sample;
}

double evaluations(const ExpressionCurveInfo& curve) {
  double total = 0;
  for (const ExpressionSegment& segment : curve.segments)
    total += (segment.end - segment.start) * curve.cost;
  return total;
}

void requireFinite(Document* document, const ExpressionCurveInfo& curve,
                   const TDoubleParam& native) {
  if (evaluations(curve) > MaxExpressionEvaluations)
    throw Error("resource_limit",
                "Checking this curve at every frame of its expression "
                "segments needs more than 20,000,000 node evaluations.",
                {{"limit", MaxExpressionEvaluations},
                 {"value", evaluations(curve)},
                 {"reason", "evaluation_budget"}});
  for (const ExpressionSegment& segment : curve.segments) {
    const SegmentSample sample = sampleSegment(native, segment);
    if (sample.failingFrame < 0) continue;
    QJsonObject details = curveName(document, curve.id);
    details.insert("reason", "non_finite");
    details.insert("frame", sample.failingFrame);
    throw Error("invalid_params",
                "The expression has no finite value at frame " +
                    QString::number(sample.failingFrame) + ".",
                details);
  }
}

TXsheet& expressionSheet(Document& document) {
  return *document.scene->getXsheet();
}

// ---- bindings -------------------------------------------------------------

bool identStart(QChar c) { return c.isLetter() || c == '_'; }
bool identPart(QChar c) { return c.isLetterOrNumber() || c == '_'; }

QMap<QString, QString> readBindings(Document& document,
                                    const QJsonObject& params) {
  QMap<QString, QString> names;
  if (!params.contains("bindings")) return names;
  for (const QJsonValue& value : params.value("bindings").toArray()) {
    const QJsonObject binding = value.toObject();
    const QString name        = binding.value("name").toString();
    if (name.isEmpty() || !identStart(name.front()) ||
        !std::all_of(name.begin(), name.end(), identPart) || name.size() > 32)
      throw Error("invalid_params", "A binding name is an identifier.",
                  {{"field", "bindings.name"}, {"name", name}});
    if (names.contains(name))
      throw Error("invalid_params", "A binding name is given twice.",
                  {{"field", "bindings.name"}, {"name", name}});
    TStageObject* object =
        document.object(requiredString(binding, "object_id"));
    names.insert(name, nativeObjectToken(object));
  }
  return names;
}

QString bindText(const QString& text, const QMap<QString, QString>& names) {
  QString result;
  for (int i = 0; i < text.size();) {
    if (text[i] != '$' || i + 1 >= text.size() || !identStart(text[i + 1])) {
      result.append(text[i++]);
      continue;
    }
    int end = i + 1;
    while (end < text.size() && identPart(text[end])) ++end;
    const QString name = text.mid(i + 1, end - i - 1);
    if (!names.contains(name))
      throw Error(
          "invalid_params",
          "The expression names $" + name + ", which no binding binds.",
          {{"field", "bindings"}, {"reason", "unbound_name"}, {"name", name}});
    result.append(names.value(name));
    i = end;
  }
  return result;
}

}  // namespace

// ---- public ---------------------------------------------------------------

bool expressionChannel(int channel) {
  return channel == TStageObject::T_X || channel == TStageObject::T_Y ||
         channel == TStageObject::T_Angle ||
         channel == TStageObject::T_ScaleX ||
         channel == TStageObject::T_ScaleY || channel == TStageObject::T_Scale;
}

QStringList expressionUnits(int channel) {
  if (!expressionChannel(channel)) return {};
  if (channel == TStageObject::T_X || channel == TStageObject::T_Y)
    return {"inch", "cm", "mm"};
  if (channel == TStageObject::T_Angle) return {"degree"};
  return {"percent", "factor"};
}

QJsonArray bindExpressionKeys(Document& document, const QJsonObject& params) {
  const QMap<QString, QString> names = readBindings(document, params);
  QJsonArray keys                    = params.value("keys").toArray();
  for (int index = 0; index < keys.size(); ++index) {
    QJsonObject key = keys[index].toObject();
    if (!key.value("expression").isObject()) continue;
    QJsonObject expression = key.value("expression").toObject();
    if (!expression.value("text").isString()) continue;
    expression["text"] = bindText(expression.value("text").toString(), names);
    key["expression"]  = expression;
    keys[index]        = key;
  }
  return keys;
}

void requireExpressionWrites(Document& document,
                             const std::vector<ExpressionWrite>& writes) {
  ExpressionGraph::Replacements replaced;
  for (const ExpressionWrite& write : writes)
    replaced[{write.object, write.channel}] = write.prospective;
  const ExpressionGraph graph(expressionSheet(document), replaced);
  for (const ExpressionWrite& write : writes) {
    const ExpressionCurveId id{write.object, write.channel};
    if (graph.curveOf(id)) requireAdmitted(&document, graph, &id);
  }
  requireAdmitted(&document, graph, nullptr);
  for (const ExpressionWrite& write : writes)
    if (const ExpressionCurveInfo* curve =
            graph.curveOf({write.object, write.channel}))
      requireFinite(&document, *curve, *write.prospective);
}

void requireExpressionWrite(Document& document, TStageObject* object,
                            int channel, const TDoubleParam& prospective) {
  requireExpressionWrites(document, {{object, channel, &prospective}});
}

void addExpressionReferences(Document& document, TStageObject* object,
                             QJsonObject& result) {
  Q_UNUSED(object);
  TXsheet& sheet  = expressionSheet(document);
  QJsonArray keys = result.value("keys").toArray();
  for (int index = 0; index < keys.size(); ++index) {
    QJsonObject key = keys[index].toObject();
    if (!key.value("expression").isObject()) continue;
    QJsonObject expression = key.value("expression").toObject();
    const ExpressionScan scan =
        scanExpression(expression.value("text").toString().toStdString());
    QJsonArray references;
    for (const ExpressionReference& reference : scan.references)
      references.append(referenceRecord(&document, sheet, reference,
                                        resolveReference(sheet, reference)));
    expression.insert("references", references);
    expression.insert("status", scan.admitted() ? "admitted" : "invalid");
    key["expression"] = expression;
    keys[index]       = key;
  }
  result.insert("keys", keys);
}

double requireExpressionSample(Document& document, TStageObject* object,
                               int channel, int frames) {
  const ExpressionCurveId id{object, channel};
  const ExpressionGraph graph(expressionSheet(document));
  const ExpressionCurveInfo* curve = graph.curveOf(id);
  if (!curve) return 1;
  requireAdmitted(&document, graph, &id);
  if (curve->cost * frames > MaxExpressionEvaluations)
    throw Error(
        "resource_limit",
        "Sampling these frames needs more than 20,000,000 node "
        "evaluations; sample fewer frames.",
        {{"limit", MaxExpressionEvaluations}, {"value", curve->cost * frames}});
  return curve->cost;
}

QJsonObject expressionChannelFields(int channel, bool layered) {
  const bool admitted    = !layered && expressionChannel(channel);
  const QJsonArray units = QJsonArray::fromStringList(
      layered ? QStringList() : expressionUnits(channel));
  QJsonValue reference;
  if (channel == TStageObject::T_Angle) reference = "degree";
  if (channel == TStageObject::T_ScaleX || channel == TStageObject::T_ScaleY ||
      channel == TStageObject::T_Scale || channel == TStageObject::T_Path)
    reference = "percent";
  return {{"expression_admitted", admitted},
          {"expression_units", units},
          {"reference_unit", layered ? QJsonValue() : reference}};
}

namespace {

// A save drops the empty columns after a sheet's last used one (BUGS
// W6E-10), so an expression naming one would dangle in the saved scene; the
// save and the render snapshot refuse it by name before writing anything.
void requireSavedReferences(TXsheet& sheet, const ExpressionGraph& graph) {
  const int firstFree = sheet.getFirstFreeColumnIndex();
  for (const ExpressionCurveInfo& curve : graph.curves())
    for (const ExpressionSegment& segment : curve.segments)
      for (TStageObject* target : segment.targets) {
        if (!target) continue;
        const TStageObjectId id = target->getId();
        if (!id.isColumn() || id.getIndex() < firstFree) continue;
        throw Error(
            "unsupported_column",
            "An expression names an empty column after the last used one, "
            "which a save drops; expose a cell in it or move the reference "
            "with expression.rebind.",
            {{"reason", "expression_reference_dropped"},
             {"column", nativeObjectToken(target)},
             {"object", nativeObjectToken(curve.id.object)},
             {"channel", expressionChannelName(curve.id.channel)}});
      }
}

}  // namespace

void validateAutomationExpressions(ToonzScene& scene) {
  try {
    int count = 0;
    for (TXsheet* sheet : nestGraph(scene).sheets) {
      const ExpressionGraph graph(*sheet);
      requireAdmitted(nullptr, graph, nullptr);
      count += graph.expressionCurveCount();
    }
    if (count > MaxExpressionCurves)
      throw Error("resource_limit",
                  "A document holds at most 1024 expression curves.",
                  {{"limit", MaxExpressionCurves}, {"value", count}});
  } catch (const Error& error) {
    QJsonObject details = error.details;
    details.insert("cause", error.code);
    throw Error("invalid_package",
                "The scene holds an expression outside the admitted "
                "profile: " +
                    error.message,
                details);
  }
  for (TXsheet* sheet : nestGraph(scene).sheets)
    requireSavedReferences(*sheet, ExpressionGraph(*sheet));
}

namespace {

struct SheetFrames final {
  const ExpressionGraph* graph;
  int start;
  int end;
  int step;
};

void requireFiniteFrames(Document& document, const SheetFrames& sheet,
                         const QElapsedTimer& clock) {
  for (const ExpressionCurveInfo& curve : sheet.graph->curves())
    for (int frame = sheet.start; frame <= sheet.end; frame += sheet.step) {
      double value = 0;
      std::string error;
      if (!curve.curve->getValueChecked(frame, value, error) ||
          !std::isfinite(value)) {
        QJsonObject details = curveName(&document, curve.id);
        details.insert("frame", frame);
        details.insert("reason", "non_finite");
        throw Error("invalid_params",
                    "An expression curve has no finite value at a rendered "
                    "frame.",
                    details);
      }
      if (clock.elapsed() > RenderExpressionSeconds * 1000)
        throw Error("deadline_exceeded",
                    "Evaluating the expression curves took more than 10 "
                    "seconds.",
                    {{"limit_seconds", RenderExpressionSeconds}});
    }
}

}  // namespace

// The rendered frames of the top sheet; a sub-xsheet's curves at every
// frame of its own sheet, which is every frame an instance can show.
void preflightAutomationExpressions(Document& document, int start, int end,
                                    int step) {
  if (document.readOnly) return;
  step         = std::max(step, 1);
  TXsheet* top = document.scene->getTopXsheet();
  std::vector<std::unique_ptr<ExpressionGraph>> graphs;
  std::vector<SheetFrames> sheets;
  double total = 0;
  for (TXsheet* sheet : nestGraph(*document.scene).sheets) {
    graphs.push_back(std::make_unique<ExpressionGraph>(*sheet));
    requireAdmitted(&document, *graphs.back(), nullptr);
    const SheetFrames frames =
        sheet == top ? SheetFrames{graphs.back().get(), start, end, step}
                     : SheetFrames{graphs.back().get(), 0,
                                   std::max(sheet->getFrameCount() - 1, 0), 1};
    for (const ExpressionCurveInfo& curve : graphs.back()->curves())
      total +=
          curve.cost *
          (std::floor(double(frames.end - frames.start) / frames.step) + 1);
    sheets.push_back(frames);
  }
  if (total > MaxRenderEvaluations)
    throw Error("resource_limit",
                "Evaluating the expression curves at every rendered frame "
                "needs more than 50,000,000 node evaluations.",
                {{"limit", MaxRenderEvaluations},
                 {"value", total},
                 {"reason", "evaluation_budget"}});
  QElapsedTimer clock;
  clock.start();
  for (const SheetFrames& sheet : sheets)
    requireFiniteFrames(document, sheet, clock);
}

namespace {

// Every admitted expression and similar-shape key of the sheet, scanned.
template <class Visit>
void forEachExpressionKey(TXsheet& sheet, Visit visit) {
  TStageObjectTree* tree = sheet.getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object = tree->getStageObject(index);
    for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel) {
      TDoubleParam* curve = object->getParam(TStageObject::Channel(channel));
      if (!curve) continue;
      for (int key = 0; key < curve->getKeyframeCount(); ++key) {
        const TDoubleKeyframe& native = curve->getKeyframe(key);
        if (native.m_type != TDoubleKeyframe::Expression &&
            native.m_type != TDoubleKeyframe::SimilarShape)
          continue;
        const ExpressionScan scan = scanExpression(native.m_expressionText);
        if (scan.admitted()) visit(object, channel, key, native, scan);
      }
    }
  }
}

constexpr int MaxReferenceRows = 256;

void appendReferenceRow(QJsonArray& rows, Document* document,
                        TStageObject* object, int channel,
                        const TDoubleKeyframe& key) {
  if (rows.size() >= MaxReferenceRows) return;
  rows.append(
      QJsonObject{{"object_id", expressionObjectHandle(document, object)},
                  {"channel", expressionChannelName(channel)},
                  {"frame", int(key.m_frame)}});
}

}  // namespace

std::vector<ExpressionTextRewrite> planColumnRenumbering(
    Document* document, TXsheet& sheet, const ColumnRenumbering& renumber,
    TStageObject* removed) {
  std::vector<ExpressionTextRewrite> rewrites;
  QJsonArray dependents;
  forEachExpressionKey(sheet, [&](TStageObject* object, int channel, int key,
                                  const TDoubleKeyframe& native,
                                  const ExpressionScan& scan) {
    if (object == removed) return;
    std::string text = native.m_expressionText;
    bool changed     = false;
    for (auto it = scan.references.rbegin(); it != scan.references.rend();
         ++it) {
      if (it->object != ExpressionReference::Object::Column) continue;
      const int after = renumber(it->index);
      if (after < 0) {
        appendReferenceRow(dependents, document, object, channel, native);
        return;
      }
      if (after == it->index) continue;
      text.replace(it->position, it->length, "col" + std::to_string(after + 1));
      changed = true;
    }
    if (changed)
      rewrites.push_back({object, channel, key, native.m_expressionText, text});
  });
  if (!dependents.isEmpty())
    throw Error(
        "has_dependents",
        "Expressions name the column; rebind them "
        "(expression.rebind) or bake them (expression.bake) first.",
        {{"reason", "expression_references"}, {"dependents", dependents}});
  return rewrites;
}

ColumnRenumbering columnInsertRenumbering(int index) {
  return [index](int column) { return column >= index ? column + 1 : column; };
}

ColumnRenumbering columnRemovalRenumbering(int index) {
  return [index](int column) {
    if (column == index) return -1;
    return column > index ? column - 1 : column;
  };
}

ColumnRenumbering columnOrderRenumbering(const std::map<int, int>& moved) {
  return [moved](int column) {
    const auto found = moved.find(column);
    return found == moved.end() ? column : found->second;
  };
}

int applyExpressionTextRewrites(
    const std::vector<ExpressionTextRewrite>& rewrites,
    const std::map<TStageObject*, TStageObject*>& copies) {
  int count = 0;
  for (const ExpressionTextRewrite& rewrite : rewrites) {
    std::vector<TStageObject*> owners{rewrite.object};
    const auto copy = copies.find(rewrite.object);
    if (copy != copies.end()) owners.push_back(copy->second);
    for (TStageObject* owner : owners) {
      TDoubleParam* curve =
          owner->getParam(TStageObject::Channel(rewrite.channel));
      TDoubleKeyframe key = curve->getKeyframe(rewrite.key);
      if (key.m_expressionText != rewrite.before)
        throw Error("native_error",
                    "An expression changed during a column write.");
      key.m_expressionText = rewrite.after;
      curve->setKeyframe(rewrite.key, key);
      ++count;
    }
  }
  return count;
}

std::vector<ExpressionDependent> expressionDependents(TXsheet& sheet,
                                                      TStageObject* object) {
  std::vector<ExpressionDependent> found;
  forEachExpressionKey(
      sheet, [&](TStageObject* owner, int channel, int,
                 const TDoubleKeyframe& native, const ExpressionScan& scan) {
        if (owner == object) return;
        if (!found.empty() && found.back().object == owner &&
            found.back().channel == channel)
          return;
        for (const ExpressionReference& reference : scan.references)
          if (resolveReference(sheet, reference) == object) {
            found.push_back({owner, channel, native.m_frame});
            return;
          }
      });
  return found;
}

QJsonArray expressionFxReferenceRows(Document& document, TXsheet& sheet,
                                     TFx* fx) {
  const QString id = QString::fromStdWString(fx->getFxId()).toLower();
  QJsonArray rows;
  if (id.isEmpty()) return rows;
  forEachExpressionKey(
      sheet,
      [&](TStageObject* owner, int channel, int, const TDoubleKeyframe& native,
          const ExpressionScan& scan) {
        for (const ExpressionReference& reference : scan.references)
          if (reference.object == ExpressionReference::Object::Fx &&
              reference.fxId.toLower() == id) {
            appendReferenceRow(rows, &document, owner, channel, native);
            return;
          }
      });
  return rows;
}

void requireNoExpressionFxReferences(Document& document, TFx* fx) {
  const QJsonArray rows =
      expressionFxReferenceRows(document, *document.scene->getXsheet(), fx);
  if (rows.isEmpty()) return;
  throw Error("has_dependents",
              "Expressions name this effect; rebind them (expression.rebind) "
              "or bake them (expression.bake) first.",
              {{"reason", "expression_references"}, {"dependents", rows}});
}

std::vector<ExpressionContentRow> readOnlyExpressionRows(TXsheet& sheet) {
  std::vector<ExpressionContentRow> rows;
  const ExpressionGraph graph(sheet);
  for (const ExpressionCurveInfo& curve : graph.curves()) {
    for (const ExpressionSegment& segment : curve.segments) {
      if (segment.status == "ok") continue;
      ExpressionContentRow row;
      row.object = curve.id.object;
      if (segment.reason == "file_curve") {
        row.reason = "external_file_reference";
        row.detail = "file curve";
      } else if (segment.reason == "seexpr") {
        row.reason = "external_code";
        row.detail = "SeExpr key";
      } else {
        row.reason = "expression_outside_profile";
        row.detail = nativeObjectToken(curve.id.object) + "." +
                     expressionChannelName(curve.id.channel) + " at frame " +
                     QString::number(segment.start) + ": " + segment.reason;
      }
      rows.push_back(row);
      break;
    }
  }
  return rows;
}

}  // namespace GroundzeroAutomation
