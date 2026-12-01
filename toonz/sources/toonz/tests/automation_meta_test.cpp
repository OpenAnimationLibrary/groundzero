#include "automation.h"
#include "automation_dispatch.h"
#include "automation_drawing.h"
#include "automation_drawing_digest.h"
#include "automation_meta.h"
#include "automation_meta_model.h"

#include "tlevel_io.h"
#include "tmetaimage.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

#include <csignal>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/resource.h>
#endif

namespace GroundzeroAutomation {
namespace {

void require(bool value, const QString& message) {
  if (!value) throw std::runtime_error(message.toStdString());
}

QJsonObject response(Dispatcher& dispatcher, const QString& method,
                     const QJsonObject& params) {
  static int sequence = 0;
  return dispatcher.dispatch({{"id", "meta-" + QString::number(++sequence)},
                              {"method", method},
                              {"params", params}});
}

QJsonObject result(Dispatcher& dispatcher, const QString& method,
                   const QJsonObject& params) {
  const QJsonObject answer = response(dispatcher, method, params);
  if (!answer.contains("result"))
    throw std::runtime_error((method + ": " +
                              QString::fromUtf8(QJsonDocument(answer).toJson(
                                  QJsonDocument::Compact)))
                                 .toStdString());
  return answer.value("result").toObject();
}

QSet<QString> names(const QJsonArray& rows) {
  QSet<QString> result;
  for (const QJsonValue& row : rows)
    result.insert(row.toObject().value("name").toString());
  return result;
}

// P-M1: every type of the profile registers in the worker process, its
// prototype builds without a TTool, and the catalog lists its controls.
void typesRegisterInTheWorker(Dispatcher& dispatcher) {
  const QJsonObject catalog = result(dispatcher, "assistants.types", {});
  require(catalog.value("profile") == "assistants-v1" &&
              catalog.value("multiplier_limit") == MetaMultiplierLimit,
          "The type catalog names another profile");
  QJsonObject byName;
  for (const QJsonValue& value : catalog.value("types").toArray())
    byName.insert(value.toObject().value("type").toString(), value);
  const QStringList assistants{"assistantLine", "assistantVanishingPoint",
                               "assistantEllipse", "assistantFisheye",
                               "assistantPerspective"};
  const QStringList replicators{"replicatorMirror", "replicatorGrid",
                                "replicatorAffine", "replicatorStar",
                                "replicatorJitter"};
  for (const QString& type : assistants + replicators) {
    const QJsonObject row = byName.value(type).toObject();
    require(!row.isEmpty(), type + " does not register in the worker");
    const bool replicator = replicators.contains(type);
    require(row.value("family") == (replicator ? "replicator" : "assistant"),
            type + " reports the wrong family");
    const QSet<QString> properties = names(row.value("properties").toArray());
    require(!properties.contains("enabled"),
            type + " lists enabled as a property");
    if (replicator)
      require(
          properties.contains("skipFirst") && properties.contains("skipLast"),
          type + " lacks skipFirst or skipLast");
    else
      require(properties.contains("magnetism"), type + " lacks magnetism");
    const bool jitter = type == "replicatorJitter";
    require(row.value("creatable").toBool() == !jitter &&
                row.value("refusal") ==
                    (jitter ? QJsonValue("nondeterministic") : QJsonValue()),
            type + " has the wrong creatable state");
  }
  const QJsonObject line = byName.value("assistantLine").toObject();
  require(names(line.value("points").toArray()) ==
              QSet<QString>{"a", "b", "grid0", "grid1"},
          "The line assistant lists other points");
  for (const QJsonValue& value : byName.value("replicatorStar")
                                     .toObject()
                                     .value("properties")
                                     .toArray()) {
    const QJsonObject property = value.toObject();
    if (property.value("name") != "count") continue;
    require(property.value("type") == "int" &&
                property.value("minimum").toDouble() >= 1 &&
                property.value("maximum").isDouble(),
            "The star count is not a bounded integer");
  }
  require(result(dispatcher, "assistants.types", {}) == catalog,
          "The type catalog is not deterministic");
  require(response(dispatcher, "assistants.types", {{"extra", 1}})
                  .value("error")
                  .toObject()
                  .value("code") == "invalid_params",
          "assistants.types accepts an unknown argument");
}

// A META level with one object whose data is larger than any stream buffer.
TImageP bulkyMetaImage() {
  TMetaImage* image = new TMetaImage();
  TMetaObjectP object(new TMetaObject("unregisteredForWriterTest"));
  object->data()["note"].setString(std::string(64 * 1024, 'x'));
  TMetaImage::Writer(*image)->push_back(object);
  return TImageP(image);
}

void writeLevel(TLevelWriterP& writer, const QString& path) {
  writer = TLevelWriterP(TFilePath(path.toStdWString()));
  require(bool(writer), "No level writer for .tzm");
  writer->getFrameWriter(TFrameId(1))->save(bulkyMetaImage());
}

// N-M1, probe P-M3: the tzm writer writes in finalize(), reports a failed
// write there as an exception, and its destructor neither throws nor writes
// again. Before the fix a failed write threw from the destructor, which ends
// the process. The failure is a real one: the file size limit stops the
// write (EFBIG, with SIGXFSZ ignored).
void tzmWriterReportsWriteFailure(Context& context) {
  const QString folder = context.scratchDirectory() + "/meta-writer";
  require(QDir().mkpath(folder), "Cannot create the writer test folder");
  const QString written = folder + "/written.tzm";
  {
    TLevelWriterP writer;
    writeLevel(writer, written);
    writer->finalize();
    require(QFileInfo(written).size() > 64 * 1024,
            "finalize() did not write the level");
    QFile::remove(written);
    writer->finalize();
  }
  require(!QFileInfo::exists(written),
          "A finalized tzm writer wrote again when destroyed");
#ifndef _WIN32
  const QString failing = folder + "/failing.tzm";
  TLevelWriterP writer;
  writeLevel(writer, failing);
  rlimit original{};
  require(getrlimit(RLIMIT_FSIZE, &original) == 0, "getrlimit failed");
  rlimit small       = original;
  small.rlim_cur     = 1024;
  const auto handler = std::signal(SIGXFSZ, SIG_IGN);
  require(setrlimit(RLIMIT_FSIZE, &small) == 0, "setrlimit failed");
  bool reported = false;
  try {
    writer->finalize();
  } catch (const TException&) {
    reported = true;
  }
  setrlimit(RLIMIT_FSIZE, &original);
  std::signal(SIGXFSZ, handler);
  require(reported, "A failed tzm write was not reported by finalize()");
  writer = TLevelWriterP();
#endif
  QDir(folder).removeRecursively();
}

TImageP metaImage(const std::vector<TMetaObjectP>& objects) {
  TMetaImage* image = new TMetaImage();
  TMetaImage::Writer writer(*image);
  for (const TMetaObjectP& object : objects) writer->push_back(object);
  return TImageP(image);
}

const TMetaObject& firstObject(const TImageP& image) {
  const auto* meta = dynamic_cast<const TMetaImage*>(image.getPointer());
  require(meta, "Not a META drawing");
  TMetaImage::Reader reader(*meta);
  require(reader->size() == 1 && reader->front(), "Not one META object");
  return *reader->front();
}

// The META form of the drawing digest (C0, AM-3): sorted keys whatever the
// interning order that orders the file, tagged scalars, list order.
void metaDigestIsCanonical() {
  // Interned in reverse alphabetical order: the TVariantMap and the .tzm
  // file put zzMetaDigestKey first.
  TMetaObjectP object(new TMetaObject("metaDigestTestType"));
  object->data()["zzMetaDigestKey"].setDouble(0.5);
  object->data()["aaMetaDigestKey"].setString("x");
  require(object->data().toString().find("zzMetaDigestKey") <
              object->data().toString().find("aaMetaDigestKey"),
          "The test keys were not interned out of alphabetical order");
  const QJsonObject record = metaObjectRecord(*object);
  const QJsonObject expected{
      {"type", "metaDigestTestType"},
      {"data",
       QJsonObject{{"aaMetaDigestKey", "s:x"}, {"zzMetaDigestKey", "n:0.5"}}}};
  require(record == expected, "The META object record is not canonical");
  require(QJsonDocument(record).toJson(QJsonDocument::Compact) ==
              R"({"data":{"aaMetaDigestKey":"s:x","zzMetaDigestKey":"n:0.5"},)"
              R"("type":"metaDigestTestType"})",
          "The META object record is not key-sorted");
  TMetaObjectP text(new TMetaObject("metaDigestTestType"));
  text->data()["value"].setString("1");
  TMetaObjectP number(new TMetaObject("metaDigestTestType"));
  number->data()["value"].setDouble(1);
  require(drawingContentDigest(metaImage({text})) !=
              drawingContentDigest(metaImage({number})),
          "A string and a number share a META digest");
  require(drawingContentDigest(metaImage({text, number})) !=
              drawingContentDigest(metaImage({number, text})),
          "The META digest ignores object order");
  require(drawingContentDigest(metaImage({})) !=
              drawingContentDigest(metaImage({text})),
          "An empty META drawing shares a digest");
}

// A META drawing is canonical after one native trip: a number written with
// 17 digits comes back with the 12 the tzm writer keeps, and stays so.
void metaRoundTripIsAFixedPoint(Context& context) {
  TMetaObjectP object(new TMetaObject("metaDigestTestType"));
  object->data()["value"].setDouble(0.12345678901234567);
  const CanonicalDrawing first =
      canonicalDrawing(context, metaImage({object}), nullptr, TFrameId(1));
  require(first.roundTrips == 1, "A META drawing needed more than one trip");
  const double kept = firstObject(first.image).data()["value"].getDouble();
  require(kept == 0.123456789012, "The tzm file did not keep 12 digits");
  const CanonicalDrawing again =
      canonicalDrawing(context, first.image, nullptr, TFrameId(1));
  require(again.roundTrips == 1 && drawingContentDigest(again.image) ==
                                       drawingContentDigest(first.image),
          "A canonical META drawing changed on another trip");
  require(drawingContentDigest(first.image) !=
              drawingContentDigest(metaImage({object})),
          "The 17-digit number survived the tzm file");
}

QJsonObject request(Dispatcher& dispatcher, const QString& method,
                    QJsonObject params, Document& document) {
  static int operation = 0;
  params.insert("document_id", document.id);
  params.insert("expected_revision", document.revisionText());
  if (method != "assistants.inspect")
    params.insert("operation_id", "meta-op-" + QString::number(++operation));
  return response(dispatcher, method, params);
}

QString errorCode(const QJsonObject& answer) {
  return answer.value("error").toObject().value("code").toString();
}

struct MetaFixture final {
  Document* document = nullptr;
  QString level;
  TXshSimpleLevel* native = nullptr;
};

QJsonObject one() { return {{"number", 1}, {"suffix", ""}}; }

MetaFixture metaFixture(Context& context, Dispatcher& dispatcher) {
  const QJsonObject created = result(dispatcher, "scene.create",
                                     {{"name", "Meta tests"},
                                      {"width_px", 32},
                                      {"height_px", 32},
                                      {"frame_rate", 24},
                                      {"operation_id", "meta-scene"}});
  MetaFixture fixture;
  fixture.document = &context.document(created.value("document_id").toString());
  const QJsonObject level =
      request(dispatcher, "level.create",
              {{"name", "Guides"}, {"format", "meta"}}, *fixture.document);
  fixture.level = level.value("result").toObject().value("level_id").toString();
  require(level.value("result").toObject().value("format") == "meta",
          "level.create does not report format meta");
  const QJsonObject drawing = request(
      dispatcher, "drawing.create",
      {{"level_id", fixture.level}, {"drawing_id", one()}, {"format", "meta"}},
      *fixture.document);
  require(drawing.value("result").toObject().value("object_count") == 0,
          "drawing.create made a META drawing with objects: " +
              QString::fromUtf8(QJsonDocument(drawing).toJson()));
  fixture.native = fixture.document->level(fixture.level)->getSimpleLevel();
  return fixture;
}

QJsonObject inspect(Dispatcher& dispatcher, const MetaFixture& fixture) {
  const QJsonObject answer = request(
      dispatcher, "assistants.inspect",
      {{"level_id", fixture.level}, {"drawing_id", one()}}, *fixture.document);
  require(answer.contains("result"),
          "assistants.inspect failed: " +
              QString::fromUtf8(QJsonDocument(answer).toJson()));
  return answer.value("result").toObject();
}

QJsonObject edit(Dispatcher& dispatcher, const MetaFixture& fixture,
                 const QJsonArray& operations) {
  return request(dispatcher, "assistants.edit",
                 {{"level_id", fixture.level},
                  {"drawing_id", one()},
                  {"sharing", "all_exposures"},
                  {"coordinate_space", "drawing_native"},
                  {"operations", operations}},
                 *fixture.document);
}

QJsonObject addOp(const QString& type, const QJsonArray& points,
                  const QJsonArray& properties = {}, int at = 0) {
  return {{"op", "add"},     {"at_index", at},   {"type", type},
          {"enabled", true}, {"points", points}, {"properties", properties}};
}

QJsonObject point(const QString& name, double x, double y) {
  return {{"name", name}, {"x", x}, {"y", y}};
}

QJsonObject reference(const QJsonObject& view) {
  return {{"index", view.value("index")},
          {"object_digest", view.value("object_digest")}};
}

// Objects the worker did not write: an unregistered type, and a line
// assistant whose magnetism is out of range (the editor's loader would drop
// the frame). Both are kept, reported, moved and removed, never edited.
void foreignObjectsArePreserved(Dispatcher& dispatcher,
                                const MetaFixture& fixture) {
  TMetaObjectP unknown(new TMetaObject("futureAssistantType"));
  unknown->data()["anything"].setDouble(3);
  TMetaObjectP wrong(new TMetaObject("assistantLine"));
  wrong->data()["enabled"].setBool(true);
  wrong->data()["magnetism"].setString("strong");
  fixture.native->setFrame(TFrameId(1), Meta::drawingOf({unknown, wrong}));
  const QJsonArray objects = inspect(dispatcher, fixture)["objects"].toArray();
  const QJsonObject first  = objects[0].toObject();
  const QJsonObject second = objects[1].toObject();
  require(first["family"] == "unknown" && !first["editable"].toBool() &&
              first["preserved_fields"] == 1,
          "An unknown object is not reported as kept");
  require(second["family"] == "assistant" && !second["editable"].toBool() &&
              second["points"].toArray().isEmpty(),
          "An invalid line assistant is reported as editable");
  const QString revision = fixture.document->revisionText();
  const QJsonObject update{{"op", "update"},
                           {"object", reference(first)},
                           {"enabled", false},
                           {"points", QJsonArray{}},
                           {"properties", QJsonArray{}}};
  require(
      errorCode(edit(dispatcher, fixture, {update})) == "unsupported_content" &&
          fixture.document->revisionText() == revision,
      "An unknown object was edited");
  const QJsonObject moved =
      edit(dispatcher, fixture,
           {QJsonObject{
               {"op", "move"}, {"object", reference(first)}, {"to_index", 1}}});
  const QJsonArray after =
      moved.value("result").toObject().value("objects").toArray();
  require(after.size() == 2 &&
              after[1].toObject()["object_digest"] == first["object_digest"],
          "Moving an unknown object changed it or failed");
  const QJsonObject removed =
      edit(dispatcher, fixture,
           {QJsonObject{{"op", "remove"},
                        {"object", reference(after[0].toObject())}},
            QJsonObject{{"op", "remove"},
                        {"object", reference(after[1].toObject())}}});
  require(
      removed.value("result").toObject().value("objects").toArray().isEmpty(),
      "Removing kept objects failed");
}

// Every object the worker writes is a fixed point of its own type's
// normalization and of the file's digits, so it stays editable after save.
void builtObjectsAreEditable() {
  for (const Meta::TypeSpec& spec : Meta::typeSpecs()) {
    if (!spec.creatable) continue;
    const TMetaObjectP object = Meta::buildObject({{"type", spec.type}});
    require(Meta::editable(*object), spec.type + " is built not editable");
    const TMetaObjectP reloaded(
        new TMetaObject(object->getTypeName(), object->data()));
    require(Meta::objectDigest(*reloaded) == Meta::objectDigest(*object) &&
                Meta::editable(*reloaded),
            spec.type + " changes when it is loaded again");
  }
}

// D-SR-25: the chain counts the copies replicators emit; a chain past 256
// is refused, and inspection counts it as the editor does, skipping.
void chainIsBounded(Dispatcher& dispatcher, const MetaFixture& fixture) {
  const QJsonArray grid{point("center", 0, 0), point("a", 10, 0),
                        point("b", 0, 10)};
  const QJsonArray counts{QJsonObject{{"name", "countA"}, {"value", 16}},
                          QJsonObject{{"name", "countB"}, {"value", 16}},
                          QJsonObject{{"name", "countAInv"}, {"value", 0}},
                          QJsonObject{{"name", "countBInv"}, {"value", 0}}};
  const QJsonObject added =
      edit(dispatcher, fixture, {addOp("replicatorGrid", grid, counts)});
  require(added.value("result").toObject().value("chain_multiplier") == 256,
          "A 16 by 16 grid does not emit 256 copies: " +
              QString::fromUtf8(QJsonDocument(added).toJson()));
  const QString revision    = fixture.document->revisionText();
  const QJsonObject refused = edit(
      dispatcher, fixture,
      {addOp("replicatorMirror", {point("a", 0, 0), point("b", 0, 5)}, {}, 1)});
  require(errorCode(refused) == "resource_limit" &&
              fixture.document->revisionText() == revision,
          "A chain past 256 copies was admitted");
  const QJsonObject degenerate = edit(
      dispatcher, fixture,
      {addOp("replicatorMirror", {point("a", 1, 1), point("b", 1, 1)}, {}, 1)});
  require(errorCode(degenerate) == "unsupported_geometry",
          "A mirror with one point twice was admitted");
}

// The asset budget counts a META drawing by the bytes its file holds, so a
// drawing near the 64 KiB bound is counted near it.
void metaDrawingsCountTheirFileSize() {
  TMetaObjectP object(new TMetaObject("metaBudgetTestType"));
  object->data()["note"].setString(std::string(60000, 'm'));
  const std::vector<TMetaObjectP> objects{object};
  const int bytes = Meta::serializedBytes(objects);
  require(bytes > 60000 && bytes <= Meta::MaxDrawingBytes,
          "The serialized size misses the object data");
  require(automationImageBytes(Meta::drawingOf(objects)) ==
              AutomationDrawingOverheadBytes + bytes,
          "The asset budget does not count a META drawing's file size");
  require(automationImageBytes(Meta::drawingOf({})) ==
              AutomationDrawingOverheadBytes + Meta::serializedBytes({}),
          "An empty META drawing is not counted");
}

QByteArray tzmFile(const QString& magnetism, const QString& extra = QString(),
                   const QString& version = "0") {
  return QString(
             R"({"type": "tzm", "version": %1, "frames": {"1": {%3"objects": [)"
             R"({"type": "assistantLine", "data": {"enabled": true, )"
             R"("magnetism": %2, "points": {"a": {"x": 0, "y": 0}, )"
             R"("b": {"x": 10, "y": 0}}}}]}}})")
      .arg(version, magnetism, extra)
      .toUtf8();
}

QString preparseOutcome(const QByteArray& bytes) {
  try {
    Meta::tzmSummary(bytes);
    return "parsed";
  } catch (const Error& error) {
    return error.code;
  }
}

// What the editor's own reader makes of a file: the drawing, or null when it
// drops the frame (out-of-range values throw inside the property).
bool nativeLoadsFrame(Context& context, const QByteArray& bytes) {
  const QString path = context.scratchDirectory() + "/meta-preparse.tzm";
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Cannot write the pre-parse probe file");
  file.close();
  bool loaded = false;
  try {
    TLevelReaderP reader(TFilePath(path.toStdWString()));
    reader->loadInfo();
    loaded = bool(reader->getFrameReader(TFrameId(1))->load());
  } catch (...) {
    loaded = false;
  }
  QFile::remove(path);
  return loaded;
}

// The message the editor's reader fails with when it opens the file, or an
// empty string when it opens it.
QString nativeOpenError(Context& context, const QByteArray& bytes) {
  const QString path = context.scratchDirectory() + "/meta-open.tzm";
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Cannot write the open probe file");
  file.close();
  QString message;
  try {
    TLevelReaderP reader(TFilePath(path.toStdWString()));
    reader->loadInfo();
  } catch (const TException& error) {
    message = QString::fromStdWString(error.getMessage());
  }
  QFile::remove(path);
  return message;
}

// M43: a number the reader cannot read whole (one that overflows a double, or
// has stray letters) fails the open with the number in the message. It was
// read as 0 with a warning, so the file opened with another value and a save
// kept it.
void unreadableNumbersFailTheOpen(Context& context) {
  require(nativeOpenError(context, tzmFile("0.5")).isEmpty() &&
              nativeOpenError(context, tzmFile("5e-1")).isEmpty() &&
              nativeOpenError(context, tzmFile("-0.5")).isEmpty(),
          "A valid number is refused");
  struct Case {
    const char* number;
    const char* reason;
  };
  for (const Case& bad : {Case{"1e999", "number out of range: 1e999"},
                          Case{"-1e999", "number out of range: -1e999"},
                          Case{"1e-999", "number out of range: 1e-999"},
                          Case{"0.5abc", "wrong number: 0.5abc"},
                          Case{"1.2.3", "wrong number: 1.2.3"},
                          Case{"--5", "wrong number: --5"}}) {
    const QString message = nativeOpenError(context, tzmFile(bad.number));
    require(message.contains(bad.reason),
            QString("The number %1 did not fail the open with \"%2\": %3")
                .arg(bad.number, bad.reason, message));
  }
}

// P-M4: the helper pre-parse refuses every file the native loader would drop
// a frame of, misread or recurse on without bound, and admits a valid one.
void preparseRefusesWhatNativeDrops(Context& context) {
  const QByteArray valid = tzmFile("0.5");
  require(
      preparseOutcome(valid) == "parsed" && nativeLoadsFrame(context, valid),
      "A valid tzm file is not admitted");
  const QByteArray outOfRange = tzmFile("7");
  require(!nativeLoadsFrame(context, outOfRange),
          "The native loader keeps an out-of-range frame; P-M4 premise");
  require(preparseOutcome(outOfRange) == "rejected",
          "An out-of-range value passes the pre-parse");
  require(preparseOutcome(tzmFile("nan")) == "rejected" &&
              preparseOutcome(tzmFile("-nan")) == "rejected" &&
              preparseOutcome(tzmFile("1e999")) == "rejected",
          "A non-finite number passes the pre-parse");
  require(preparseOutcome(tzmFile("0.5", QString(), "1")) == "rejected",
          "A version 1 file passes the pre-parse");
  require(
      preparseOutcome(tzmFile("0.5", R"("note": "\u0041", )")) == "rejected",
      "A \\u escape passes the pre-parse");
  const QString deep = QString("[").repeated(40) + QString("]").repeated(40);
  require(preparseOutcome(tzmFile("0.5", R"("deep": )" + deep + ", ")) ==
              "resource_limit",
          "Deep nesting passes the pre-parse");
  const QByteArray untyped =
      QByteArray(valid).replace(R"("type": "assistantLine")", R"("type": "")");
  require(preparseOutcome(untyped) == "rejected",
          "An object without a type passes the pre-parse");
  const QByteArray unknown = QByteArray(valid).replace(
      R"("type": "assistantLine")", R"("type": "futureType")");
  require(preparseOutcome(unknown) == "parsed",
          "An unknown type is refused instead of kept");
  require(preparseOutcome(QByteArray(Meta::MaxFileBytes + 1, ' ')) ==
              "resource_limit",
          "A file over 4 MiB passes the pre-parse");
}

// A META drawing is published as its tzm file reopens it: the clone of a
// drawing holding a 17-digit number holds the 12 digits the file keeps, so a
// saved package reopens to the clone as it was.
void clonesAreCanonicalAsTheFileReopens(Dispatcher& dispatcher,
                                        const MetaFixture& fixture) {
  TMetaObjectP object(new TMetaObject("futureAssistantType"));
  object->data()["anything"].setDouble(0.12345678901234567);
  fixture.native->setFrame(TFrameId(1), Meta::drawingOf({object}));
  require(firstObject(fixture.native->getFrame(TFrameId(1), false))
                  .data()["anything"]
                  .getDouble() == 0.12345678901234567,
          "The 17-digit number was shortened before the clone");
  const QJsonObject cloned = request(
      dispatcher, "drawing.clone",
      {{"level_id", fixture.level},
       {"drawing_id", one()},
       {"destination_drawing_id", QJsonObject{{"number", 2}, {"suffix", ""}}}},
      *fixture.document);
  require(cloned.contains("result"),
          "drawing.clone failed: " +
              QString::fromUtf8(QJsonDocument(cloned).toJson()));
  const TImageP copy = fixture.native->getFrame(TFrameId(2), false);
  require(firstObject(copy).data()["anything"].getDouble() == 0.123456789012,
          "A cloned META drawing was published with digits its file loses");
}

// An owner whose change callback reads its own data, as the assistant handlers
// do with their points.
class ReadingOwner final : public TVariantOwner {
public:
  TVariant data;
  bool reading = false;
  ReadingOwner() : data(*this) {}
  void onVariantChanged(const TVariant&) override {
    if (reading) return;
    reading = true;
    data["points"];
    reading = false;
  }
};

// Loading a META object assigns its stored map over data the handler already
// touched. libc++ reuses a map's elements on assignment, and each element's
// assignment called the owner back while the map was half rebuilt, so the
// callback inserted a second, empty "points" (macOS "duplicate key: points").
void assignedMapsKeepOneEntryPerKey() {
  ReadingOwner owner;
  owner.data["points"];
  TVariant loaded;
  loaded["enabled"].setBool(true);
  loaded["points"]["a"]["x"].setDouble(1);
  owner.data = loaded;
  require(owner.data.getMap().size() == 2,
          "An assigned map holds a key twice or lost one");
  require(owner.data["points"].getType() == TVariant::Map &&
              owner.data["points"].contains("a") &&
              owner.data["points"]["a"]["x"].getDouble() == 1,
          "The assigned points were replaced by the callback's empty entry");
  // A variant assigned a part of itself keeps that part's value.
  TVariant self;
  self["inner"]["value"].setDouble(2);
  self = self["inner"];
  require(self.contains("value") && self["value"].getDouble() == 2,
          "A variant assigned a part of itself lost it");
}

}  // namespace

void runAutomationMetaTests(Context& context) {
  Dispatcher dispatcher(context);
  assignedMapsKeepOneEntryPerKey();
  typesRegisterInTheWorker(dispatcher);
  tzmWriterReportsWriteFailure(context);
  metaDigestIsCanonical();
  metaRoundTripIsAFixedPoint(context);
  builtObjectsAreEditable();
  metaDrawingsCountTheirFileSize();
  preparseRefusesWhatNativeDrops(context);
  unreadableNumbersFailTheOpen(context);
  MetaFixture fixture = metaFixture(context, dispatcher);
  foreignObjectsArePreserved(dispatcher, fixture);
  chainIsBounded(dispatcher, fixture);
  clonesAreCanonicalAsTheFileReopens(dispatcher, fixture);
  context.removeDocument(fixture.document->id);
}

}  // namespace GroundzeroAutomation
