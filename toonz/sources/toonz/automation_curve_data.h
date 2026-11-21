#pragma once

// File curves (contract w6-structure E3, §4.2): the strict format a
// curve_data.import source must have and the canonical private copy the
// worker writes, which the native file-curve reader
// (TDoubleParamFileData::read) reads back value for value (probe P-13).

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <vector>

class ToonzScene;

namespace GroundzeroAutomation {

constexpr qint64 MaxCurveDataBytes     = 4 * 1024 * 1024;
constexpr int MaxCurveDataRows         = 100000;
constexpr int MaxCurveDataFields       = 64;
constexpr int MaxCurveDataFraction     = 12;
constexpr double MaxCurveDataMagnitude = 1e6;
constexpr int MaxCurveDatasets         = 64;
constexpr qint64 MaxCurveDataCells     = 1000000;
constexpr int MaxCurveDataWindow       = 4096;
constexpr int MaxCurveDataUsers        = 1024;

// A parsed source: `rows` data rows of `fields` values each, row-major. Each
// value keeps its decimal text in canonical spelling (no leading zeros, no
// trailing fractional zeros, no "-0") beside the double it parses to.
struct CurveTable final {
  int fields = 0;
  int rows   = 0;
  std::vector<QByteArray> texts;
  std::vector<double> values;

  double value(int row, int field) const {
    return values[size_t(row) * size_t(fields) + size_t(field)];
  }
};

// Parses a delimited numeric source: UTF-8 or ASCII text of at most 4 MiB,
// lines ended by LF or CRLF, `headerRows` (0 or 1) first lines skipped, `#`
// comment lines and empty lines skipped, every other line a data row of the
// same 1..64 fields split by `separator` (',', ';' or '\t'), each field a
// number -?digits[.digits] with at most 12 fractional digits and magnitude at
// most 1e6, at most 100,000 rows.
//
// Throws:
//   Error: parse_error with details reason, row and column (1-based, the
//   line and the byte in it; 0 when the whole source is meant).
CurveTable parseCurveData(const QByteArray& source, char separator,
                          int headerRows);

// The canonical private copy: one data row per line, values in canonical
// spelling separated by ',', each line ended by LF, no header and no
// comments. A line is at most 64 * 20 + 63 = 1,343 bytes, inside the native
// reader's 2,047-byte line buffer.
QByteArray canonicalCurveData(const CurveTable& table);

// Lower-case hexadecimal SHA-256 of `bytes`.
QString curveDataSha256(const QByteArray& bytes);

class Context;
struct Document;

// One curve_data.import asset of a document: its immutable canonical copy
// (content-addressed, `<sha256>.csv`) and the provenance of its source.
struct CurveDataset final {
  QString id;
  QString name;
  QString sha256;
  // Absolute path of the canonical copy the document's file keys name.
  QString path;
  int rows   = 0;
  int fields = 0;
  QJsonArray fieldRanges;
  QJsonObject provenance;
};

// A document's curve data assets in import order. Handles are issued at
// import and at reopen.
struct CurveDataRegistry final {
  std::vector<CurveDataset> datasets;

  const CurveDataset* byId(const QString& id) const {
    for (const CurveDataset& dataset : datasets)
      if (dataset.id == id) return &dataset;
    return nullptr;
  }
  const CurveDataset* byPath(const QString& path) const {
    for (const CurveDataset& dataset : datasets)
      if (dataset.path == path) return &dataset;
    return nullptr;
  }
};

// The canonical copies this worker wrote or verified, by absolute path: the
// only files a document's file key may name. Returns 0 for any other path.
int verifiedCurveCopyFields(const QString& path);

// Reads every file key of every sheet of `scene` once, on the calling
// thread, so render threads only read the native key's filled table.
void preReadAutomationFileCurves(ToonzScene& scene);

// The manifest entries of a document's datasets (name, sha256, rows,
// fields, field_ranges, provenance); empty when it has none.
QJsonArray automationCurveManifest(const Document& document);

// Copies the canonical copy of every manifest entry to
// `directory/assets/curves/<sha256>.csv`.
//
// Throws:
//   Error: package_write_failed when a file key names a copy no entry lists
//   or a copy cannot be read or written.
void writeAutomationCurves(ToonzScene& scene, const QJsonArray& entries,
                           const QString& directory);

// While alive, every file key of the scene names
// `$scenefolder/assets/curves/<sha256>.csv`, its package's copy. The native
// reader does not decode `$scenefolder`: only a worker's copy-in reopen,
// which rebases the keys, reads it (amendment AM-E3-2).
class AutomationCurvePaths final {
public:
  explicit AutomationCurvePaths(ToonzScene& scene);
  ~AutomationCurvePaths();
  AutomationCurvePaths(const AutomationCurvePaths&)            = delete;
  AutomationCurvePaths& operator=(const AutomationCurvePaths&) = delete;

private:
  ToonzScene& m_scene;
  std::vector<QString> m_paths;
};

// Verifies the package's canonical copies against the manifest's `curves`
// and rebases every file key of a reopened scene from
// `$scenefolder/assets/curves/<sha256>.csv` onto the copy in `directory`.
//
// Throws:
//   Error: invalid_package when a copy or a file key differs.
void reopenAutomationCurves(ToonzScene& scene, const QJsonObject& manifest,
                            const QString& directory);

// Issues handles for a reopened document's datasets from the manifest.
void adoptAutomationCurves(Document& document, const QJsonObject& manifest,
                           const QString& directory);

QJsonArray curveDataOperations();
QJsonValue executeCurveData(Context& context, const QString& method,
                            const QJsonObject& params);

}  // namespace GroundzeroAutomation
