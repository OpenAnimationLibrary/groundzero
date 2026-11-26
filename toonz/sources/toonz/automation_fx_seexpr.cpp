#include "automation_fx_seexpr.h"

#include "automation_fx.h"
#include "automation_fx_profile_types.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"

#include "tfx.h"
#include "tnotanimatableparam.h"
#include "tseexpr.h"
#include "tseexprfx.h"
#include "toonz/tcolumnfx.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <utility>

// The three tools of procedure policy 1 (contract w8-procedures section 1) and
// the checks the profile rows, the import and the render share.

namespace GroundzeroAutomation {
namespace {

constexpr int kMaxDocumentBytes   = 262144;
constexpr int kMaxChannelBytes    = 65536;
constexpr int kMaxActiveControls  = 128;
constexpr int kMaxStoredControls  = 512;
constexpr int kMaxDiagnostics     = 64;
constexpr int kMaxMessage         = 512;
constexpr int kMaxSampleFrames    = 64;
constexpr int kMaxFrame           = 1000000;
constexpr int kMaxNumberedPosition = 262144;

using SceneShared::integerSchema;

// --- the pinned registry ------------------------------------------------------

// A function of the registry: its name and the fewest and most arguments it
// takes (-1: any number).
struct Signature final {
  const char* name;
  int minArgs;
  int maxArgs;
};

struct BuiltinFamily final {
  const char* name;
  std::vector<Signature> functions;
};

// The 99 builtins of procedure policy 1, by the families of the contract,
// with the fewest and most arguments each takes (-1: any number), as the
// registry reports them.
const std::vector<BuiltinFamily>& builtinFamilies() {
  static const std::vector<BuiltinFamily> families = {
      {"libm",
       {{"abs", 1, 1}, {"acos", 1, 1}, {"asin", 1, 1},
        {"atan", 1, 1}, {"atan2", 2, 2}, {"ceil", 1, 1},
        {"cos", 1, 1}, {"cosh", 1, 1}, {"exp", 1, 1},
        {"floor", 1, 1}, {"fmod", 2, 2}, {"log", 1, 1},
        {"log10", 1, 1}, {"pow", 2, 2}, {"sin", 1, 1},
        {"sinh", 1, 1}, {"sqrt", 1, 1}, {"tan", 1, 1},
        {"tanh", 1, 1}, {"cbrt", 1, 1}, {"asinh", 1, 1},
        {"acosh", 1, 1}, {"atanh", 1, 1}, {"trunc", 1, 1}}},
      {"degree_trig",
       {{"deg", 1, 1}, {"rad", 1, 1}, {"cosd", 1, 1},
        {"sind", 1, 1}, {"tand", 1, 1}, {"acosd", 1, 1},
        {"asind", 1, 1}, {"atand", 1, 1}, {"atan2d", 2, 2}}},
      {"clamping",
       {{"clamp", 3, 3}, {"round", 1, 1}, {"max", 2, 2},
        {"min", 2, 2}}},
      {"remap_and_colour",
       {{"invert", 1, 1}, {"compress", 3, 3}, {"expand", 3, 3},
        {"fit", 5, 5}, {"gamma", 2, 2}, {"bias", 2, 2},
        {"contrast", 2, 2}, {"boxstep", 2, 2},
        {"linearstep", 3, 3}, {"smoothstep", 3, 3},
        {"gaussstep", 3, 3}, {"remap", 5, 5}, {"mix", 3, 3},
        {"hsi", 4, 5}, {"midhsi", 5, 7}, {"hsltorgb", 1, 1},
        {"rgbtohsl", 1, 1}, {"saturate", 2, 2}}},
      {"noise",
       {{"hash", 1, -1}, {"noise", 1, 4}, {"snoise", 1, 1},
        {"vnoise", 1, 1}, {"cnoise", 1, 1}, {"snoise4", 2, 2},
        {"vnoise4", 2, 2}, {"cnoise4", 2, 2}, {"turbulence", 1, 4},
        {"vturbulence", 1, 4}, {"cturbulence", 1, 4},
        {"fbm", 1, 4}, {"vfbm", 1, 4}, {"cfbm", 1, 4},
        {"cellnoise", 1, 1}, {"ccellnoise", 1, 1},
        {"pnoise", 2, 2}, {"fbm4", 2, 5}, {"vfbm4", 2, 5},
        {"cfbm4", 2, 5}}},
      {"vectors",
       {{"dist", 6, 6}, {"length", 1, 1}, {"hypot", 2, 2},
        {"dot", 2, 2}, {"norm", 1, 1}, {"cross", 2, 2},
        {"angle", 2, 2}, {"ortho", 2, 2}, {"rotate", 3, 3},
        {"up", 2, 2}}},
      {"variations",
       {{"cycle", 3, 3}, {"pick", 3, -1}, {"choose", 3, -1},
        {"wchoose", 4, -1}, {"swatch", 3, -1}, {"spline", 5, -1}}},
      {"other",
       {{"voronoi", 1, 7}, {"cvoronoi", 1, 7}, {"pvoronoi", 1, 6},
        {"curve", 1, -1}, {"ccurve", 1, -1}, {"getVar", 2, 2},
        {"printf", 1, -1}, {"sprintf", 1, -1}}}};
  return families;
}

// The functions the worker adds to the registry: the native animation curve
// (a sample time, three flags, a link and up to 512 keys of nine fields) and
// the two samplers; one function per curve control joins them per document
// and is not part of the pin.
const std::vector<Signature>& hostFunctions() {
  static const std::vector<Signature> functions = {
      {"animCurve", 5, 4613}, {"sample_alpha", 2, 2}, {"sample_rgb", 2, 2}};
  return functions;
}

// One line of a registry's digest and of its added and removed lists.
QString registryLine(const QString& name, int minArgs, int maxArgs) {
  return QString("%1/%2/%3").arg(name).arg(minArgs).arg(maxArgs);
}

QString registryDigest(const QStringList& lines) {
  const QByteArray bytes = (lines.join('\n') + '\n').toUtf8();
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

// The registry of this worker against the one policy 1 pins. Both are lists
// of "name/min/max" lines, sorted, so that a function that keeps its name
// and changes its arity is a removed line and an added one.
struct Registry final {
  QStringList live;
  QStringList pinned;
  QStringList added;
  QStringList removed;
  QString liveSha;
  QString pinnedSha;
  bool matches = false;
};

QStringList sortedUnique(QStringList lines) {
  lines.sort();
  lines.removeDuplicates();
  return lines;
}

// What the test hook defines: "name" (one argument) or "name/min/max". A live
// function of that name is replaced, as a build that changes one's arity
// would show it.
QStringList withTestFunction(QStringList lines, const QString& definition) {
  const QString name = definition.section('/', 0, 0);
  lines.erase(std::remove_if(lines.begin(), lines.end(),
                             [&name](const QString& line) {
                               return line.section('/', 0, 0) == name;
                             }),
              lines.end());
  lines.append(definition.contains('/') ? definition
                                        : registryLine(name, 1, 1));
  return lines;
}

QStringList liveRegistry(const QString& testFunction) {
  QStringList lines;
  for (const TSeExpr::FunctionInfo& info :
       TSeExpr::Program::builtinFunctions())
    lines.append(registryLine(QString::fromStdString(info.name), info.minArgs,
                              info.maxArgs));
  for (const TSeExpr::FunctionInfo& info :
       TSeExpr::Program::nativeFunctions())
    lines.append(registryLine(QString::fromStdString(info.name), info.minArgs,
                              info.maxArgs));
  for (const Signature& function : hostFunctions())
    lines.append(
        registryLine(function.name, function.minArgs, function.maxArgs));
  return testFunction.isEmpty() ? lines
                                : withTestFunction(lines, testFunction);
}

QStringList pinnedRegistry() {
  QStringList lines;
  for (const BuiltinFamily& family : builtinFamilies())
    for (const Signature& function : family.functions)
      lines.append(
          registryLine(function.name, function.minArgs, function.maxArgs));
  for (const Signature& function : hostFunctions())
    lines.append(
        registryLine(function.name, function.minArgs, function.maxArgs));
  return lines;
}

Registry buildRegistry(const QString& testFunction) {
  Registry result;
  result.live      = sortedUnique(liveRegistry(testFunction));
  result.pinned    = sortedUnique(pinnedRegistry());
  result.liveSha   = registryDigest(result.live);
  result.pinnedSha = registryDigest(result.pinned);
  for (const QString& line : result.live)
    if (!result.pinned.contains(line)) result.added.append(line);
  for (const QString& line : result.pinned)
    if (!result.live.contains(line)) result.removed.append(line);
  result.matches = result.liveSha == result.pinnedSha;
  return result;
}

// Computed at first use and kept: the registry is fixed for the process.
const Registry& registry() {
  static const Registry value = [] {
    QString testFunction;
#ifdef BUILD_UI_PORT_TESTS
    // Test-only: the variable defines one more function in the live registry,
    // as a build that defines one would show it; the pin never lists it.
    testFunction =
        qEnvironmentVariable("GROUNDZERO_TEST_SEEXPR_EXTRA_FUNCTION");
#endif
    return buildRegistry(testFunction);
  }();
  return value;
}

QJsonArray firstNames(const QStringList& names) {
  QJsonArray result;
  for (const QString& name : names.mid(0, 16)) result.append(name);
  return result;
}

// --- documents ----------------------------------------------------------------

QJsonObject documentObject(const QString& text) {
  QJsonParseError error;
  const QJsonDocument parsed =
      QJsonDocument::fromJson(text.toUtf8(), &error);
  return error.error == QJsonParseError::NoError && parsed.isObject()
             ? parsed.object()
             : QJsonObject();
}

void addProblem(std::vector<SeExprProblem>& problems, const char* code,
                const char* field, const QString& message) {
  SeExprProblem problem;
  problem.code    = code;
  problem.field   = field;
  problem.message = message.left(kMaxMessage);
  problems.push_back(problem);
}

// The version, engine, backend and sizes a document must have.
void headerProblems(const QJsonObject& object,
                    std::vector<SeExprProblem>& problems) {
  const int version = object.value("version").toInt(-1);
  if (version != 1) {
    addProblem(problems, "UNSUPPORTED_DOCUMENT_VERSION", "document",
               QString("The document is version %1; this worker runs "
                       "version 1.")
                   .arg(object.contains("version")
                            ? QString::number(version)
                            : QString("(none)")));
    return;
  }
  const QString backend = object.value("backend").toString("interpreter");
  if (backend != "interpreter")
    addProblem(problems, "UNAVAILABLE_BACKEND", "document",
               QString("Backend %1 is unavailable: procedure policy 1 runs "
                       "the interpreter only.")
                   .arg(backend.left(32)));
  if (object.contains("engine") &&
      object.value("engine").toString() !=
          QString::fromStdString(TSeExpr::Program::engineVersion()))
    addProblem(problems, "UNSUPPORTED_DOCUMENT_VERSION", "document",
               "The document was saved for another expression engine.");
  if (object.contains("functionPolicy") &&
      object.value("functionPolicy").toInt(-1) !=
          int(TSeExpr::Program::functionPolicyVersion()))
    addProblem(problems, "UNSUPPORTED_DOCUMENT_VERSION", "document",
               "The document was saved under another function policy.");
}

void channelProblems(const QJsonObject& object,
                     std::vector<SeExprProblem>& problems) {
  for (const char* channel : {"rgb", "alpha"}) {
    const QJsonValue source = object.value(channel);
    const QString name      = QString::fromLatin1(channel);
    if (!source.isString()) {
      addProblem(problems, "INVALID_DOCUMENT", channel,
                 QString("The %1 source must be a string.").arg(name));
      continue;
    }
    if (source.toString().toUtf8().size() > kMaxChannelBytes)
      addProblem(problems, "RESOURCE_LIMIT", channel,
                 QString("The %1 source is longer than 65536 bytes.")
                     .arg(name));
  }
}

// Counts of controls, and string controls that name a file or a directory.
void controlProblems(const QJsonObject& object,
                     std::vector<SeExprProblem>& problems) {
  const QJsonArray active  = object.value("controls").toArray();
  const QJsonArray archive = object.value("archive").toArray();
  if (active.size() > kMaxActiveControls)
    addProblem(problems, "RESOURCE_LIMIT", "controls",
               "A document has at most 128 active controls.");
  if (active.size() + archive.size() > kMaxStoredControls)
    addProblem(problems, "RESOURCE_LIMIT", "controls",
               "A document stores at most 512 controls, archived ones "
               "included.");
  for (const QJsonArray& group : {active, archive})
    for (const QJsonValue& value : group) {
      const QJsonObject control = value.toObject();
      const QString annotation  = control.value("annotationType").toString();
      if (control.value("type").toString() == "string" &&
          (annotation == "file" || annotation == "directory"))
        addProblem(problems, "INVALID_DOCUMENT", "controls",
                   QString("String control %1 names a %2 input: the effect "
                           "never reads it and it would store a local path "
                           "in the document.")
                       .arg(control.value("id").toString().left(48),
                            annotation));
    }
}

void locate(SeExprProblem& problem, const QString& source) {
  const QByteArray bytes = source.toUtf8();
  const int begin        = std::clamp(problem.begin, 0, int(bytes.size()));
  const QString before   = QString::fromUtf8(bytes.left(begin));
  problem.line           = before.count('\n') + 1;
  problem.column         = before.size() - (before.lastIndexOf('\n') + 1) + 1;
}

// The channel an effect's validation message names ("RGB: ..." or "Alpha:
// ..."), or document.
QString messageField(const std::string& message) {
  if (message.rfind("RGB: ", 0) == 0) return "rgb";
  if (message.rfind("Alpha: ", 0) == 0) return "alpha";
  return "document";
}

QString messageBody(const std::string& message) {
  const QString text = QString::fromStdString(message);
  const int colon    = text.indexOf(": ");
  return messageField(message) == "document" || colon < 0 ? text
                                                          : text.mid(colon + 2);
}

// The effect's own compile error as problems, positioned in the channel's
// source when the compiler named a position.
std::vector<SeExprProblem> compileProblems(
    const std::string& error, const std::vector<TSeExpr::Error>& diagnostics,
    const QJsonObject& object) {
  std::vector<SeExprProblem> problems;
  const QString field  = messageField(error);
  const QString source = object.value(field).toString();
  for (const TSeExpr::Error& entry : diagnostics) {
    SeExprProblem problem;
    problem.code    = "INVALID_DOCUMENT";
    problem.field   = field;
    problem.message = QString::fromStdString(entry.message).left(kMaxMessage);
    problem.begin   = std::min(entry.begin, kMaxNumberedPosition);
    problem.end     = std::min(std::max(entry.end, entry.begin),
                           kMaxNumberedPosition);
    locate(problem, source);
    problems.push_back(problem);
  }
  if (problems.empty())
    addProblem(problems, "INVALID_DOCUMENT", field.toLatin1().constData(),
               messageBody(error));
  return problems;
}

TFxSeExprSource* sourceOf(TFx* native) {
  auto* source = dynamic_cast<TFxSeExprSource*>(native);
  if (!source)
    throw Error("UNSUPPORTED_FX", "The effect is not a SeExpr effect.",
                {{"type", QString::fromStdString(native->getFxType())}});
  return source;
}

// --- the effect a tool names --------------------------------------------------

TFx* readOnlyRowFx(Document& document, const QString& id) {
  if (!document.readOnly) return nullptr;
  for (const ContentRow& row : document.readOnly->rows)
    if (row.fxId == id && row.fx) return row.fx;
  return nullptr;
}

// The node a handle names: an editable document's by its graph, a read-only
// document's also by the content rows that name SeExpr effects below its
// sub-xsheets.
TFx* procedureNode(Document& document, const QString& id) {
  try {
    return automationOwnedFx(document, id);
  } catch (const Error&) {
    TFx* row = readOnlyRowFx(document, id);
    if (!row) throw;
    return row;
  }
}

TFx* procedureNative(TFx* node, const QString& id) {
  TFx* native = automationParameterFx(node);
  if (!dynamic_cast<TFxSeExprSource*>(native))
    throw Error("UNSUPPORTED_FX", "The effect is not a SeExpr effect.",
                {{"fx_id", id},
                 {"type", QString::fromStdString(native->getFxType())}});
  return native;
}

// --- descriptions ---------------------------------------------------------------

QStringList simpleParameters(const QString& id, const QJsonObject& control) {
  const QString type = control.value("type").toString("scalar");
  const QString key  = "seexprControl_" + id + "__";
  if (type == "vector") return {key + "x", key + "y", key + "z"};
  if (type == "curve" || type == "colorcurve") {
    QStringList names;
    const int points = control.value("points").toArray().size();
    for (int index = 0; index < points; ++index)
      names << key + "p" + QString::number(index)
            << key + "v" + QString::number(index);
    return names;
  }
  if (type == "scalar" || type == "color" || type == "string")
    return {key + "value"};
  return {};
}

QJsonArray describeControls(const QJsonObject& object, const char* group,
                            int limit) {
  QJsonArray result;
  for (const QJsonValue& value : object.value(group).toArray()) {
    if (result.size() >= limit) break;
    const QJsonObject control = value.toObject();
    const QString id          = control.value("id").toString();
    QJsonObject entry{{"id", id},
                      {"name", control.value("name").toString()},
                      {"label", control.value("label").toString(
                                    control.value("name").toString())},
                      {"type", control.value("type").toString("scalar")}};
    for (const char* field : {"value", "min", "max", "integer", "points"})
      if (control.contains(field)) entry.insert(field, control.value(field));
    entry.insert("parameters",
                 QJsonArray::fromStringList(simpleParameters(id, control)));
    result.append(entry);
  }
  return result;
}

QJsonObject capabilities() {
  QJsonObject builtins;
  for (const BuiltinFamily& family : builtinFamilies()) {
    QJsonArray names;
    for (const Signature& function : family.functions)
      names.append(function.name);
    builtins.insert(family.name, names);
  }
  QJsonArray functions;
  for (const Signature& function : hostFunctions())
    functions.append(function.name);
  const QJsonArray variables{"x",     "y",   "u",    "v",   "width",
                             "height", "frame", "time", "fps", "seed",
                             "src",   "r",   "g",    "b",   "a"};
  const auto range = [](double minimum, double maximum) {
    return QJsonArray{minimum, maximum};
  };
  return {
      {"backends",
       QJsonObject{
           {"interpreter", true},
           {"llvm", false},
           {"llvm_built",
            TSeExpr::Program::backendAvailable(TSeExpr::Backend::LLVM)}}},
      {"builtins", builtins},
      {"host_functions", functions},
      {"context_variables", variables},
      {"console_output", "printf_refused_sprintf_allowed"},
      {"bounds",
       QJsonObject{{"document_bytes", kMaxDocumentBytes},
                   {"channel_source_bytes", kMaxChannelBytes},
                   {"active_controls", kMaxActiveControls},
                   {"stored_controls", kMaxStoredControls},
                   {"syntax_tree_depth", 128},
                   {"steps_per_evaluation", 1000000},
                   {"frame_steps_per_pixel", kAutomationSeExprStepsPerPixel},
                   {"string_bytes", 1048576},
                   {"vector_dimension", 16},
                   {"animation_keys_per_curve", 64},
                   {"animation_keys_stored", 512},
                   {"width_height", range(1, 4096)},
                   {"fps", range(1, 240)},
                   {"sampling_radius", range(0, 256)},
                   {"seed", range(0, 2147483647)}}}};
}

QJsonObject diagnosticRow(const SeExprProblem& problem) {
  QJsonObject row{{"field", problem.field}, {"message", problem.message}};
  if (problem.begin >= 0) {
    row.insert("begin", problem.begin);
    row.insert("end", std::max(problem.end, problem.begin));
  }
  if (problem.line > 0) {
    row.insert("line", std::min(problem.line, 100000));
    row.insert("column", std::min(problem.column, 100000));
  }
  return row;
}

// The refusal an apply makes of a document: its first problem's code, the
// others as diagnostics.
[[noreturn]] void refuse(const std::vector<SeExprProblem>& problems,
                         const QString& fxId) {
  throw Error(problems.front().code, problems.front().message,
              {{"fx_id", fxId},
               {"diagnostics", automationSeExprDiagnostics(problems)}});
}

// --- the tools ------------------------------------------------------------------

QJsonValue inspectSeExpr(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const QString id   = requiredString(params, "fx_id");
  TFx* native        = procedureNative(procedureNode(document, id), id);
  const QString text = automationSeExprText(native);
  const std::vector<SeExprProblem> problems =
      automationSeExprPolicyProblems(native, text);
  const QJsonObject object = documentObject(text);
  const bool pinned        = automationSeExprRegistryPinned();
  QJsonArray diagnostics   = automationSeExprDiagnostics(problems);
  if (!pinned && diagnostics.size() < kMaxDiagnostics)
    diagnostics.append(QJsonObject{
        {"field", "document"},
        {"message",
         "The function registry is not the one procedure policy 1 pins, so "
         "no SeExpr effect is admitted (registry_changed)."}});
  const QString backend = object.value("backend").toString("interpreter");
  QJsonObject result{
      {"fx_id", id},
      {"document_text", text},
      {"document_sha256", automationSeExprSha256(text)},
      {"version", std::clamp(object.value("version").toInt(0), 0, 1000)},
      {"engine",
       object.contains("engine")
           ? object.value("engine").toString().left(128)
           : QString::fromStdString(TSeExpr::Program::engineVersion())},
      {"backend", backend == "llvm" ? "llvm" : "interpreter"},
      {"function_policy",
       std::clamp(object.value("functionPolicy")
                      .toInt(int(TSeExpr::Program::functionPolicyVersion())),
                  0, 1000)},
      {"evaluable", problems.empty()},
      {"admitted",
       problems.empty() && pinned && !document.readOnly &&
           findAutomationFxTypeProfile(native->getFxType()) != nullptr},
      {"registry_sha256", automationSeExprRegistrySha256()},
      {"diagnostics", diagnostics},
      {"controls", describeControls(object, "controls", kMaxActiveControls)},
      {"archived_controls",
       describeControls(object, "archive", kMaxStoredControls)},
      {"capabilities", capabilities()}};
  if (document.readOnly)
    result.insert("read_only_render", "blocked_external_code");
  return result;
}

QJsonObject sampleRow(TFxSeExprSource* source, const QString& draft,
                      int frame) {
  TSeExpr::Value color;
  double alpha = 0;
  std::string error;
  QJsonObject row{
      {"frame", frame},
      {"context", "u = v = 0.5, no source pixels, sample_rgb and sample_alpha "
                  "return 0, no linear colour"}};
  if (!source->sampleSeExprDocument(draft.toStdWString(), frame, color, alpha,
                                    error) ||
      color.number.size() < 3) {
    row.insert("ok", false);
    row.insert("message", QString::fromStdString(error).left(kMaxMessage));
    return row;
  }
  row.insert("ok", true);
  row.insert("rgb", QJsonArray{color.number[0], color.number[1],
                               color.number[2]});
  row.insert("alpha", alpha);
  return row;
}

QJsonValue validateSeExpr(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const QString id   = requiredString(params, "fx_id");
  TFx* native        = procedureNative(procedureNode(document, id), id);
  automationRequireSeExprRegistry();
  const QString draft = requiredString(params, "draft");
  const std::vector<SeExprProblem> problems =
      automationSeExprPolicyProblems(native, draft);
  QJsonArray samples;
  if (problems.empty())
    for (const QJsonValue& frame : params.value("sample_frames").toArray())
      samples.append(sampleRow(sourceOf(native), draft, frame.toInt()));
  return QJsonObject{{"valid", problems.empty()},
                     {"draft_sha256", automationSeExprSha256(draft)},
                     {"diagnostics", automationSeExprDiagnostics(problems)},
                     {"samples", samples}};
}

void requireUnlinked(TFx* native, const QString& id) {
  if (native->getLinkedFx() != native)
    throw Error("INVALID_PARAMS",
                "The effect shares its parameters with linked effects; "
                "remove the link (fx.link.remove) before changing its "
                "program.",
                {{"fx_id", id}, {"reason", "linked_parameters"}});
}

// The effect stores the document in its canonical form (it adds the engine
// and policy versions and the registry, and moves removed controls to the
// archive), so the stored text is compared by what the draft states: its
// program and the ids of its controls.
bool storedTakesDraft(const QString& stored, const QString& draft) {
  const QJsonObject kept  = documentObject(stored);
  const QJsonObject given = documentObject(draft);
  for (const char* field : {"rgb", "alpha"})
    if (kept.value(field) != given.value(field)) return false;
  QStringList keptIds;
  for (const QJsonValue& control : kept.value("controls").toArray())
    keptIds.append(control.toObject().value("id").toString());
  for (const QJsonValue& control : given.value("controls").toArray())
    if (!keptIds.contains(control.toObject().value("id").toString()))
      return false;
  return true;
}

QJsonValue applySeExpr(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const QString id   = requiredString(params, "fx_id");
  TFx* node          = automationOwnedFx(document, id);
  TFx* native        = procedureNative(node, id);
  TFxSeExprSource* source = sourceOf(native);
  automationRequireColumnEditable(document, node);
  requireUnlinked(native, id);
  automationRequireSeExprRegistry();
  const QString before = automationSeExprText(native);
  if (requiredString(params, "expected_source_sha256") !=
      automationSeExprSha256(before))
    throw Error("DOCUMENT_CHANGED",
                "The program changed since it was read; inspect it again.",
                {{"fx_id", id},
                 {"document_sha256", automationSeExprSha256(before)}});
  const QString draft = requiredString(params, "draft");
  const std::vector<SeExprProblem> problems =
      automationSeExprPolicyProblems(native, draft);
  if (!problems.empty()) refuse(problems, id);
  if (draft != before) {
    // The document is set once; the effect stores text it cannot run
    // unchecked, so it is validated again from what the effect holds.
    context.markMutationStarted();
    TStringParam* parameter = source->seExprDocumentParam();
    parameter->setValue(draft.toStdWString());
    const QString stored = automationSeExprText(native);
    const std::vector<SeExprProblem> after =
        automationSeExprPolicyProblems(native, stored);
    if (!storedTakesDraft(stored, draft) || !after.empty()) {
      parameter->setValue(before.toStdWString());
      throw Error("INVALID_DOCUMENT",
                  "The effect did not take the program; it keeps the "
                  "previous one.",
                  {{"fx_id", id},
                   {"diagnostics", automationSeExprDiagnostics(after)}});
    }
  }
  const QString text = automationSeExprText(native);
  return QJsonObject{
      {"fx_id", id},
      {"document_sha256", automationSeExprSha256(text)},
      {"controls", describeControls(documentObject(text), "controls",
                                    kMaxActiveControls)}};
}

QJsonObject handle() {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
}

QJsonObject draftSchema() {
  return {{"type", "string"}, {"minLength", 2}, {"maxLength", kMaxDocumentBytes}};
}

void requireRegistry(const Registry& value) {
  if (value.matches) return;
  throw Error("UNAVAILABLE_BACKEND",
              "The worker's SeExpr function registry is not the one "
              "procedure policy 1 pins, so no SeExpr effect is admitted.",
              {{"cause", "registry_changed"},
               {"registry_sha256", value.liveSha},
               {"pinned_registry_sha256", value.pinnedSha},
               {"added", firstNames(value.added)},
               {"removed", firstNames(value.removed)}});
}

}  // namespace

bool automationSeExprRegistryPinned() { return registry().matches; }

QString automationSeExprRegistrySha256() { return registry().liveSha; }

void automationRequireSeExprRegistry() { requireRegistry(registry()); }

#ifdef BUILD_UI_PORT_TESTS
void automationRequireSeExprRegistryWith(const QString& testFunction) {
  requireRegistry(buildRegistry(testFunction));
}
#endif

std::vector<SeExprProblem> automationSeExprDocumentProblems(
    const QString& text) {
  std::vector<SeExprProblem> problems;
  if (text.toUtf8().size() > kMaxDocumentBytes) {
    addProblem(problems, "RESOURCE_LIMIT", "document",
               "The document is larger than 262144 bytes.");
    return problems;
  }
  const QJsonObject object = documentObject(text);
  if (object.isEmpty()) {
    addProblem(problems, "INVALID_DOCUMENT", "document",
               "The document is not a JSON object.");
    return problems;
  }
  headerProblems(object, problems);
  if (!problems.empty() && problems.front().code != "UNAVAILABLE_BACKEND")
    return problems;
  channelProblems(object, problems);
  controlProblems(object, problems);
  return problems;
}

std::vector<SeExprProblem> automationSeExprPolicyProblems(
    TFx* native, const QString& text) {
  std::vector<SeExprProblem> problems = automationSeExprDocumentProblems(text);
  if (!problems.empty()) return problems;
  std::string error;
  std::vector<TSeExpr::Error> diagnostics;
  if (sourceOf(native)->validateSeExprDocument(text.toStdWString(), 0, error,
                                               &diagnostics))
    return {};
  return compileProblems(error, diagnostics, documentObject(text));
}

bool automationSeExprIsFutureDocument(const QString& text) {
  const std::vector<SeExprProblem> problems =
      automationSeExprDocumentProblems(text);
  return !problems.empty() &&
         problems.front().code == "UNSUPPORTED_DOCUMENT_VERSION";
}

QJsonArray automationSeExprDiagnostics(
    const std::vector<SeExprProblem>& problems) {
  QJsonArray rows;
  for (const SeExprProblem& problem : problems) {
    if (rows.size() >= kMaxDiagnostics) break;
    rows.append(diagnosticRow(problem));
  }
  return rows;
}

QString automationSeExprText(TFx* native) {
  return QString::fromStdWString(
      sourceOf(native)->seExprDocumentParam()->getValue());
}

QString automationSeExprSha256(const QString& text) {
  return QString::fromLatin1(
      QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256)
          .toHex());
}

QJsonObject automationProcedureProvenance(TFx* effect) {
  if (!dynamic_cast<TFxSeExprSource*>(effect)) return {};
  return {{"document_sha256",
           automationSeExprSha256(automationSeExprText(effect))},
          {"function_policy", kAutomationSeExprPolicyVersion}};
}

bool automationIsProcedure(TFx* node) {
  TFx* native = node;
  if (auto* wrapper = dynamic_cast<TZeraryColumnFx*>(node))
    native = wrapper->getZeraryFx();
  return native && dynamic_cast<TFxSeExprSource*>(native) &&
         findAutomationFxTypeProfile(native->getFxType()) != nullptr;
}

QJsonArray seExprOperations() {
  QJsonArray catalog;
  catalog.append(operation(
      "fx.seexpr.inspect",
      "Show a SeExpr effect's program text and its SHA-256, the policy and "
      "whether it can run. Works on read-only documents. Lists the active "
      "and archived controls, the builtins and the limits.",
      {{"document_id", handle()}, {"fx_id", handle()}},
      {"document_id", "fx_id"}));
  catalog.append(operation(
      "fx.seexpr.validate",
      "Check a draft program against the procedure policy without changing "
      "anything, and evaluate it at up to 64 sample frames at u = v = 0.5 "
      "with no source pixels.",
      {{"document_id", handle()},
       {"fx_id", handle()},
       {"draft", draftSchema()},
       {"sample_frames", QJsonObject{{"type", "array"},
                                     {"maxItems", kMaxSampleFrames},
                                     {"items", integerSchema(0, kMaxFrame)}}}},
      {"document_id", "fx_id", "draft"}));
  catalog.append(operation(
      "fx.seexpr.apply",
      "Replace a SeExpr effect's program after validation, as one revision.",
      {{"document_id", handle()},
       {"fx_id", handle()},
       {"expected_source_sha256",
        QJsonObject{{"type", "string"}, {"pattern", "^[0-9a-f]{64}$"}}},
       {"draft", draftSchema()}},
      {"document_id", "fx_id", "expected_source_sha256", "draft"}, true));
  return catalog;
}

QJsonValue executeSeExpr(Context& context, const QString& method,
                         const QJsonObject& params) {
  if (method == "fx.seexpr.inspect") return inspectSeExpr(context, params);
  if (method == "fx.seexpr.validate") return validateSeExpr(context, params);
  if (method == "fx.seexpr.apply") return applySeExpr(context, params);
  throw Error("unknown_method", "Unknown SeExpr operation: " + method);
}

}  // namespace GroundzeroAutomation
