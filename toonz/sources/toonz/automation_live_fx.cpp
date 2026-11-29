#include "automation_live_fx.h"

#include "automation_fx.h"
#include "automation_fx_journal.h"
#include "automation_fx_parameter.h"
#include "automation_fx_profile.h"
#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_history.h"
#include "automation_live_protocol.h"
#include "automation_live_sheet.h"
#include "automation_live_w6.h"

#include "historytypes.h"
#include "tapp.h"
#include "tconst.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "tfxattributes.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "tundo.h"
#include "tzeraryfx.h"
#include "toonz/fxcommand.h"
#include "toonz/fxdag.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/tfxhandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshzeraryfxcolumn.h"

#include <QApplication>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QWidget>

#include <map>
#include <memory>
#include <set>
#include <vector>

// Shared rules (contracts/w4-live-core/SHARED-RULES.md) as this domain meets
// them:
//   R-U1, R-U2  commitUndo() for parameters and the output choice (own
//               LiveUndo classes), commitBlock() for TFxCommand routes
//   R-U4, R-S1  admit(), then the detached checks, then the no-change test,
//               all before the commit call
//   R-X1, R-X2  routes get a TXsheetHandle bound to the root sheet and a
//               TFxHandle no panel shows (D-LF-6); nothing current is read
//   R-C3        every edit verifies its post-state and the graph diff
//   R-T3        receipts within the 4096-byte bound, graph_delta truncated

namespace GroundzeroAutomation {
namespace Live {
namespace {

// What a receipt may spend outside graph_delta; the service adds its own
// fields (instance, epoch, operation, state) to the result afterwards.
constexpr int kReceiptBudget = maximumReceiptBytes - 320;

#ifdef BUILD_UI_PORT_TESTS
QString liveFxFault;
#endif

bool faultFires(const char* name) {
#ifdef BUILD_UI_PORT_TESTS
  if (liveFxFault != QLatin1String(name)) return false;
  liveFxFault.clear();
  return true;
#else
  Q_UNUSED(name);
  return false;
#endif
}

QString detachedName(const QString& method) { return method.mid(5); }

// --- Busy guards (R-O3, D-LF-16) -------------------------------------------

bool schematicDrag(const QWidget* widget) {
  if (!widget->isVisible() || !widget->inherits("SchematicSceneViewer"))
    return false;
  const auto* view = qobject_cast<const QGraphicsView*>(widget);
  return view && view->scene() && view->scene()->mouseGrabberItem();
}

// --- Graph membership and names --------------------------------------------

std::set<TFx*> members(TXsheet* sheet) {
  std::set<TFx*> result;
  FxDag* graph = sheet->getFxDag();
  graph->getInternalFxs()->getFxs(result);
  result.insert(graph->getXsheetFx());
  for (int index = 0; index < graph->getOutputFxCount(); ++index)
    result.insert(graph->getOutputFx(index));
  for (int index = 0; index < sheet->getColumnCount(); ++index) {
    TXshColumn* column = sheet->getColumn(index);
    if (column && column->getFx()) result.insert(column->getFx());
  }
  result.erase(nullptr);
  return result;
}

// The effect a live handle names, still in the root graph (R-S4).
TFx* memberFx(SceneState& state, const QJsonObject& params, const char* field) {
  const QString id = requiredString(params, field);
  TFx* fx          = resolveFx(state, id);
  if (!members(rootSheet(state)).count(fx))
    throw Error("target_deleted", "The FX no longer belongs to the root graph.",
                {{field, id}});
  return fx;
}

// R-O1, R-O8, R-S4, R-O3, R-S1, R-S3, in that order, before any domain
// check: a handle the scene retired is target_deleted rather than stale.
void admit(SceneState& state, const QJsonObject& params) {
  requireWritable(state, params);
  for (const char* field : {"fx_id", "source_fx_id"})
    if (params.contains(field)) memberFx(state, params, field);
  requireFxNotBusy();
  requireDocumentFresh(state, params);
}

// Live handles of the graph before an edit, so a result names an effect the
// edit removed by the handle the caller knew. Call operator() after
// refreshScene(), which retires every handle when a membership changed.
class Names final {
public:
  explicit Names(SceneState& state) : m_state(state) {
    for (TFx* fx : members(rootSheet(state))) {
      m_held.push_back(TFxP(fx));
      m_before.emplace(fx, fxHandle(state, fx));
    }
  }
  QString operator()(TFx* fx) const {
    if (members(rootSheet(m_state)).count(fx)) return fxHandle(m_state, fx);
    const auto found = m_before.find(fx);
    return found == m_before.end() ? QString() : found->second;
  }
  AutomationFxNames descriptions() const {
    return {
        [this](TFx* fx) { return (*this)(fx); },
        [this](TXshColumn* column) { return columnHandle(m_state, column); }};
  }

private:
  SceneState& m_state;
  // Held so a removed effect's pointer is never reused while it is named.
  std::vector<TFxP> m_held;
  std::map<TFx*, QString> m_before;
};

// The handle of the first member of fx's linked group in sheet order, as the
// group id; null for an effect whose parameters are its own.
QJsonValue linkedGroupId(SceneState& state, TFx* fx,
                         const std::function<QString(TFx*)>& name) {
  const auto ring = automationFxRingInSheetOrder(rootSheet(state), fx);
  if (ring.empty()) return QJsonValue();
  return "fxlink_" + name(ring.front());
}

QJsonArray affectedIds(SceneState& state, TFx* fx,
                       const std::function<QString(TFx*)>& name) {
  QJsonArray ids;
  for (TFx* member : automationFxRingInSheetOrder(rootSheet(state), fx))
    ids.append(name(member));
  if (ids.isEmpty()) ids.append(name(fx));
  return ids;
}

// --- Root-bound handles (D-LF-6) -------------------------------------------

// The handles a TFxCommand route keeps for its undo: the sheet handle stays
// bound to the root sheet, so the person's Undo acts there even from inside a
// sub-xsheet, and the FX handle is shown by no panel, so no route moves the
// person's current FX. Both forward change notifications, never a switch.
class RootHandles final : public QObject {
public:
  explicit RootHandles(TXsheet* sheet) {
    m_sheet.setXsheet(sheet);
    connect(&m_sheet, &TXsheetHandle::xsheetChanged, this, []() {
      TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
    });
    connect(&m_fx, &TFxHandle::fxChanged, this,
            []() { TApp::instance()->getCurrentFx()->notifyFxChanged(); });
  }
  TXsheetHandle* sheet() { return &m_sheet; }
  TFxHandle* fx() { return &m_fx; }

private:
  TXsheetHandle m_sheet;
  TFxHandle m_fx;
};

// A child of the commit block that owns the handles its routes' undos use,
// so they live exactly as long as the entry. It changes nothing.
class HandlesKeeper final : public TUndo {
public:
  HandlesKeeper(std::shared_ptr<RootHandles> handles,
                std::shared_ptr<void> lease)
      : m_handles(std::move(handles)), m_lease(std::move(lease)) {}
  void undo() const override {}
  void redo() const override {}
  int getSize() const override { return static_cast<int>(sizeof(*this)); }

private:
  std::shared_ptr<RootHandles> m_handles;
  std::shared_ptr<void> m_lease;
};

// Runs the native routes of one shape (b) commit with root-bound handles and
// adds the keeper when a route added an entry, also when a later step throws:
// the partial block keeps entries whose undo reads these handles. A route
// that adds nothing and leaves the expected change missing is a silent
// refusal (D-LF-17).
class Routes final {
public:
  explicit Routes(SceneState& state)
      : m_state(state)
      , m_handles(std::make_shared<RootHandles>(rootSheet(state)))
      , m_start(TUndoManager::manager()->changeGeneration()) {}
  ~Routes() { keep(); }
  Routes(const Routes&)            = delete;
  Routes& operator=(const Routes&) = delete;
  TXsheetHandle* sheet() { return m_handles->sheet(); }
  TFxHandle* fx() { return m_handles->fx(); }
  bool added() const {
    return TUndoManager::manager()->changeGeneration() != m_start;
  }
  // After the first route of a composed edit (R-U6 compound rule).
  void betweenRoutes() {
    if (faultFires("fx-second-route-throws"))
      throw Error("native_error",
                  "Test fault: the second route of a composed edit failed.");
  }
  void keep() {
    if (m_kept || !added()) return;
    m_kept = true;
    TUndoManager::manager()->add(
        new HandlesKeeper(m_handles, sceneLease(m_state)));
  }
  void requireApplied(bool applied) {
    if (applied) return;
    throw Error("native_error",
                "The editor command refused the edit without saying so.",
                {{"reason", "silent_refusal"}, {"changed", added()}});
  }

private:
  SceneState& m_state;
  std::shared_ptr<RootHandles> m_handles;
  std::uint64_t m_start;
  bool m_kept = false;
};

// --- The core's editor context (R-X5) ---------------------------------------
// A route that can remove or replace the person's current FX runs with the
// person's own FX handle inside the core's editor context, so TFxCommand
// applies the editor's fallbacks; the result is the edit's context_reset.
// The sheet handle stays root-bound.
QJsonObject withPersonFx(SceneState& state,
                         const std::function<ContextRemap(TFxHandle*)>& route) {
  return withEditorContext(state, [&](const EditorContext& context) {
    return route(context.fx);
  });
}

// The pointer names a graph change takes inside a commit, before refresh.
QString pointerName(TFx* fx) {
  return QString::number(reinterpret_cast<quintptr>(fx), 16);
}

// R-C3: the graph changed only in the entries `allowed` accepts.
void requireOnlyChanges(
    FxGraphChange& change, const QString& tool, const QJsonObject& params,
    const std::function<bool(const QJsonObject&)>& allowed) {
  const QJsonObject delta = change.delta(tool, params, pointerName);
  for (const QJsonValue& item : delta.value("entries").toArray())
    if (!allowed(item.toObject()))
      throw Error("native_error",
                  "The editor command changed the FX graph outside the edit.",
                  {{"entry_kind", item.toObject().value("kind")}});
}

bool isEntry(const QJsonObject& entry, const char* kind, TFx* fx) {
  return entry.value("kind") == kind && entry.value("fx_id") == pointerName(fx);
}

// --- Results (R-T3) --------------------------------------------------------

QJsonObject truncated(QJsonObject delta, int budget) {
  QJsonArray kept;
  int used = 0;
  for (const QJsonValue& item : delta.value("entries").toArray()) {
    used +=
        QJsonDocument(item.toObject()).toJson(QJsonDocument::Compact).size();
    if (used > budget) break;
    kept.append(item);
  }
  delta["truncated"] = kept.size() < delta.value("entries").toArray().size();
  delta["entries"]   = kept;
  return delta;
}

int compactSize(const QJsonObject& value) {
  return QJsonDocument(value).toJson(QJsonDocument::Compact).size();
}

// The common live fields around a tool's domain fields. `fields` runs after
// the refresh that retires handles an edit's membership change made stale.
QJsonObject receipt(SceneState& state, const QJsonObject& params,
                    const QJsonObject& history,
                    const std::function<QJsonObject()>& fields,
                    FxGraphChange* change, const Names* names) {
  const bool added = history.value("entries_added").toInt() > 0;
  // R-C3, the scope half: an FX edit changes the fx section; a generator
  // also has its column and that column's stage object.
  if (added) {
    const QString method = params.value("method").toString();
    EditScope scope;
    scope.sections = {"fx"};
    // The native column insert or removal keeps pose entries on their
    // columns (scene_content, AM-LC-2-2).
    if (method == "live.fx.create" || method == "live.fx.delete")
      scope.sections +=
          QSet<QString>{"columns", "stage_objects", "scene_content"};
    ScopeCheck::verifyAfter(state, scope);
  }
  refreshScene(state);
  QJsonObject result           = fields();
  result["changed"]            = added;
  result["undo_entry_added"]   = added;
  result["before_fingerprint"] = params.value("expected_fingerprint");
  result["after_fingerprint"]  = documentFingerprint(state);
  result["observation_serial"] =
      refreshScene(state).value("observation_serial");
  result["history"]     = history;
  result["graph_delta"] = QJsonValue();
  if (!change || !added) return result;
  const QJsonObject delta =
      change->delta(detachedName(params.value("method").toString()), params,
                    [names](TFx* fx) { return (*names)(fx); });
  result["graph_delta"] =
      truncated(delta, kReceiptBudget - compactSize(result));
  return result;
}

QJsonObject unchanged(SceneState& state, const QJsonObject& params,
                      const std::function<QJsonObject()>& fields) {
  return receipt(state, params, unchangedHistory(state), fields, nullptr,
                 nullptr);
}

CommitLabel label(const QJsonObject& params, const QString& text) {
  return {"fx", params.value("operation_id").toString(), text};
}

void notifyXsheet() {
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
}

// --- Parameters (LF1, D-LF-7) ----------------------------------------------

void notifyParameter() {
  TApp::instance()->getCurrentFx()->notifyFxChanged();
  notifyXsheet();
}

// R-U2 (a): the whole parameter before and after, restored with TParam::copy
// as the FX Settings undos restore. copy keeps the curve's editor lock, so the
// person's later lock never blocks this Undo.
class LiveParameterUndo final : public LiveUndo {
public:
  LiveParameterUndo(TParam* param, const QString& label,
                    std::shared_ptr<void> lease)
      : LiveUndo("fx", label, std::move(lease))
      , m_param(param)
      , m_before(param->clone()) {}
  void captureAfter() { m_after = m_param->clone(); }
  void restoreBefore() const { m_param->copy(m_before.getPointer()); }
  void undo() const override {
    restoreBefore();
    notifyParameter();
  }
  void redo() const override {
    m_param->copy(m_after.getPointer());
    notifyParameter();
  }
  int getSize() const override { return static_cast<int>(sizeof(*this)); }
  int getHistoryType() override { return HistoryType::Fx; }

private:
  TParamP m_param, m_before, m_after;
};

struct ParameterEdit final {
  TFx* fx       = nullptr;
  TParam* param = nullptr;
  QString name;
  QJsonValue value;
  int frame = 0;
  bool key  = false;
  AutomationFxEdit shape;
};

// The ring's members are all in the root graph and the profile (D-LF-8).
void requireRingInGraph(SceneState& state, TFx* fx) {
  const auto graph = members(rootSheet(state));
  for (TFx* node : automationLinkedNodes(fx)) {
    if (!graph.count(node))
      throw Error("UNSUPPORTED_FX",
                  "A member of the effect's linked group is outside the root "
                  "graph.");
    automationRequireProfileFx(node);
  }
}

// The live FX tools take only the types the profile marks live (W7 file map
// rule 16): a type admitted for detached documents but not qualified live is
// refused by name. A type outside the profile keeps the detached refusal
// (UNSUPPORTED_FX) that the later checks give.
void requireLiveType(TFx* effect) {
  const std::string type = effect->getFxType();
  if (automationFxTypeLive(type) ||
      !isAutomationFxTypeSupported(QString::fromStdString(type)))
    return;
  throw Error(
      "unsupported_target",
      "This effect type is admitted in detached documents but not "
      "qualified for live editing.",
      {{"reason", "type_not_live"}, {"type", QString::fromStdString(type)}});
}

// fx.parameter.set and .set_key's checks, in the detached handler's order,
// after the live type check.
ParameterEdit checkedParameter(SceneState& state, const QJsonObject& params,
                               bool key) {
  ParameterEdit edit;
  const QString id = requiredString(params, "fx_id");
  edit.fx          = memberFx(state, params, "fx_id");
  requireLiveType(automationParameterFx(edit.fx));
  edit.name        = requiredString(params, "parameter");
  edit.param       = automationEditableParameter(edit.fx, edit.name);
  automationRequireLinkedUnlocked(rootSheet(state), edit.fx);
  requireRingInGraph(state, edit.fx);
  automationRequireUnlockedCurve(edit.fx, edit.param, edit.name, id);
  edit.key   = key;
  edit.frame = key ? integerParam(params, "frame", 0, 999999, 0) : 0;
  edit.value = params.value("value");
  edit.shape = automationFxEdit(automationParameterFx(edit.fx), edit.name,
                                edit.frame, key);
  automationValidateParameterValue(
      edit.shape, edit.value,
      automationParameterValueSchema(edit.fx, edit.param, edit.name));
  automationValidateParameterKind(edit.param, key);
  try {
    automationValidateEditedProfile(edit.fx, edit.name, edit.value, edit.frame,
                                    key);
  } catch (Error& error) {
    if (error.code == "PARAMETER_CONSTRAINT") error.details.insert("fx_id", id);
    throw;
  }
  return edit;
}

QJsonObject parameterFields(SceneState& state, const ParameterEdit& edit,
                            const Names& names) {
  QJsonObject result =
      automationDescribeParameter(edit.fx, edit.param, edit.name, edit.frame);
  const std::function<QString(TFx*)> name = names;
  result["fx_id"]                         = name(edit.fx);
  result["affected_fx_ids"]               = affectedIds(state, edit.fx, name);
  result["linked_group_id"]               = linkedGroupId(state, edit.fx, name);
  return result;
}

QJsonObject setParameter(SceneState& state, const QJsonObject& params,
                         bool key) {
  admit(state, params);
  const ParameterEdit edit = checkedParameter(state, params, key);
  const Names names(state);
  const auto fields = [&]() { return parameterFields(state, edit, names); };
  const AutomationFxEdit& shape = edit.shape;
  if (automationParameterUnchanged(edit.param, edit.value, shape))
    return unchanged(state, params, fields);
  std::set<QString> ring;
  for (TFx* node : automationLinkedNodes(edit.fx))
    ring.insert(pointerName(node));
  FxGraphChange change(rootSheet(state));
  const QString tool = detachedName(params.value("method").toString());
  QJsonObject history =
      commitUndo(state, label(params, key ? "FX Key" : "FX Parameter"), [&]() {
        auto undo = std::make_unique<LiveParameterUndo>(
            edit.param, key ? "FX Key" : "FX Parameter", sceneLease(state));
        try {
          automationApplyParameter(edit.param, edit.value, shape);
          automationVerifyParameterEdit(edit.param, edit.value, shape);
          requireOnlyChanges(change, tool, params, [&](const QJsonObject& e) {
            return e.value("kind") == "node" &&
                   ring.count(e.value("fx_id").toString()) &&
                   e.value("aspects") == QJsonArray{"parameters"} &&
                   e.value("parameters_changed") == QJsonArray{edit.name};
          });
        } catch (...) {
          undo->restoreBefore();
          throw;
        }
        undo->captureAfter();
        return std::unique_ptr<LiveUndo>(std::move(undo));
      });
  notifyParameter();
  return receipt(state, params, history, fields, &change, &names);
}

// --- Wiring (LF2) ----------------------------------------------------------

int portIndex(TFx* fx, TFxPort* port) {
  TFx* owner = automationParameterFx(fx);
  for (int index = 0; index < owner->getInputPortCount(); ++index)
    if (owner->getInputPort(index) == port) return index;
  throw Error("native_error", "The port is not one of the effect's ports.");
}

QJsonObject describe(SceneState& state, TFx* fx, const Names& names) {
  return automationDescribeFx(fx, rootSheet(state)->getFxDag(),
                              names.descriptions());
}

struct Wiring final {
  TFx* destination = nullptr;
  TFxPort* port    = nullptr;
  TFx* source      = nullptr;
};

Wiring checkedWiring(SceneState& state, const QJsonObject& params,
                     bool disconnect) {
  validateAutomationFxGraph(*sceneOf(state));
  Wiring wiring;
  wiring.destination = memberFx(state, params, "fx_id");
  wiring.port        = automationEditablePort(wiring.destination,
                                              requiredString(params, "port"));
  wiring.source =
      disconnect ? nullptr : memberFx(state, params, "source_fx_id");
  automationValidateConnection(rootSheet(state)->getFxDag(), wiring.destination,
                               wiring.port, wiring.source);
  return wiring;
}

bool terminal(SceneState& state, TFx* fx) {
  return rootSheet(state)->getFxDag()->getTerminalFxs()->containsFx(fx);
}

// fx.connect: setParent, then connectNodesToXsheet when setParent's legacy
// rule drops the source's only (terminal) output, so the terminal set never
// changes implicitly (D-LF-3).
QJsonObject connectFx(SceneState& state, const QJsonObject& params) {
  admit(state, params);
  const Wiring wiring = checkedWiring(state, params, false);
  const Names names(state);
  const auto fields = [&]() {
    return describe(state, wiring.destination, names);
  };
  if (wiring.port->getFx() == wiring.source)
    return unchanged(state, params, fields);
  const bool wasTerminal = terminal(state, wiring.source);
  const bool restore =
      wasTerminal && wiring.source->getOutputConnectionCount() == 0;
  const int index = portIndex(wiring.destination, wiring.port);
  FxGraphChange change(rootSheet(state));
  QJsonObject history = commitBlock(state, label(params, "Connect FX"), [&]() {
    Routes routes(state);
    if (!faultFires("fx-route-noop"))
      TFxCommand::setParent(wiring.source, wiring.destination, index,
                            routes.sheet());
    routes.requireApplied(wiring.port->getFx() == wiring.source);
    if (restore) {
      routes.betweenRoutes();
      TFxCommand::connectNodesToXsheet({TFxP(wiring.source)}, routes.sheet());
    }
    routes.keep();
    if (terminal(state, wiring.source) != wasTerminal)
      throw Error("native_error", "The connection changed a terminal link.");
    requireOnlyChanges(change, "fx.connect", params, [&](const QJsonObject& e) {
      return isEntry(e, "edge", wiring.destination) &&
             e.value("port") == requiredString(params, "port");
    });
  });
  // setParent's do path notifies nothing (FXR-05 F3); connectNodesToXsheet's
  // do path notifies once already.
  if (!restore) notifyXsheet();
  return receipt(state, params, history, fields, &change, &names);
}

// fx.disconnect: the schematic's Delete on the one selected link.
QJsonObject disconnectFx(SceneState& state, const QJsonObject& params) {
  admit(state, params);
  const Wiring wiring = checkedWiring(state, params, true);
  const Names names(state);
  const auto fields = [&]() {
    return describe(state, wiring.destination, names);
  };
  if (!wiring.port->getFx()) return unchanged(state, params, fields);
  const TFxCommand::Link link(wiring.port->getFx(), wiring.destination,
                              portIndex(wiring.destination, wiring.port));
  FxGraphChange change(rootSheet(state));
  QJsonObject history =
      commitBlock(state, label(params, "Disconnect FX"), [&]() {
        Routes routes(state);
        if (!faultFires("fx-route-noop"))
          TFxCommand::deleteSelection({}, {link}, {}, routes.sheet(),
                                      routes.fx());
        routes.requireApplied(!wiring.port->getFx());
        routes.keep();
        requireOnlyChanges(
            change, "fx.disconnect", params, [&](const QJsonObject& e) {
              return isEntry(e, "edge", wiring.destination) &&
                     e.value("port") == requiredString(params, "port");
            });
      });
  return receipt(state, params, history, fields, &change, &names);
}

// fx.terminal.set: connect or disconnect the effect from the Xsheet node.
QJsonObject setTerminal(SceneState& state, const QJsonObject& params) {
  admit(state, params);
  TFx* fx = memberFx(state, params, "fx_id");
  validateAutomationFxGraph(*sceneOf(state));
  automationRequireTerminalEditable(fx);
  automationRequireColumnUnlocked(rootSheet(state), fx);
  const bool enabled = params.value("enabled").toBool();
  FxDag* graph       = rootSheet(state)->getFxDag();
  if (enabled && automationFxDependsOn(fx, graph->getXsheetFx(), graph))
    throw Error("GRAPH_CYCLE", "Xsheet terminal link would create a cycle.");
  const Names names(state);
  const auto fields = [&]() { return describe(state, fx, names); };
  if (terminal(state, fx) == enabled) return unchanged(state, params, fields);
  FxGraphChange change(rootSheet(state));
  QJsonObject history = commitBlock(state, label(params, "FX Terminal"), [&]() {
    Routes routes(state);
    const std::list<TFxP> nodes{TFxP(fx)};
    const bool skipped = faultFires("fx-route-noop");
    if (!skipped && enabled)
      TFxCommand::connectNodesToXsheet(nodes, routes.sheet());
    if (!skipped && !enabled)
      TFxCommand::disconnectNodesFromXsheet(nodes, routes.sheet());
    routes.requireApplied(terminal(state, fx) == enabled);
    routes.keep();
    requireOnlyChanges(change, "fx.terminal.set", params,
                       [&](const QJsonObject& e) {
                         return isEntry(e, "terminal", fx) ||
                                (isEntry(e, "node", fx) &&
                                 e.value("aspects") == QJsonArray{"terminal"});
                       });
  });
  return receipt(state, params, history, fields, &change, &names);
}

// --- Create, delete, output choice (LF3) -----------------------------------

// The live inspection limits the created node must stay inside.
void requireRoom(SceneState& state, bool generator) {
  TXsheet* sheet = rootSheet(state);
  if (members(sheet).size() >= 64 ||
      (generator && sheet->getFirstFreeColumnIndex() >= 64))
    throw Error("resource_limit",
                "The live scene is limited to 64 FX nodes and 64 columns.",
                {{"limit", generator ? "root_columns" : "fx_nodes"}});
}

TFx* createdNode(TFx* effect) {
  auto* zerary = dynamic_cast<TZeraryFx*>(effect);
  return zerary && zerary->getColumnFx() ? zerary->getColumnFx() : effect;
}

// W6L-1: a generator column the editor's paste would put in the place of an
// empty column (its first free column), placed one slot on as fx.create
// places it (automationGeneratorColumnIndex). The steps are the paste's
// (UndoPasteFxs, FxCommandUndo::insertColumn: shown, not terminal) at that
// slot; undo removes it, and a slot inside the sheet becomes a hole again.
class LiveGeneratorUndo final : public LiveUndo {
public:
  LiveGeneratorUndo(TXsheet* sheet, TXshColumn* column, int index,
                    std::shared_ptr<void> lease)
      : LiveUndo("fx", "Create FX", std::move(lease))
      , m_sheet(sheet)
      , m_column(column)
      , m_index(index)
      , m_hole(index < sheet->getColumnCount()) {}
  void place() const {
    TFx* fx = m_column->getFx();
    fx->getAttributes()->setIsOpened(
        m_sheet->getFxDag()->getDagGridDimension() == 0);
    if (auto* wrapper = dynamic_cast<TZeraryColumnFx*>(fx))
      wrapper->getZeraryFx()->getAttributes()->passiveCacheDataIdx() = -1;
    m_sheet->removeColumn(m_index);
    m_sheet->insertColumn(m_index, m_column.getPointer());
    m_sheet->getFxDag()->removeFromXsheet(fx);
    m_sheet->updateFrameCount();
  }
  void undo() const override {
    m_sheet->removeColumn(m_index);
    if (m_hole) m_sheet->insertColumn(m_index);
    m_sheet->updateFrameCount();
    notifyXsheet();
  }
  void redo() const override {
    place();
    notifyXsheet();
  }
  int getSize() const override { return static_cast<int>(sizeof(*this)); }
  int getHistoryType() override { return HistoryType::Schematic; }

private:
  TXsheet* m_sheet;
  TXshColumnP m_column;
  int m_index;
  bool m_hole;
};

// The scene's grammar on every curve of a parameter (setParamsToCurrentScene).
void assignGrammar(TParam* param, TXsheet* sheet) {
  if (auto* curve = dynamic_cast<TDoubleParam*>(param))
    sheet->getStageObjectTree()->setGrammar(curve);
  else if (auto* group = dynamic_cast<TParamSet*>(param))
    for (int index = 0; index < group->getParamCount(); ++index)
      assignGrammar(group->getParam(index).getPointer(), sheet);
}

// The paste's initialization of a generator (UndoPasteFxs::initialize,
// initializeFx): its column of `frames` rows, a unique id (and the default
// name unless one was given), the scene's grammar, no schematic position.
TXshColumnP generatorColumn(TXsheet* sheet, TFx* effect, int frames) {
  TXshZeraryFxColumnP column = new TXshZeraryFxColumn(frames);
  column->getZeraryColumnFx()->setZeraryFx(effect);
  if (effect->getName() != L"" && effect->getName() == effect->getFxId())
    effect->setName(L"");
  sheet->getFxDag()->assignUniqueId(effect);
  for (int index = 0; index < effect->getParams()->getParamCount(); ++index)
    assignGrammar(effect->getParams()->getParam(index), sheet);
  column->getZeraryColumnFx()->getAttributes()->setDagNodePos(TConst::nowhere);
  return TXshColumnP(column.getPointer());
}

// fx.create through pasteFxs (D-LF-5): an explicit generator column size,
// off the Xsheet, no current FX change. A generator goes to fx.create's slot
// (W6L-1): the paste's first free column, or one slot on through
// LiveGeneratorUndo when an empty column holds that one.
QJsonObject createFx(SceneState& state, const QJsonObject& params) {
  admit(state, params);
  const QString type = requiredString(params, "type");
  if (type == "output")
    throw Error("unsupported_target",
                "Output nodes are not created live: the editor's command "
                "makes each new output current.",
                {{"reason", "output_creation_not_live"}});
  const int frames     = integerParam(params, "frame_count", 1, 10000, 1);
  TFxP effect          = makeAutomationEffect(type);
  requireLiveType(effect.getPointer());
  const bool generator = dynamic_cast<TZeraryFx*>(effect.getPointer());
  requireRoom(state, generator);
  if (params.contains("name"))
    effect->setName(automationFxName(params).toStdWString());
  const Names names(state);
  TXsheet* sheet = rootSheet(state);
  // fx.create's slot (W6L-1); the editor's paste takes the first free
  // column, the same slot unless an empty column holds that one.
  const int column  = automationGeneratorColumnIndex(*sheet);
  const bool pasted = !generator || column == sheet->getFirstFreeColumnIndex();
  // The generator takes the slot at `column`: an expression naming that
  // slot is refused as the detached fx.create refuses it (AM-LC-2-2).
  if (generator)
    requireNoLiveExpressionRewrite(
        state, [column](int index) { return index == column ? -1 : index; },
        sheet->getStageObjectTree()->getStageObject(
            TStageObjectId::ColumnId(column), false));
  FxGraphChange change(sheet);
  QJsonObject context;
  const auto verify = [&]() {
    TFx* node = createdNode(effect.getPointer());
    if (generator && sheet->getColumn(column)->getFx() != node)
      throw Error("native_error",
                  "The generator column is not at fx.create's slot.");
    requireOnlyChanges(change, "fx.create", params, [&](const QJsonObject& e) {
      return isEntry(e, "node", node) && e.value("change") == "created";
    });
  };
  QJsonObject history;
  if (pasted)
    history = commitBlock(state, label(params, "Create FX"), [&]() {
      Routes routes(state);
      if (!faultFires("fx-route-noop"))
        context = withPersonFx(state, [&](TFxHandle* person) {
          TFxCommand::pasteFxs({effect}, {{effect.getPointer(), frames}}, {},
                               TConst::nowhere, routes.sheet(), person);
          return ContextRemap{};
        });
      routes.requireApplied(
          members(sheet).count(createdNode(effect.getPointer())) > 0);
      routes.keep();
      verify();
    });
  else
    history = commitUndo(state, label(params, "Create FX"), [&]() {
      auto undo = std::make_unique<LiveGeneratorUndo>(
          sheet,
          generatorColumn(sheet, effect.getPointer(), frames).getPointer(),
          column, sceneLease(state));
      undo->place();
      changeOrRestore(state, *undo, verify);
      return std::unique_ptr<LiveUndo>(std::move(undo));
    });
  if (!pasted) notifyXsheet();
  const auto fields   = [&]() {
    QJsonObject result =
        describe(state, createdNode(effect.getPointer()), names);
    result["context_reset"] = context;
    return result;
  };
  return receipt(state, params, history, fields, &change, &names);
}

std::list<TFxCommand::Link> inputLinks(TFx* fx) {
  std::list<TFxCommand::Link> links;
  TFx* owner = automationParameterFx(fx);
  for (int index = 0; index < owner->getInputPortCount(); ++index)
    if (TFx* source = owner->getInputPort(index)->getFx())
      links.push_back(TFxCommand::Link(source, fx, index));
  return links;
}

// What fx.delete changes: the node, its edges in and out, its terminal link
// and a generator's column; nothing else.
bool deletionEntry(const QJsonObject& entry, TFx* fx,
                   const std::set<QString>& consumers) {
  const QString kind = entry.value("kind").toString();
  if (kind == "edge")
    return entry.value("fx_id") == pointerName(fx) ||
           consumers.count(entry.value("fx_id").toString());
  if (kind == "node" || kind == "terminal")
    return entry.value("fx_id") == pointerName(fx);
  return kind == "linked_group" || kind == "group";
}

std::set<QString> consumersOf(TFx* fx) {
  std::set<QString> result;
  for (int index = 0; index < fx->getOutputConnectionCount(); ++index)
    if (TFx* owner = fx->getOutputConnection(index)->getOwnerFx())
      result.insert(pointerName(createdNode(owner)));
  return result;
}

// fx.delete: delete the input links, then the effect, so the editor's
// detachFxs bridges nothing (D-LF-3).
QJsonObject deleteFx(SceneState& state, const QJsonObject& params) {
  admit(state, params);
  TFxP fx = memberFx(state, params, "fx_id");
  automationRequireFxDeletable(rootSheet(state), fx.getPointer());
  // A generator's column goes with it and later columns move down.
  if (auto* generator = dynamic_cast<TZeraryColumnFx*>(fx.getPointer()))
    requireNoLiveExpressionRewrite(
        state, columnRemovalRenumbering(generator->getColumnIndex()),
        rootSheet(state)->getStageObjectTree()->getStageObject(
            TStageObjectId::ColumnId(generator->getColumnIndex()), false));
  if (rootSheet(state)->getFxDag()->getCurrentOutputFx() == fx.getPointer())
    throw Error("unsupported_target",
                "The current output is not deleted live: undoing its deletion "
                "does not make it current again.",
                {{"reason", "current_output"}});
  const Names names(state);
  const auto links     = inputLinks(fx.getPointer());
  const auto consumers = consumersOf(fx.getPointer());
  FxGraphChange change(rootSheet(state));
  QJsonObject context;
  QJsonObject history = commitBlock(state, label(params, "Delete FX"), [&]() {
    Routes routes(state);
    context = withPersonFx(state, [&](TFxHandle* person) {
      if (!links.empty()) {
        TFxCommand::deleteSelection({}, links, {}, routes.sheet(), person);
        routes.betweenRoutes();
      }
      if (!faultFires("fx-route-noop"))
        TFxCommand::deleteSelection({fx}, {}, {}, routes.sheet(), person);
      ContextRemap remap;
      remap.effects[fx.getPointer()] = nullptr;
      return remap;
    });
    routes.requireApplied(!members(rootSheet(state)).count(fx.getPointer()));
    routes.keep();
    requireOnlyChanges(change, "fx.delete", params, [&](const QJsonObject& e) {
      return deletionEntry(e, fx.getPointer(), consumers);
    });
  });
  const auto fields   = [&]() {
    return QJsonObject{{"deleted_fx_id", params.value("fx_id")},
                       {"context_reset", context}};
  };
  return receipt(state, params, history, fields, &change, &names);
}

// R-U2 (a), D-LF-10: the editor's makeOutputFxCurrent has no undo; this one
// makes the same call and notification and restores the previous output.
class LiveOutputUndo final : public LiveUndo {
public:
  LiveOutputUndo(TXsheet* sheet, TOutputFx* before, TOutputFx* after,
                 std::shared_ptr<void> lease)
      : LiveUndo("fx", "FX Output", std::move(lease))
      , m_sheet(sheet)
      , m_before(before)
      , m_after(after) {}
  void apply(const TFxP& output) const {
    m_sheet->getFxDag()->setCurrentOutputFx(
        static_cast<TOutputFx*>(output.getPointer()));
    notifyXsheet();
  }
  void undo() const override { apply(m_before); }
  void redo() const override { apply(m_after); }
  int getSize() const override { return static_cast<int>(sizeof(*this)); }
  int getHistoryType() override { return HistoryType::Schematic; }

private:
  TXsheet* m_sheet;
  TFxP m_before, m_after;
};

QJsonObject selectOutput(SceneState& state, const QJsonObject& params) {
  admit(state, params);
  TFx* fx      = memberFx(state, params, "fx_id");
  auto* output = dynamic_cast<TOutputFx*>(fx);
  if (!output)
    throw Error("INVALID_OUTPUT",
                "Selected effect is not a scene output node.");
  FxDag* graph = rootSheet(state)->getFxDag();
  const Names names(state);
  QJsonObject context;
  const auto fields = [&]() {
    return QJsonObject{{"current_output_fx_id", names(output)},
                       {"context_reset", context}};
  };
  if (graph->getCurrentOutputFx() == output)
    return unchanged(state, params, fields);
  TOutputFx* previous = graph->getCurrentOutputFx();
  FxGraphChange change(rootSheet(state));
  QJsonObject history = commitUndo(state, label(params, "FX Output"), [&]() {
    auto undo = std::make_unique<LiveOutputUndo>(rootSheet(state), previous,
                                                 output, sceneLease(state));
    changeOrRestore(state, *undo, [&]() {
      context = withPersonFx(state, [&](TFxHandle*) {
        graph->setCurrentOutputFx(output);
        return ContextRemap{};
      });
      if (graph->getCurrentOutputFx() != output)
        throw Error("native_error",
                    "Native output selection did not take effect.");
      requireOnlyChanges(change, "fx.output.select", params,
                         [](const QJsonObject& e) {
                           return e.value("kind") == "current_output";
                         });
    });
    return std::unique_ptr<LiveUndo>(std::move(undo));
  });
  notifyXsheet();
  return receipt(state, params, history, fields, &change, &names);
}

// --- Unlink (LF4) ----------------------------------------------------------

QJsonValue groupOf(SceneState& state, TFx* fx,
                   const std::function<QString(TFx*)>& name) {
  const QJsonValue id = linkedGroupId(state, fx, name);
  if (id.isNull()) return id;
  return QJsonObject{{"group_id", id},
                     {"fx_ids", affectedIds(state, fx, name)}};
}

// fx.link.remove through the editor's unlinkFx.
QJsonObject removeLink(SceneState& state, const QJsonObject& params) {
  admit(state, params);
  TFx* fx     = memberFx(state, params, "fx_id");
  TFx* native = automationParameterFx(fx);
  const Names names(state);
  const std::function<QString(TFx*)> name = names;
  if (native->getLinkedFx() == native)
    return unchanged(state, params, [&]() {
      return QJsonObject{{"fx_id", name(fx)},
                         {"group_before", QJsonValue()},
                         {"remaining_group", QJsonValue()}};
    });
  automationRequireColumnUnlocked(rootSheet(state), fx);
  if (dynamic_cast<TZeraryColumnFx*>(fx))
    throw Error("unsupported_target",
                "A generator is not unlinked live: the editor's undo of its "
                "unlink does not link it again.",
                {{"reason", "generator_unlink_undo"}});
  const QJsonValue before = groupOf(state, fx, name);
  const auto ring         = automationLinkedNodes(fx);
  TFx* other              = ring.size() > 1 ? ring[1] : nullptr;
  FxGraphChange change(rootSheet(state));
  QJsonObject history = commitBlock(state, label(params, "Unlink FX"), [&]() {
    Routes routes(state);
    if (!faultFires("fx-route-noop"))
      TFxCommand::unlinkFx(fx, routes.fx(), routes.sheet());
    routes.requireApplied(native->getLinkedFx() == native);
    routes.keep();
    requireOnlyChanges(change, "fx.link.remove", params,
                       [&](const QJsonObject& e) {
                         return e.value("kind") == "linked_group" ||
                                (e.value("kind") == "node" &&
                                 e.value("aspects") == QJsonArray{"link"});
                       });
  });
  const auto fields   = [&]() {
    return QJsonObject{{"fx_id", name(fx)},
                       {"group_before", before},
                       {"remaining_group",
                        other ? groupOf(state, other, name) : QJsonValue()}};
  };
  return receipt(state, params, history, fields, &change, &names);
}

using Tool = QJsonObject (*)(SceneState&, const QJsonObject&);

const std::map<QString, Tool>& tools() {
  static const std::map<QString, Tool> result{
      {"live.fx.parameter.set",
       [](SceneState& state, const QJsonObject& params) {
         return setParameter(state, params, false);
       }},
      {"live.fx.parameter.set_key",
       [](SceneState& state, const QJsonObject& params) {
         return setParameter(state, params, true);
       }},
      {"live.fx.connect", connectFx},
      {"live.fx.disconnect", disconnectFx},
      {"live.fx.terminal.set", setTerminal},
      {"live.fx.create", createFx},
      {"live.fx.delete", deleteFx},
      {"live.fx.output.select", selectOutput},
      {"live.fx.link.remove", removeLink}};
  return result;
}

}  // namespace

QJsonObject runFxTool(SceneState& state, const QString& method,
                      const QJsonObject& params) {
  const auto found = tools().find(method);
  if (found == tools().end())
    throw Error("invalid_params", "The live FX write is not in the catalog.");
  QJsonObject call = params;
  call.insert("method", method);
  return found->second(state, call);
}

bool fxTypeAdmitted(TFx* native) {
  return native && isAutomationFxTypeSupported(
                       QString::fromStdString(native->getFxType()));
}

QJsonObject fxSnapshotFields(SceneState& state, TFx* fx) {
  QJsonArray groups;
  TFx* owner = automationParameterFx(fx);
  for (int group = 0; group < owner->dynamicPortGroupsCount(); ++group) {
    const TFxPortDG* ports = owner->dynamicPortGroup(group);
    QJsonArray names;
    for (int index = 0; index < owner->getInputPortCount(); ++index)
      if (owner->getInputPort(index)->getGroupIndex() == group)
        names.append(QString::fromStdString(owner->getInputPortName(index)));
    groups.append(
        QJsonObject{{"prefix", QString::fromStdString(ports->portsPrefix())},
                    {"min_ports", ports->minPortsCount()},
                    {"port_names", names}});
  }
  const std::function<QString(TFx*)> name = [&state](TFx* member) {
    return fxHandle(state, member);
  };
  return {{"linked_group_id", linkedGroupId(state, fx, name)},
          {"port_groups", groups}};
}

TFx* fxLinkedGroupFirst(SceneState& state, TFx* fx) {
  const auto ring = automationFxRingInSheetOrder(rootSheet(state), fx);
  return ring.empty() ? nullptr : ring.front();
}

// A schematic node or link drag is the scene's mouse grabber; a press held
// in FX Settings or the function spreadsheet is heldPanelPress(). A function
// curve drag holds an open undo block, which the core refuses as
// native_history.
void requireFxNotBusy() {
  QStringList reasons;
  const QString press = heldPanelPress();
  if (!press.isEmpty()) reasons.append(press);
  for (QWidget* widget : QApplication::allWidgets())
    if (schematicDrag(widget)) {
      reasons.append("fx_schematic_drag");
      break;
    }
  if (reasons.isEmpty()) return;
  reasons.sort();
  throw Error("gui_busy",
              "The person is dragging in the FX Schematic, FX Settings or "
              "the function spreadsheet. Reinspect after the gesture ends.",
              {{"reasons", QJsonArray::fromStringList(reasons)}});
}

TFx* liveGraphFx(SceneState& state, const QJsonObject& params,
                 const char* field) {
  return memberFx(state, params, field);
}

std::set<TFx*> liveGraphMembers(TXsheet* sheet) { return members(sheet); }

void requireLinkedRingInGraph(SceneState& state, TFx* fx) {
  requireRingInGraph(state, fx);
}

void addLiveFxAffected(SceneState& state, TFx* fx, QJsonObject& result) {
  const std::function<QString(TFx*)> name = [&state](TFx* member) {
    return fxHandle(state, member);
  };
  result["fx_id"]           = name(fx);
  result["affected_fx_ids"] = affectedIds(state, fx, name);
  result["linked_group_id"] = linkedGroupId(state, fx, name);
}

QJsonObject truncatedGraphDelta(const QJsonObject& delta, int budget) {
  return truncated(delta, budget);
}

#ifdef BUILD_UI_PORT_TESTS
void setLiveFxFault(const QString& fault) { liveFxFault = fault; }
#endif

}  // namespace Live
}  // namespace GroundzeroAutomation
