#pragma once

// File curves (contract w6-structure E3, §4.2): the strict format a
// curve_data.import source must have and the canonical private copy the
// worker writes, which the native file-curve reader
// (TDoubleParamFileData::read) reads back value for value (probe P-13).

#include <QByteArray>
#include <QString>

#include <vector>

namespace GroundzeroAutomation {

constexpr qint64 MaxCurveDataBytes     = 4 * 1024 * 1024;
constexpr int MaxCurveDataRows         = 100000;
constexpr int MaxCurveDataFields       = 64;
constexpr int MaxCurveDataFraction     = 12;
constexpr double MaxCurveDataMagnitude = 1e6;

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

}  // namespace GroundzeroAutomation
