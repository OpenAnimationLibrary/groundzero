#include "automation_curve_data.h"

#include "automation.h"

#include <QCryptographicHash>
#include <QJsonObject>

#include <cmath>
#include <string>

namespace GroundzeroAutomation {
namespace {

[[noreturn]] void malformed(const QString& reason, const QString& message,
                            int row, int column) {
  throw Error("parse_error", message,
              {{"reason", reason}, {"row", row}, {"column", column}});
}

// Length of the UTF-8 sequence starting at `text[at]`, or 0 when it is not
// a well-formed one (overlong forms, surrogates and values past U+10FFFF
// included).
int utf8Length(const QByteArray& text, int at) {
  const auto byte = [&](int index) {
    return index < text.size() ? static_cast<unsigned char>(text[index]) : 0u;
  };
  const unsigned lead = byte(at);
  if (lead < 0x80) return 1;
  int length       = 0;
  unsigned minimum = 0, code = 0;
  if ((lead & 0xE0) == 0xC0)
    length = 2, minimum = 0x80, code = lead & 0x1F;
  else if ((lead & 0xF0) == 0xE0)
    length = 3, minimum = 0x800, code = lead & 0x0F;
  else if ((lead & 0xF8) == 0xF0)
    length = 4, minimum = 0x10000, code = lead & 0x07;
  else
    return 0;
  for (int index = 1; index < length; ++index) {
    if ((byte(at + index) & 0xC0) != 0x80) return 0;
    code = (code << 6) | (byte(at + index) & 0x3F);
  }
  if (code < minimum || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
    return 0;
  return length;
}

void requireText(const QByteArray& line, int row) {
  for (int at = 0; at < line.size();) {
    const int length = utf8Length(line, at);
    if (length == 0 ||
        (length == 1 && static_cast<unsigned char>(line[at]) < 0x20 &&
         line[at] != '\t'))
      malformed("encoding", "The source is not UTF-8 or ASCII text.", row,
                at + 1);
    at += length;
  }
}

// Canonical spelling of a checked number: no leading zeros in the integer
// part, no trailing zeros in the fraction, "0" for any zero.
QByteArray canonical(const QByteArray& field) {
  const bool negative = field.startsWith('-');
  QByteArray digits   = negative ? field.mid(1) : field;
  QByteArray fraction;
  const int point = digits.indexOf('.');
  if (point >= 0) {
    fraction = digits.mid(point + 1);
    digits   = digits.left(point);
  }
  while (digits.size() > 1 && digits.startsWith('0')) digits.remove(0, 1);
  while (fraction.endsWith('0')) fraction.chop(1);
  QByteArray text = digits;
  if (!fraction.isEmpty()) text += '.' + fraction;
  if (negative && text != "0") text.prepend('-');
  return text;
}

QByteArray number(const QByteArray& field, int row, int column) {
  int at            = field.startsWith('-') ? 1 : 0;
  const int integer = at;
  while (at < field.size() && field[at] >= '0' && field[at] <= '9') ++at;
  if (at == integer)
    malformed(field.isEmpty() ? "empty_field" : "number",
              "A field is not a number -digits[.digits].", row, column);
  if (at < field.size() && field[at] == '.') {
    const int fraction = ++at;
    while (at < field.size() && field[at] >= '0' && field[at] <= '9') ++at;
    if (at == fraction)
      malformed("number", "A field is not a number -digits[.digits].", row,
                column);
    if (at - fraction > MaxCurveDataFraction)
      malformed("fraction_digits",
                "A number has more than 12 fractional digits.", row, column);
  }
  if (at != field.size())
    malformed("number", "A field is not a number -digits[.digits].", row,
              column);
  return canonical(field);
}

}  // namespace

CurveTable parseCurveData(const QByteArray& source, char separator,
                          int headerRows) {
  if (source.size() > MaxCurveDataBytes)
    malformed("too_large", "Curve data sources are limited to 4 MiB.", 0, 0);
  if (separator != ',' && separator != ';' && separator != '\t')
    throw Error("invalid_params", "The separator is ',', ';' or a tab.");
  CurveTable table;
  int line = 0;
  for (int start = 0; start < source.size();) {
    int end = source.indexOf('\n', start);
    if (end < 0) end = source.size();
    QByteArray text = source.mid(start, end - start);
    start           = end + 1;
    ++line;
    if (text.endsWith('\r')) text.chop(1);
    requireText(text, line);
    if (line <= headerRows || text.isEmpty() || text.startsWith('#')) continue;
    if (table.rows == MaxCurveDataRows)
      malformed("too_many_rows", "Curve data is limited to 100,000 rows.", line,
                0);
    const QList<QByteArray> fields = text.split(separator);
    if (fields.size() > MaxCurveDataFields)
      malformed("too_many_fields", "A row has more than 64 fields.", line, 0);
    if (table.rows > 0 && fields.size() != table.fields)
      malformed("field_count", "A row has a different number of fields.", line,
                0);
    table.fields = fields.size();
    int column   = 1;
    for (const QByteArray& field : fields) {
      QByteArray spelled = number(field, line, column);
      const double value = spelled.toDouble();
      if (std::fabs(value) > MaxCurveDataMagnitude)
        malformed("out_of_range", "A value's magnitude is above 1e6.", line,
                  column);
      table.texts.push_back(std::move(spelled));
      table.values.push_back(value);
      column += field.size() + 1;
    }
    ++table.rows;
  }
  if (table.rows == 0)
    malformed("no_rows", "The source holds no data row.", line, 0);
  return table;
}

QByteArray canonicalCurveData(const CurveTable& table) {
  QByteArray bytes;
  for (int row = 0; row < table.rows; ++row) {
    for (int field = 0; field < table.fields; ++field) {
      if (field > 0) bytes += ',';
      bytes += table.texts[size_t(row) * size_t(table.fields) + size_t(field)];
    }
    bytes += '\n';
  }
  return bytes;
}

QString curveDataSha256(const QByteArray& bytes) {
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

}  // namespace GroundzeroAutomation
