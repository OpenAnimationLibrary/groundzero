#pragma once

// What a render reports when a SeExpr effect fails a frame (contract
// w8-procedures section 3): the job ends as expression_failed with the effect,
// the channel and the cause, read from the failure's tag (TSeExprFailure), never
// from the native message text.

#include <QJsonObject>
#include <QMap>
#include <QString>

class TFx;

namespace GroundzeroAutomation {

struct Document;

// The handles of a document's SeExpr effects by their native effect ids, taken
// when a render is submitted: the render's own copy of the scene keeps the ids,
// not the handles.
QMap<QString, QString> automationProcedureFxIds(Document& document);

// The details of expression_failed for a frame failure message, or an empty
// object when the message is not a SeExpr failure of a kind this error names:
// {fx_id, channel, cause, frame, message}. cause is budget, frame_budget,
// nonfinite, sample_radius, compile or unsupported_document; channel is rgb,
// alpha or document. fx_id is the effect's handle, or null when the render
// does not name it unambiguously (several SeExpr effects, none of them the
// one the tag names).
QJsonObject automationExpressionFailure(const QString& message, int frame,
                                        const QMap<QString, QString>& ids);

}  // namespace GroundzeroAutomation
