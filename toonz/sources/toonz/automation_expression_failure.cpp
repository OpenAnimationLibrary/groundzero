#include "automation_expression_failure.h"

#include "automation.h"
#include "automation_fx_seexpr.h"

#include "tfx.h"
#include "tseexpr.h"
#include "tseexprfx.h"
#include "toonz/fxdag.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/txsheet.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshzeraryfxcolumn.h"

#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace {

constexpr int kMaxMessage = 512;

// The nodes of the top sheet's graph that can hold a SeExpr effect: its
// internal effects and its generator columns.
std::vector<TFx*> procedureNodes(TXsheet* sheet) {
  std::set<TFx*> nodes;
  sheet->getFxDag()->getInternalFxs()->getFxs(nodes);
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (TXshColumn* column = sheet->getColumn(index))
      if (column->getZeraryFxColumn()) nodes.insert(column->getFx());
  return {nodes.begin(), nodes.end()};
}

TFx* nativeOf(TFx* node) {
  if (auto* wrapper = dynamic_cast<TZeraryColumnFx*>(node))
    return wrapper->getZeraryFx();
  return node;
}

// The cause a kind is reported as; null for a kind that is not an expression
// failure (a cancel, a host failure).
const char* causeOf(TSeExpr::ErrorKind kind) {
  switch (kind) {
  case TSeExpr::ErrorKind::Compile:
  case TSeExpr::ErrorKind::InstructionBudget:
  case TSeExpr::ErrorKind::FrameBudget:
  case TSeExpr::ErrorKind::Nonfinite:
  case TSeExpr::ErrorKind::SampleRadius:
  case TSeExpr::ErrorKind::UnsupportedDocument:
    return TSeExpr::errorKindName(kind);
  case TSeExpr::ErrorKind::None:
  case TSeExpr::ErrorKind::Cancelled:
  case TSeExpr::ErrorKind::Other:
    return nullptr;
  }
  return nullptr;
}

}  // namespace

QMap<QString, QString> automationProcedureFxIds(Document& document) {
  QMap<QString, QString> ids;
  for (TFx* node : procedureNodes(document.scene->getXsheet()))
    if (automationIsProcedure(node))
      ids.insert(QString::fromStdWString(nativeOf(node)->getFxId()),
                 document.idForFx(node));
  return ids;
}

QJsonObject automationExpressionFailure(const QString& message, int frame,
                                        const QMap<QString, QString>& ids) {
  TSeExprFailure::Tag tag;
  if (!TSeExprFailure::parse(message.toStdString(), tag)) return {};
  const char* cause = causeOf(tag.kind);
  if (!cause) return {};
  QJsonValue fxId;
  const auto named = ids.constFind(QString::fromStdString(tag.fxId));
  if (named != ids.constEnd())
    fxId = named.value();
  else if (ids.size() == 1)
    fxId = ids.first();
  return {{"fx_id", fxId},
          {"channel", QString::fromStdString(tag.channel).toLower()},
          {"cause", cause},
          {"frame", frame},
          {"message", QString::fromStdString(tag.message).left(kMaxMessage)}};
}

}  // namespace GroundzeroAutomation
