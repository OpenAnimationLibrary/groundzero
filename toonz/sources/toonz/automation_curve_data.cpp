#include "automation_curve_data.h"

#include "automation.h"
#include "automation_expression.h"
#include "automation_expression_graph.h"
#include "automation_files.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"
#include "automation_subxsheet.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <deque>
#include <functional>
#include <map>
#include <string>

namespace GroundzeroAutomation {
namespace {

[[noreturn]] void curveMalformed(const QString& reason, const QString& message,
                                 int row, int column) {
  throw Error("parse_error", message,
              {{"reason", reason}, {"row", row}, {"column", column}});
}

// Length of the UTF-8 sequence starting at `text[at]`, or 0 when it is not
// a well-formed one (overlong forms, surrogates and values past U+10FFFF
// included).
int curveUtf8Length(const QByteArray& text, int at) {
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

void requireCurveText(const QByteArray& line, int row) {
  for (int at = 0; at < line.size();) {
    const int length = curveUtf8Length(line, at);
    if (length == 0 ||
        (length == 1 && static_cast<unsigned char>(line[at]) < 0x20 &&
         line[at] != '\t'))
      curveMalformed("encoding", "The source is not UTF-8 or ASCII text.", row,
                     at + 1);
    at += length;
  }
}

// Canonical spelling of a checked number: no leading zeros in the integer
// part, no trailing zeros in the fraction, "0" for any zero.
QByteArray canonicalDecimal(const QByteArray& field) {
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

QByteArray curveNumber(const QByteArray& field, int row, int column) {
  int at            = field.startsWith('-') ? 1 : 0;
  const int integer = at;
  while (at < field.size() && field[at] >= '0' && field[at] <= '9') ++at;
  if (at == integer)
    curveMalformed(field.isEmpty() ? "empty_field" : "number",
                   "A field is not a number -digits[.digits].", row, column);
  if (at < field.size() && field[at] == '.') {
    const int fraction = ++at;
    while (at < field.size() && field[at] >= '0' && field[at] <= '9') ++at;
    if (at == fraction)
      curveMalformed("number", "A field is not a number -digits[.digits].", row,
                     column);
    if (at - fraction > MaxCurveDataFraction)
      curveMalformed("fraction_digits",
                     "A number has more than 12 fractional digits.", row,
                     column);
  }
  if (at != field.size())
    curveMalformed("number", "A field is not a number -digits[.digits].", row,
                   column);
  return canonicalDecimal(field);
}

}  // namespace

CurveTable parseCurveData(const QByteArray& source, char separator,
                          int headerRows) {
  if (source.size() > MaxCurveDataBytes)
    curveMalformed("too_large", "Curve data sources are limited to 4 MiB.", 0,
                   0);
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
    requireCurveText(text, line);
    if (line <= headerRows || text.isEmpty() || text.startsWith('#')) continue;
    if (table.rows == MaxCurveDataRows)
      curveMalformed("too_many_rows", "Curve data is limited to 100,000 rows.",
                     line, 0);
    const QList<QByteArray> fields = text.split(separator);
    if (fields.size() > MaxCurveDataFields)
      curveMalformed("too_many_fields", "A row has more than 64 fields.", line,
                     0);
    if (table.rows > 0 && fields.size() != table.fields)
      curveMalformed("field_count", "A row has a different number of fields.",
                     line, 0);
    table.fields = fields.size();
    int column   = 1;
    for (const QByteArray& field : fields) {
      QByteArray spelled = curveNumber(field, line, column);
      const double value = spelled.toDouble();
      if (std::fabs(value) > MaxCurveDataMagnitude)
        curveMalformed("out_of_range", "A value's magnitude is above 1e6.",
                       line, column);
      table.texts.push_back(std::move(spelled));
      table.values.push_back(value);
      column += field.size() + 1;
    }
    ++table.rows;
  }
  if (table.rows == 0)
    curveMalformed("no_rows", "The source holds no data row.", line, 0);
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

namespace {

using SceneShared::enumSchema;
using SceneShared::integerSchema;
using SceneShared::nameParam;
using Stage = TStageObject;

// Canonical copies this process wrote or verified: path -> field count.
QHash<QString, int>& verifiedCopies() {
  static QHash<QString, int> copies;
  return copies;
}

void registerCurveCopy(const QString& path, int fields) {
  verifiedCopies().insert(QDir::cleanPath(path), fields);
}

QString curveCopyName(const QString& sha256) { return sha256 + ".csv"; }

QString packageCurvePath(const QString& directory, const QString& sha256) {
  return QDir(directory).filePath("assets/curves/" + curveCopyName(sha256));
}

// What a saved scene file's file key names: the package's own copy, relative
// to the scene folder, so a package names no path of this machine.
QString savedCurvePath(const QString& sha256) {
  return "$scenefolder/assets/curves/" + curveCopyName(sha256);
}

// The SHA-256 a canonical copy's file name carries, or empty.
QString curveCopySha256(const QString& path) {
  const QString name = QFileInfo(path).fileName();
  if (name.size() != 68 || !name.endsWith(".csv")) return QString();
  const QString sha = name.left(64);
  for (const QChar c : sha)
    if (!c.isDigit() && (c < 'a' || c > 'f')) return QString();
  return sha;
}

struct FileKey final {
  TXsheet* sheet;
  TStageObject* object;
  int channel;
  TDoubleParam* curve;
  int index;
};

// Every file key of every sheet of the scene.
void forEachFileKey(ToonzScene& scene,
                    const std::function<void(const FileKey&)>& visit) {
  for (TXsheet* sheet : nestGraph(scene).sheets) {
    TStageObjectTree* tree = sheet->getStageObjectTree();
    for (int at = 0; at < tree->getStageObjectCount(); ++at) {
      TStageObject* object = tree->getStageObject(at);
      for (int channel = 0; channel < Stage::T_ChannelCount; ++channel) {
        TDoubleParam* curve = object->getParam(Stage::Channel(channel));
        if (!curve) continue;
        for (int index = 0; index < curve->getKeyframeCount(); ++index)
          if (curve->getKeyframe(index).m_type == TDoubleKeyframe::File)
            visit({sheet, object, channel, curve, index});
      }
    }
  }
}

QString fileKeyPath(const FileKey& key) {
  return QDir::cleanPath(
      key.curve->getKeyframe(key.index).m_fileParams.m_path.getQString());
}

void setFileKeyPath(const FileKey& key, const QString& path) {
  TDoubleKeyframe native     = key.curve->getKeyframe(key.index);
  native.m_fileParams.m_path = TFilePath(path.toStdWString());
  key.curve->setKeyframe(key.index, native);
}

QByteArray readCurveCopy(const QString& path) {
  QFile file;
  if (openApprovedFile(file, path) != OpenResult::Opened)
    throw Error("asset_unavailable", "A curve data copy cannot be opened.");
  const QByteArray bytes = file.read(MaxCurveDataBytes + 1);
  if (file.error() != QFileDevice::NoError || bytes.size() > MaxCurveDataBytes)
    throw Error("io_error", "A curve data copy cannot be read.");
  return bytes;
}

void writeCurveCopy(const QString& path, const QByteArray& bytes) {
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
      !file.commit())
    throw Error("io_error", "Cannot write a curve data copy.",
                {{"file", QFileInfo(path).fileName()}});
}

QJsonArray curveFieldRanges(const CurveTable& table) {
  QJsonArray ranges;
  for (int field = 0; field < table.fields; ++field) {
    double minimum = table.value(0, field), maximum = minimum;
    for (int row = 1; row < table.rows; ++row) {
      minimum = std::min(minimum, table.value(row, field));
      maximum = std::max(maximum, table.value(row, field));
    }
    ranges.append(QJsonObject{{"minimum", minimum}, {"maximum", maximum}});
  }
  return ranges;
}

CurveDataRegistry& curveRegistryOf(Document& document) {
  if (!document.curveData)
    document.curveData = std::make_shared<CurveDataRegistry>();
  return *document.curveData;
}

QString newCurveDataHandle() {
  return "curve_data_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
}

Document& readCurveDocument(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error(
        "stale_revision", "Refresh scene.summary before continuing.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  return document;
}

// The sheet_path of each sheet, from the top sheet by instance columns.
QHash<TXsheet*, QJsonArray> curveSheetPaths(Document& document) {
  const NestGraph graph = nestGraph(*document.scene);
  QHash<TXsheet*, QJsonArray> paths{{graph.top, QJsonArray()}};
  std::deque<TXsheet*> queue{graph.top};
  while (!queue.empty()) {
    TXsheet* sheet = queue.front();
    queue.pop_front();
    const auto edges = graph.edges.find(sheet);
    if (edges == graph.edges.end()) continue;
    for (const NestEdge& edge : edges->second) {
      if (paths.contains(edge.sheet)) continue;
      QJsonArray path = paths.value(sheet);
      path.append(QJsonObject{
          {"column_id", document.idForColumn(sheet->getColumn(edge.column))},
          {"level_id", document.idForLevel(edge.level)}});
      paths.insert(edge.sheet, path);
      queue.push_back(edge.sheet);
    }
  }
  return paths;
}

QJsonArray curveDataUsers(Document& document, const QString& path) {
  const QHash<TXsheet*, QJsonArray> paths = curveSheetPaths(document);
  QJsonArray users;
  forEachFileKey(*document.scene, [&](const FileKey& key) {
    if (users.size() >= MaxCurveDataUsers || fileKeyPath(key) != path) return;
    users.append(
        QJsonObject{{"sheet_path", paths.value(key.sheet)},
                    {"object_id", document.idForObject(key.object)},
                    {"channel", expressionChannelName(key.channel)},
                    {"frame", key.curve->keyframeIndexToFrame(key.index)}});
  });
  return users;
}

// Whether the copy is still the file the dataset was imported as.
QString curveCopyState(const CurveDataset& dataset) {
  try {
    return curveDataSha256(readCurveCopy(dataset.path)) == dataset.sha256
               ? "verified"
               : "changed";
  } catch (const Error&) {
    return "missing";
  }
}

QJsonObject curveDatasetJson(Document& document, const CurveDataset& dataset) {
  return {{"curve_data_id", dataset.id},
          {"name", dataset.name},
          {"rows", dataset.rows},
          {"fields", dataset.fields},
          {"canonical_sha256", dataset.sha256},
          {"copy", curveCopyState(dataset)},
          {"provenance", dataset.provenance},
          {"field_ranges", dataset.fieldRanges},
          {"users", curveDataUsers(document, dataset.path)}};
}

const CurveDataset& curveDatasetParam(Document& document,
                                      const QJsonObject& params) {
  const QString id = requiredString(params, "curve_data_id");
  const CurveDataset* dataset =
      document.curveData ? document.curveData->byId(id) : nullptr;
  if (!dataset)
    throw Error("not_found", "No curve data of this document has that id.",
                {{"curve_data_id", id}});
  return *dataset;
}

char curveSeparatorParam(const QJsonObject& format) {
  const QString name = format.value("separator").toString();
  if (name == "comma") return ',';
  if (name == "semicolon") return ';';
  if (name == "tab") return '\t';
  throw Error("invalid_params", "separator is comma, semicolon or tab.",
              {{"field", "format.separator"}});
}

// The source as provenance: its root and its path inside that root, so a
// package's manifest names no path of this machine.
QJsonObject curveSourceLocation(Context& context, const QString& resolved) {
  const auto inside = [&resolved](const QString& root) {
    const QString relative = QDir(root).relativeFilePath(resolved);
    return relative.startsWith("..") || QDir::isAbsolutePath(relative)
               ? QString()
               : relative;
  };
  const QString workspace = inside(context.workspace());
  if (!workspace.isEmpty())
    return {{"source_root", "workspace"}, {"source_path", workspace}};
  for (const QString& root : context.inputRoots()) {
    const QString relative = inside(root);
    if (!relative.isEmpty())
      return {{"source_root", "input_root"}, {"source_path", relative}};
  }
  return {{"source_root", "input_root"},
          {"source_path", QFileInfo(resolved).fileName()}};
}

QByteArray readCurveSource(Context& context, const QString& given,
                           QString* resolved) {
  *resolved = context.resolvePath(given, false);
  const QFileInfo info(*resolved);
  if (!info.exists())
    throw Error("not_found", "The curve data source does not exist.",
                {{"path", given}});
  if (!info.isFile() || info.isSymLink())
    throw Error("invalid_asset", "The curve data source is not a regular file.",
                {{"path", given}});
  QFile file;
  const OpenResult opened = openApprovedFile(file, *resolved);
  if (opened == OpenResult::NotRegular)
    throw Error("invalid_asset", "The curve data source is not a regular file.",
                {{"path", given}});
  if (opened != OpenResult::Opened)
    throw Error("io_error", "Cannot open the curve data source.",
                {{"path", given}});
  const QByteArray bytes = file.read(MaxCurveDataBytes + 1);
  if (file.error() != QFileDevice::NoError)
    throw Error("io_error", "Cannot read the curve data source.",
                {{"path", given}});
  return bytes;
}

void requireCurveCapacity(const CurveDataRegistry& registry,
                          const QString& name, const CurveTable& table) {
  qint64 cells = qint64(table.rows) * table.fields;
  for (const CurveDataset& dataset : registry.datasets) {
    if (dataset.name == name)
      throw Error("name_conflict", "Curve data names are unique per document.",
                  {{"name", name}});
    cells += qint64(dataset.rows) * dataset.fields;
  }
  if (int(registry.datasets.size()) >= MaxCurveDatasets)
    throw Error("resource_limit", "A document holds at most 64 curve data.",
                {{"limit", MaxCurveDatasets}});
  if (cells > MaxCurveDataCells)
    throw Error(
        "resource_limit",
        "A document's curve data hold at most 1,000,000 values.",
        {{"limit", double(MaxCurveDataCells)}, {"value", double(cells)}});
}

QJsonValue importCurveData(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const QString name = nameParam(params);
  const QJsonObject format = params.value("format").toObject();
  const int headerRows     = format.value("header_rows").toInt(-1);
  if (headerRows != 0 && headerRows != 1)
    throw Error("invalid_params", "header_rows is 0 or 1.",
                {{"field", "format.header_rows"}});
  const char separator = curveSeparatorParam(format);
  const QString given  = requiredString(params, "path");
  QString resolved;
  const QByteArray source     = readCurveSource(context, given, &resolved);
  const CurveTable table      = parseCurveData(source, separator, headerRows);
  CurveDataRegistry& registry = curveRegistryOf(document);
  requireCurveCapacity(registry, name, table);
  const QByteArray canonical = canonicalCurveData(table);
  const QString sha          = curveDataSha256(canonical);
  const QString directory =
      context.resolvePath(context.privateDirectory("curves"), true);
  if (!QDir().mkpath(directory))
    throw Error("io_error", "Cannot create the private curve directory.");
  const QString path = QDir(directory).filePath(curveCopyName(sha));
  context.markMutationStarted();
  if (!QFileInfo(path).isFile() || curveDataSha256(readCurveCopy(path)) != sha)
    writeCurveCopy(path, canonical);
  registerCurveCopy(path, table.fields);
  CurveDataset dataset;
  dataset.id          = newCurveDataHandle();
  dataset.name        = name;
  dataset.sha256      = sha;
  dataset.path        = QDir::cleanPath(path);
  dataset.rows        = table.rows;
  dataset.fields      = table.fields;
  dataset.fieldRanges = curveFieldRanges(table);
  dataset.provenance  = curveSourceLocation(context, resolved);
  dataset.provenance.insert("source_sha256", curveDataSha256(source));
  dataset.provenance.insert("source_bytes", double(source.size()));
  dataset.provenance.insert("imported_at_revision", document.revisionText());
  registry.datasets.push_back(dataset);
  return QJsonObject{{"changed", true},
                     {"curve_data", curveDatasetJson(document, dataset)}};
}

QJsonArray curveValueWindow(const CurveDataset& dataset,
                            const QJsonObject& window) {
  const int field  = window.value("field").toInt(-1);
  const int start  = window.value("start_row").toInt(-1);
  const int length = window.value("length").toInt(0);
  if (field < 0 || field >= dataset.fields)
    throw Error("invalid_params", "values.field is outside the data's fields.",
                {{"field", "values.field"}, {"fields", dataset.fields}});
  if (start < 0 || start >= dataset.rows || length < 1 ||
      length > MaxCurveDataWindow)
    throw Error("invalid_params",
                "values.start_row must name a row of the data and length be "
                "1 to 4096.",
                {{"field", "values.start_row"}, {"rows", dataset.rows}});
  const CurveTable table = parseCurveData(readCurveCopy(dataset.path), ',', 0);
  QJsonArray values;
  for (int row = start; row < std::min(table.rows, start + length); ++row)
    values.append(table.value(row, field));
  return values;
}

QJsonValue inspectCurveData(Context& context, const QJsonObject& params) {
  Document& document = readCurveDocument(context, params);
  if (params.contains("values") && !params.contains("curve_data_id"))
    throw Error("invalid_params", "values requires curve_data_id.",
                {{"field", "values"}});
  QJsonArray datasets;
  QJsonObject result;
  if (params.contains("curve_data_id")) {
    const CurveDataset& dataset = curveDatasetParam(document, params);
    datasets.append(curveDatasetJson(document, dataset));
    if (params.contains("values"))
      result.insert("values", curveValueWindow(
                                  dataset, params.value("values").toObject()));
  } else if (document.curveData) {
    for (const CurveDataset& dataset : document.curveData->datasets)
      datasets.append(curveDatasetJson(document, dataset));
  }
  result.insert("datasets", datasets);
  result.insert("revision", document.revisionText());
  return result;
}

QJsonValue removeCurveData(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const CurveDataset& dataset = curveDatasetParam(document, params);
  const QJsonArray users      = curveDataUsers(document, dataset.path);
  if (!users.isEmpty())
    throw Error("in_use", "File keys use this curve data; replace them first.",
                {{"curve_data_id", dataset.id}, {"users", users}});
  const QString id = dataset.id;
  context.markMutationStarted();
  auto& datasets = document.curveData->datasets;
  datasets.erase(std::remove_if(datasets.begin(), datasets.end(),
                                [&](const CurveDataset& candidate) {
                                  return candidate.id == id;
                                }),
                 datasets.end());
  return QJsonObject{{"changed", true}, {"removed_curve_data_id", id}};
}

[[noreturn]] void curvePackageDiffers(const QString& message,
                                      const QJsonObject& details = {}) {
  throw Error("invalid_package", message, details);
}

}  // namespace

int verifiedCurveCopyFields(const QString& path) {
  const QString clean = QDir::cleanPath(path);
  if (!QFileInfo(clean).isFile()) return 0;
  return verifiedCopies().value(clean, 0);
}

void preReadAutomationFileCurves(ToonzScene& scene) {
  forEachFileKey(scene, [](const FileKey& key) {
    key.curve->getValue(key.curve->keyframeIndexToFrame(key.index));
  });
}

QJsonArray automationCurveManifest(const Document& document) {
  QJsonArray entries;
  if (!document.curveData) return entries;
  for (const CurveDataset& dataset : document.curveData->datasets)
    entries.append(QJsonObject{{"name", dataset.name},
                               {"sha256", dataset.sha256},
                               {"rows", dataset.rows},
                               {"fields", dataset.fields},
                               {"field_ranges", dataset.fieldRanges},
                               {"provenance", dataset.provenance}});
  return entries;
}

void writeAutomationCurves(ToonzScene& scene, const QJsonArray& entries,
                           const QString& directory) {
  QHash<QString, QString> sources;
  QSet<QString> listed;
  for (const QJsonValue& entry : entries)
    listed.insert(entry.toObject().value("sha256").toString());
  forEachFileKey(scene, [&](const FileKey& key) {
    const QString path = fileKeyPath(key);
    const QString sha  = curveCopySha256(path);
    if (!listed.contains(sha) || verifiedCurveCopyFields(path) == 0)
      throw Error("package_write_failed",
                  "A file key names curve data the document does not hold.",
                  {{"object_id",
                    QString::fromStdString(key.object->getId().toString())},
                   {"channel", expressionChannelName(key.channel)}});
    sources.insert(sha, path);
  });
  if (listed.isEmpty()) return;
  if (!QDir(directory).mkpath("assets/curves"))
    throw Error("package_write_failed",
                "Cannot create the package curve directory.");
  for (const QString& sha : listed) {
    QString source = sources.value(sha);
    if (source.isEmpty())
      for (const QString& path : verifiedCopies().keys())
        if (curveCopySha256(path) == sha && QFileInfo(path).isFile())
          source = path;
    try {
      const QByteArray bytes = readCurveCopy(source);
      if (curveDataSha256(bytes) != sha)
        throw Error("io_error", "A curve data copy changed.");
      writeCurveCopy(packageCurvePath(directory, sha), bytes);
    } catch (const Error& error) {
      throw Error("package_write_failed",
                  "Cannot copy curve data into the package: " + error.message,
                  {{"sha256", sha}});
    }
  }
}

AutomationCurvePaths::AutomationCurvePaths(ToonzScene& scene) : m_scene(scene) {
  forEachFileKey(scene, [&](const FileKey& key) {
    const QString path = fileKeyPath(key);
    m_paths.push_back(path);
    setFileKeyPath(key, savedCurvePath(curveCopySha256(path)));
  });
}

AutomationCurvePaths::~AutomationCurvePaths() {
  size_t at = 0;
  forEachFileKey(m_scene, [&](const FileKey& key) {
    if (at < m_paths.size()) setFileKeyPath(key, m_paths[at++]);
  });
}

void reopenAutomationCurves(ToonzScene& scene, const QJsonObject& manifest,
                            const QString& directory) {
  QHash<QString, int> fields;
  for (const QJsonValue& value : manifest.value("curves").toArray()) {
    const QJsonObject entry = value.toObject();
    const QString sha       = entry.value("sha256").toString();
    const QString path      = packageCurvePath(directory, sha);
    try {
      const QByteArray bytes = readCurveCopy(path);
      const CurveTable table = parseCurveData(bytes, ',', 0);
      if (curveDataSha256(bytes) != sha || canonicalCurveData(table) != bytes ||
          table.rows != entry.value("rows").toInt() ||
          table.fields != entry.value("fields").toInt())
        curvePackageDiffers(
            "A package curve data copy differs from its manifest.",
            {{"sha256", sha}});
      fields.insert(sha, table.fields);
      registerCurveCopy(path, table.fields);
    } catch (const Error& error) {
      if (error.code == "invalid_package") throw;
      curvePackageDiffers("A package curve data copy is unreadable.",
                          {{"sha256", sha}, {"cause", error.code}});
    }
  }
  forEachFileKey(scene, [&](const FileKey& key) {
    const QString path = fileKeyPath(key);
    const QString sha  = curveCopySha256(path);
    if (!fields.contains(sha) || path != savedCurvePath(sha))
      curvePackageDiffers(
          "A file key names curve data the package does not hold.",
          {{"channel", expressionChannelName(key.channel)},
           {"frame", key.curve->keyframeIndexToFrame(key.index)}});
    setFileKeyPath(key, packageCurvePath(directory, sha));
  });
}

void adoptAutomationCurves(Document& document, const QJsonObject& manifest,
                           const QString& directory) {
  const QJsonArray entries = manifest.value("curves").toArray();
  if (entries.isEmpty()) return;
  CurveDataRegistry& registry = curveRegistryOf(document);
  for (const QJsonValue& value : entries) {
    const QJsonObject entry = value.toObject();
    CurveDataset dataset;
    dataset.id     = newCurveDataHandle();
    dataset.name   = entry.value("name").toString();
    dataset.sha256 = entry.value("sha256").toString();
    dataset.path = QDir::cleanPath(packageCurvePath(directory, dataset.sha256));
    dataset.rows = entry.value("rows").toInt();
    dataset.fields      = entry.value("fields").toInt();
    dataset.fieldRanges = entry.value("field_ranges").toArray();
    dataset.provenance  = entry.value("provenance").toObject();
    registry.datasets.push_back(dataset);
  }
}

QJsonArray curveDataOperations() {
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  const QJsonObject format{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties",
       QJsonObject{{"separator", enumSchema({"comma", "semicolon", "tab"})},
                   {"header_rows", integerSchema(0, 1)}}},
      {"required", QJsonArray{"separator", "header_rows"}}};
  const QJsonObject window{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties",
       QJsonObject{{"field", integerSchema(0, MaxCurveDataFields - 1)},
                   {"start_row", integerSchema(0, MaxCurveDataRows - 1)},
                   {"length", integerSchema(1, MaxCurveDataWindow)}}},
      {"required", QJsonArray{"field", "start_row", "length"}}};
  QJsonArray catalog;
  catalog.append(operation(
      "curve_data.import",
      "Import a numeric table (one row per frame) from the workspace or an "
      "input root as curve data for file keys. The worker parses it "
      "strictly and keeps a canonical private copy; the source is never "
      "read again.",
      {{"document_id", handle},
       {"path",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 4096}}},
       {"name", boundedNameSchema(128, true)},
       {"format", format}},
      {"document_id", "path", "name", "format"}, true));
  catalog.append(operation(
      "curve_data.inspect",
      "List a document's curve data: shape, field ranges, provenance, the "
      "file keys using each and whether its copy is intact; optionally a "
      "window of one field's values.",
      {{"document_id", handle},
       {"expected_revision", handle},
       {"curve_data_id", handle},
       {"values", window}},
      {"document_id", "expected_revision"}));
  catalog.append(operation("curve_data.remove",
                           "Remove curve data no file key uses.",
                           {{"document_id", handle}, {"curve_data_id", handle}},
                           {"document_id", "curve_data_id"}, true));
  return catalog;
}

QJsonValue executeCurveData(Context& context, const QString& method,
                            const QJsonObject& params) {
  if (method == "curve_data.import") return importCurveData(context, params);
  if (method == "curve_data.inspect") return inspectCurveData(context, params);
  if (method == "curve_data.remove") return removeCurveData(context, params);
  throw Error("unknown_method", "Unknown curve data operation: " + method);
}

}  // namespace GroundzeroAutomation
