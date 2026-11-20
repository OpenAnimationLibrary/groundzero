#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <optional>

class QFile;
class TXshSimpleLevel;

namespace GroundzeroAutomation {

// Bounds of the conversion lane (contract conversion-production, limits).
constexpr int ConversionDrawingsPerJob       = 256;
constexpr int ConversionDefaultDeadlineMs    = 300000;
constexpr int ConversionMaxDeadlineMs        = 600000;
constexpr qint64 ConversionHelperMemoryBytes = 2147483648LL;
constexpr qint64 ConversionHelperOutputBytes = 8388608;
constexpr qint64 ConversionJobStorageBytes   = 536870912;
constexpr qint64 ConversionLaneStorageBytes  = 2147483648LL;
constexpr int ConversionResultRowsPerPage    = 256;
constexpr int ConversionMaxVectorFrameNumber = 65535;

// The file names of a conversion job directory, shared by the worker and its
// helpers. The worker writes the request and the input snapshot; the convert
// helper writes the staged output and the worker the list the verify helper
// checks it against.
namespace ConversionFiles {
constexpr const char* Request = "request.json";
// The drawings the convert step staged, which the verify step requires.
constexpr const char* Verify = "verify.json";
constexpr const char* Input  = "input";
constexpr const char* Output = "output";
}  // namespace ConversionFiles

// The conversion toolset: conversion.capabilities, conversion.vectorize,
// conversion.rasterize and conversion.publish.
QJsonArray conversionOperations();
QJsonValue executeConversion(Context& context, const QString& method,
                             const QJsonObject& params);

// Write the drawings of a level (all, or source.drawings) into `folder` as
// a conversion snapshot with the worker's level writer: what a scene host
// does for a read-only source. Returns {format, drawings: [{number, suffix,
// dpi_x, dpi_y, content_digest}]}.
//
// Throws:
//   Error: unsupported_type, missing_drawing, resource_limit (256 drawings).
QJsonObject writeLevelSnapshot(TXshSimpleLevel& level,
                               const QJsonObject& source,
                               const QString& folder);

// artifact.read of a cleanup preview of a retained conversion job, or
// nothing when no conversion job issued the id.
std::optional<QJsonValue> readConversionArtifact(Context& context,
                                                 const QString& artifactId);

// Remove the job directories of conversion jobs whose worker ended without
// removing them (their claim is no longer held).
void sweepAbandonedConversions(Context& context);

// The helper side, run by `--conversion-helper convert|verify` in the job
// directory (the helper's workspace). It reads only that directory, writes
// one JSON line per drawing and a last line with the outcome, and returns the
// process exit code.
int runConversionHelper(Context& context, const QString& role, QFile& output);

// The JSON line a helper writes for a request it cannot run.
QJsonObject conversionHelperRefusal(const QString& code,
                                    const QString& message);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationConversionTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
