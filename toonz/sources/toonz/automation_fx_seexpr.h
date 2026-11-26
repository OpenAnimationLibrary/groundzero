#pragma once

// SeExpr procedures (contract w8-procedures, slice S6): the program a
// STD_seexprGeneratorFx or STD_seexprColorFx effect holds is a document the
// worker admits under procedure policy 1 (interpreter only, a pinned function
// registry, bounded sizes, no file or directory string controls) and shows
// whole. fx.seexpr.inspect, fx.seexpr.validate and fx.seexpr.apply are the
// tools; the rest is what the effect type rows, the import and the render
// read about a document.

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <vector>

class TFx;

namespace GroundzeroAutomation {

// The version of procedure policy 1 (TSeExpr::Program::functionPolicyVersion).
constexpr int kAutomationSeExprPolicyVersion = 1;

// Instruction steps a render's frame budget allows for each output pixel and
// each of an effect's two programs (N-SE-1). Probe P-SE-2 sets it; 2000 is
// the contract's value.
constexpr int kAutomationSeExprStepsPerPixel = 2000;

// One thing wrong with a document under the policy. code is the error code an
// apply of the document is refused with: INVALID_DOCUMENT, RESOURCE_LIMIT,
// UNSUPPORTED_DOCUMENT_VERSION or UNAVAILABLE_BACKEND; field is rgb, alpha,
// controls or document; begin and end are UTF-8 byte offsets in the channel's
// source (-1 when the problem has no position), line and column 1-based
// (0 when unknown).
struct SeExprProblem final {
  QString code;
  QString field;
  QString message;
  int begin  = -1;
  int end    = -1;
  int line   = 0;
  int column = 0;
};

// The function registry the worker holds against the one policy 1 pins:
// SHA-256 of the sorted "name/min/max" lines of the live builtins, animCurve,
// sample_rgb and sample_alpha (min and max the fewest and most arguments, -1
// for any number), computed once. The pin lists the 99 builtins of the
// contract with their arities, so a function that changes its arity under the
// same name is a changed registry too.
bool automationSeExprRegistryPinned();
QString automationSeExprRegistrySha256();
// Throws UNAVAILABLE_BACKEND (details.cause registry_changed, with the lines
// added and removed) unless the registry is the pinned one.
void automationRequireSeExprRegistry();
#ifdef BUILD_UI_PORT_TESTS
// The same check against the registry as it would be with testFunction
// defined, "name" or "name/min/max" (empty: the live registry as it is).
void automationRequireSeExprRegistryWith(const QString& testFunction);
#endif

// What is wrong with a document's text under the policy, without running it
// (size, JSON, version, engine, backend, bounds, string controls naming a file
// or directory); empty when nothing is.
std::vector<SeExprProblem> automationSeExprDocumentProblems(
    const QString& text);
// The same checks, then the effect's own compile of both channels and its
// control rules. native is a SeExpr effect (TFxSeExprSource).
std::vector<SeExprProblem> automationSeExprPolicyProblems(TFx* native,
                                                          const QString& text);
// Whether the text is a document of a version, engine or function policy this
// worker cannot run (UNSUPPORTED_DOCUMENT_VERSION). The effect keeps such a
// program as written, shown as not evaluable, render preflight refuses it and
// applying a program policy 1 runs repairs it (FXR-14 #5).
bool automationSeExprIsFutureDocument(const QString& text);
// The problems as the diagnostics of the tool results, at most 64.
QJsonArray automationSeExprDiagnostics(
    const std::vector<SeExprProblem>& problems);

// The program text an effect stores, and its SHA-256 (lowercase hex of the
// UTF-8 bytes).
QString automationSeExprText(TFx* native);
QString automationSeExprSha256(const QString& text);

// The fields a render's fx_provenance row adds for a SeExpr effect:
// document_sha256 and function_policy. Empty for any other effect.
QJsonObject automationProcedureProvenance(TFx* effect);

// Whether a node is a SeExpr effect of a type the profile admits (a generator
// column counts by its effect).
bool automationIsProcedure(TFx* node);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationFxSeExprTests(Context& context);
#endif

QJsonArray seExprOperations();
QJsonValue executeSeExpr(Context& context, const QString& method,
                         const QJsonObject& params);

}  // namespace GroundzeroAutomation
