#include "automation_fx_seexpr.h"

#include "automation.h"
#include "automation_dispatch.h"
#include "automation_expression_failure.h"
#include "automation_fx.h"
#include "automation_fx_parameter_kinds.h"
#include "automation_fx_profile.h"
#include "automation_fx_profile_types.h"
#include "automation_scene_host.h"

#include "tfx.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "tseexprfx.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>

#include <iostream>
#include <stdexcept>

// Slice S6 (contract w8-procedures): the class, the policy, the registry pin,
// the three tools, the kinds of a document's controls, the duplicate and the
// reading of a render's SeExpr failure.

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error(message);
}

QJsonObject call(Dispatcher& dispatcher, Document* document,
                 const QString& method, QJsonObject params, bool write) {
  static int sequence = 0;
  if (document) params.insert("document_id", document->id);
  if (write) {
    if (document) params.insert("expected_revision", document->revisionText());
    params.insert("operation_id", "seexpr-test-" + QString::number(++sequence));
  }
  return dispatcher.dispatch(
      {{"id", "seexpr"}, {"method", method}, {"params", params}});
}

QJsonObject succeeded(const QJsonObject& response) {
  if (!response.contains("result"))
    throw std::runtime_error("A SeExpr call failed: " +
                             QJsonDocument(response).toJson().toStdString());
  return response.value("result").toObject();
}

QString codeOf(const QJsonObject& response) {
  return response.value("error").toObject().value("code").toString();
}

void requireCode(const QJsonObject& response, const QString& code,
                 const std::string& what) {
  require(codeOf(response) == code,
          what + " (code " + codeOf(response).toStdString() + ", wanted " +
              code.toStdString() + ")");
}

QString program(const QString& rgb, const QString& alpha = "1",
                const QJsonArray& controls = {},
                const QJsonObject& extra = {}) {
  QJsonObject object{{"version", 1},
                     {"rgb", rgb},
                     {"alpha", alpha},
                     {"controls", controls}};
  for (auto field = extra.begin(); field != extra.end(); ++field)
    object.insert(field.key(), field.value());
  return QString::fromUtf8(
      QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QJsonObject scalar(const char* id, double value, double low, double high) {
  return {{"id", id},   {"name", id},   {"type", "scalar"},
          {"value", value}, {"min", low}, {"max", high}};
}

bool hasProblem(const std::vector<SeExprProblem>& problems,
                const QString& code) {
  for (const SeExprProblem& problem : problems)
    if (problem.code == code) return true;
  return false;
}

// The type rows, the class of both types and the registry pin.
void classesAndRegistry() {
  for (const char* type : {"STD_seexprGeneratorFx", "STD_seexprColorFx"}) {
    const AutomationFxTypeProfile* row = findAutomationFxTypeProfile(type);
    require(row && std::string(row->admissionClass) == "procedure",
            std::string(type) + " is not a procedure row");
    require(!row->live, std::string(type) + " must not be live");
    require(row->seeds.size() == 1 &&
                std::string(row->replayClass) == "seeded_stateless",
            std::string(type) + " is not seeded");
    const TFxP fx = TFx::create(type);
    require(fxNodeClass(fx.getPointer()) == "procedure",
            std::string(type) + " is not classed as a procedure");
  }
  require(automationSeExprRegistryPinned(),
          "The live SeExpr registry, names and arities, is not the one "
          "procedure policy 1 pins");
  require(automationSeExprRegistrySha256().size() == 64,
          "The registry digest is not a SHA-256");
}

QStringList textsOf(const QJsonValue& value) {
  QStringList texts;
  for (const QJsonValue& item : value.toArray()) texts.append(item.toString());
  return texts;
}

// The refusal a registry with testFunction defined gets, naming the lines
// added to and removed from the pin.
void requireRegistryRefusal(const QString& testFunction,
                            const QStringList& added,
                            const QStringList& removed) {
  const std::string what = testFunction.toStdString();
  try {
    automationRequireSeExprRegistryWith(testFunction);
  } catch (const Error& error) {
    const QJsonObject& details = error.details;
    require(error.code == "UNAVAILABLE_BACKEND" &&
                details.value("cause") == "registry_changed" &&
                details.value("registry_sha256") !=
                    details.value("pinned_registry_sha256") &&
                textsOf(details.value("added")) == added &&
                textsOf(details.value("removed")) == removed,
            "The refusal of a registry with " + what + " is not as declared");
    return;
  }
  throw std::runtime_error("A registry with " + what + " was not refused");
}

// A function added to the registry, or one that changes its arity under the
// same name, is a changed registry; the live registry and a function defined
// as it already is are not.
void registryChanges() {
  automationRequireSeExprRegistryWith(QString());
  automationRequireSeExprRegistryWith("hsi/4/5");
  requireRegistryRefusal("host_only_function", {"host_only_function/1/1"}, {});
  requireRegistryRefusal("pow/1/2", {"pow/1/2"}, {"pow/2/2"});
  requireRegistryRefusal("sample_rgb/3/3", {"sample_rgb/3/3"},
                         {"sample_rgb/2/2"});
}

// The structural checks and the compile positions, without a document.
void documentPolicy() {
  const TFxP fx = TFx::create("STD_seexprGeneratorFx");
  require(automationSeExprPolicyProblems(fx.getPointer(), program("[1,0,0]"))
              .empty(),
          "A plain program is refused");
  require(hasProblem(automationSeExprDocumentProblems(
                         program("[1,0,0]", "1", {}, {{"backend", "llvm"}})),
                     "UNAVAILABLE_BACKEND"),
          "backend llvm is not refused");
  require(hasProblem(automationSeExprDocumentProblems(
                         program("[1,0,0]", "1", {}, {{"version", 2}})),
                     "UNSUPPORTED_DOCUMENT_VERSION"),
          "An unknown version is not refused");
  require(hasProblem(automationSeExprDocumentProblems("{not json"),
                     "INVALID_DOCUMENT"),
          "Text that is not JSON is not refused");
  require(hasProblem(automationSeExprDocumentProblems(
                         program(QString(70000, 'x'))),
                     "RESOURCE_LIMIT"),
          "A 70,000 byte channel is not refused");
  const QJsonObject path{{"id", "p"},
                         {"name", "p"},
                         {"type", "string"},
                         {"value", ""},
                         {"annotationType", "file"}};
  require(hasProblem(automationSeExprDocumentProblems(
                         program("[1,0,0]", "1", QJsonArray{path})),
                     "INVALID_DOCUMENT"),
          "A string control naming a file is not refused");
  const std::vector<SeExprProblem> broken = automationSeExprPolicyProblems(
      fx.getPointer(), program("[1,\n  broken(", "1"));
  require(!broken.empty() && broken.front().field == "rgb" &&
              broken.front().line >= 1 && broken.front().begin >= 0,
          "A syntax error is not positioned in the rgb source");
}

QString idOf(const QJsonObject& result) {
  return result.value("fx_id").toString();
}

TFx* nativeOf(Document& document, const QString& id) {
  return automationParameterFx(document.fx(id));
}

QJsonObject inspect(Dispatcher& dispatcher, Document& document,
                    const QString& id) {
  return succeeded(call(dispatcher, &document, "fx.seexpr.inspect",
                        {{"fx_id", id}}, false));
}

QJsonObject apply(Dispatcher& dispatcher, Document& document, const QString& id,
                  const QString& sha, const QString& draft) {
  return call(dispatcher, &document, "fx.seexpr.apply",
              {{"fx_id", id}, {"expected_source_sha256", sha}, {"draft", draft}},
              true);
}

// Refusals leave the program and the revision as they were.
void refusals(Dispatcher& dispatcher, Document& document, const QString& id) {
  const QJsonObject before = inspect(dispatcher, document, id);
  require(before.value("evaluable").toBool() && before.value("admitted").toBool(),
          "A new generator's program is not admitted");
  const QString sha        = before.value("document_sha256").toString();
  const QString revision   = document.revisionText();
  const QJsonObject invalid = succeeded(
      call(dispatcher, &document, "fx.seexpr.validate",
           {{"fx_id", id}, {"draft", program("[1,\n  broken(")}}, false));
  require(!invalid.value("valid").toBool() &&
              invalid.value("diagnostics").toArray().at(0).toObject().value(
                  "field") == "rgb",
          "validate does not report a draft that does not compile");
  const struct {
    QString draft;
    QString code;
  } drafts[] = {
      {program("[1,\n  broken("), "INVALID_DOCUMENT"},
      {program("[1,0,0]", "1", {}, {{"backend", "llvm"}}), "UNAVAILABLE_BACKEND"},
      {program("[1,0,0]", "1", {}, {{"version", 2}}),
       "UNSUPPORTED_DOCUMENT_VERSION"},
      {program("printf(\"x\"); [1,0,0]"), "INVALID_DOCUMENT"}};
  for (const auto& draft : drafts) {
    requireCode(apply(dispatcher, document, id, sha, draft.draft), draft.code,
                "apply did not refuse " + draft.code.toStdString());
    require(document.revisionText() == revision,
            "A refused apply advanced the revision");
    require(inspect(dispatcher, document, id).value("document_sha256") == sha,
            "A refused apply changed the program");
  }
  requireCode(apply(dispatcher, document, id, QString(64, '0'),
                    program("[0,1,0]")),
              "DOCUMENT_CHANGED", "apply took a stale source hash");
}

// A program with a scalar, a colour, a string and a curve control.
QString controlled() {
  const QJsonObject color{{"id", "tint"},
                          {"name", "tint"},
                          {"type", "color"},
                          {"value", QJsonArray{0.2, 0.4, 0.6}}};
  const QJsonObject text{{"id", "note"},
                         {"name", "note"},
                         {"type", "string"},
                         {"value", "hello"}};
  const QJsonObject curve{
      {"id", "ramp"},
      {"name", "ramp"},
      {"type", "curve"},
      {"points", QJsonArray{QJsonArray{0.0, 0.0}, QJsonArray{1.0, 1.0}}}};
  return program("[$u * gain, tint[1], ramp($v)]", "1",
                 QJsonArray{scalar("gain", 0.5, 0, 4), color, text, curve});
}

void kindOf(TFx* native, const char* parameter, const char* kind) {
  const AutomationFxTypeProfile* profile =
      findAutomationFxTypeProfile(native->getFxType());
  const AutomationFxParameterKind* found = automationFxParameterKind(
      profile, parameter, native->getParams()->getParam(parameter));
  require(found && std::string(found->id) == kind,
          std::string(parameter) + " is not of kind " + kind);
}

// An applied program: its controls, their kinds, edits and the duplicate.
void controls(Dispatcher& dispatcher, Document& document, const QString& id) {
  const QString sha = inspect(dispatcher, document, id)
                          .value("document_sha256")
                          .toString();
  const QString revision = document.revisionText();
  const QJsonObject applied =
      succeeded(apply(dispatcher, document, id, sha, controlled()));
  require(document.revisionText() != revision &&
              applied.value("controls").toArray().size() == 4,
          "A valid apply is not one new revision with four controls");
  TFx* native = nativeOf(document, id);
  validateAutomationFxProfile(native);
  kindOf(native, "seexprControl_gain__value", "seexpr_number");
  kindOf(native, "seexprControl_tint__value", "seexpr_rgb");
  kindOf(native, "seexprControl_note__value", "seexpr_string");
  kindOf(native, "seexprControl_ramp__p0", "seexpr_number");
  const auto set = [&](const char* parameter, const QJsonValue& value) {
    return call(dispatcher, &document, "fx.parameter.set",
                {{"fx_id", id}, {"parameter", parameter}, {"value", value}},
                true);
  };
  succeeded(set("seexprControl_gain__value", 2));
  requireCode(set("seexprControl_gain__value", 9), "OUT_OF_RANGE",
              "A control value past its declared range was taken");
  succeeded(set("seexprControl_tint__value", QJsonArray{0.1, 0.5, 0.9}));
  requireCode(set("seexprControl_note__value", "other"), "UNSUPPORTED_PARAMETER",
              "A string control was written by fx.parameter.set");
  requireCode(set("seexprDocument", "{}"), "UNKNOWN_PARAMETER",
              "The program was written by fx.parameter.set");
  const QString next = inspect(dispatcher, document, id)
                           .value("document_sha256")
                           .toString();
  const QJsonObject vector = scalar("gain", 0, 0, 1);
  QJsonObject changed = vector;
  changed.insert("type", "vector");
  changed.insert("value", QJsonArray{0, 0, 0});
  requireCode(apply(dispatcher, document, id, next,
                    program("[1,0,0]", "1", QJsonArray{changed})),
              "INVALID_DOCUMENT",
              "A control kept its id and changed its type");
  const QJsonObject copy = succeeded(
      call(dispatcher, &document, "fx.duplicate", {{"fx_id", id}}, true));
  const QString copyId = idOf(copy);
  require(!copyId.isEmpty() && copyId != id,
          "fx.duplicate returned no new effect");
  const QJsonObject copied = inspect(dispatcher, document, copyId);
  require(copied.value("document_sha256") == next &&
              copied.value("controls").toArray().size() == 4,
          "A duplicate did not rebuild the controls of the program");
  kindOf(nativeOf(document, copyId), "seexprControl_tint__value", "seexpr_rgb");
  requireCode(call(dispatcher, &document, "fx.macro.create",
                   {{"fx_ids", QJsonArray{id, copyId}}, {"name", "M"}}, true),
              "INVALID_MACRO", "A macro took SeExpr effects");
}

QJsonObject futureVersion() {
  QJsonObject extra;
  extra.insert("version", 2);
  return extra;
}

// A document of a version, engine or function policy the worker cannot run
// is told from every other problem, and the profile admits it as written.
void futureDocuments() {
  for (const char* field : {"version", "engine", "functionPolicy"}) {
    QJsonObject extra;
    extra.insert(QString::fromLatin1(field),
                 std::string(field) == "engine" ? QJsonValue("SeExpr9")
                                                : QJsonValue(2));
    require(automationSeExprIsFutureDocument(
                program("[1,0,0]", "1", {}, extra)),
            std::string("A document with another ") + field +
                " is not told as one the worker cannot run");
  }
  require(!automationSeExprIsFutureDocument(program("[1,0,0]")) &&
              !automationSeExprIsFutureDocument(
                  program("[1,0,0]", "1", {}, {{"backend", "llvm"}})) &&
              !automationSeExprIsFutureDocument("{not json"),
          "A document the worker can run or one that is no document was told "
          "as one of a version it cannot run");
  const TFxP held = TFx::create("STD_seexprGeneratorFx");
  auto* source    = dynamic_cast<TFxSeExprSource*>(held.getPointer());
  require(source != nullptr, "The generator is not a SeExpr effect");
  source->seExprDocumentParam()->setValue(
      program("[1,0,0]", "1", {}, futureVersion()).toStdWString());
  validateAutomationFxProfile(held.getPointer());
  QStringList violations;
  require(automationFxProfileViolations(held.getPointer(), violations) &&
              violations.isEmpty(),
          "The profile refuses a program of a version the worker cannot run");
}

// A program of a version the worker cannot run stays as written, shown as
// not evaluable; applying it again is refused and a program policy 1 runs
// repairs it.
void repair(Dispatcher& dispatcher, Document& document) {
  const QString id = idOf(succeeded(call(
      dispatcher, &document, "fx.create",
      {{"type", "STD_seexprGeneratorFx"}, {"frame_count", 4}}, true)));
  const QString future = program("[1,0,0]", "1", {}, futureVersion());
  dynamic_cast<TFxSeExprSource*>(nativeOf(document, id))
      ->seExprDocumentParam()
      ->setValue(future.toStdWString());
  const QJsonObject held = inspect(dispatcher, document, id);
  require(held.value("document_text") == future &&
              held.value("version") == 2 && !held.value("evaluable").toBool() &&
              !held.value("admitted").toBool(),
          "A program of a version the worker cannot run is not shown as "
          "written and unevaluable");
  const QString sha = held.value("document_sha256").toString();
  requireCode(apply(dispatcher, document, id, sha, future),
              "UNSUPPORTED_DOCUMENT_VERSION",
              "apply took a program of a version the worker cannot run");
  require(inspect(dispatcher, document, id).value("document_sha256") == sha,
          "A refused apply changed the program");
  succeeded(apply(dispatcher, document, id, sha, program("[0,1,0]")));
  const QJsonObject repaired = inspect(dispatcher, document, id);
  require(repaired.value("version") == 1 &&
              repaired.value("evaluable").toBool() &&
              repaired.value("admitted").toBool(),
          "A valid program did not repair a program of another version");
}

// The failure a render reports, read from its tag.
void failureTags() {
  const QMap<QString, QString> ids{{"seexprGeneratorFx2", "fx_a"}};
  const TSeExprFailure budget(TSeExpr::ErrorKind::FrameBudget, "RGB",
                              "Expression frame instruction budget exceeded.",
                              "seexprGeneratorFx2");
  const QString text = QString::fromStdWString(budget.getMessage());
  const QJsonObject details = automationExpressionFailure(text, 3, ids);
  require(details.value("fx_id") == "fx_a" &&
              details.value("channel") == "rgb" &&
              details.value("cause") == "frame_budget" &&
              details.value("frame") == 3,
          "A frame budget failure is not read from its tag");
  require(automationExpressionFailure("SeExpr RGB: no tag", 0, ids).isEmpty() &&
              automationExpressionFailure("Render task aborted", 0, ids)
                  .isEmpty(),
          "A message without a tag was read as an expression failure");
  const TSeExprFailure cancelled(TSeExpr::ErrorKind::Cancelled, "RGB",
                                 "Expression evaluation cancelled.");
  require(automationExpressionFailure(
              QString::fromStdWString(cancelled.getMessage()), 0, ids)
              .isEmpty(),
          "A cancel was reported as expression_failed");
}

}  // namespace

void runAutomationFxSeExprTests(Context& context) {
  classesAndRegistry();
  registryChanges();
  documentPolicy();
  futureDocuments();
  failureTags();
  Dispatcher dispatcher(context);
  const QJsonObject created =
      succeeded(call(dispatcher, nullptr, "scene.create",
                     {{"name", "Procedures"},
                      {"width_px", 32},
                      {"height_px", 32},
                      {"frame_rate", 24}},
                     true));
  Document& document =
      context.document(created.value("document_id").toString());
  const QString id = idOf(succeeded(call(
      dispatcher, &document, "fx.create",
      {{"type", "STD_seexprGeneratorFx"}, {"frame_count", 4}}, true)));
  refusals(dispatcher, document, id);
  controls(dispatcher, document, id);
  repair(dispatcher, document);
  context.removeDocument(document.id);
  std::cerr << "automation-fx-seexpr-test: PASS\n";
}

}  // namespace GroundzeroAutomation
