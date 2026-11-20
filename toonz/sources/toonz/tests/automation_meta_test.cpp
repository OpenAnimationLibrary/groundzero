#include "automation.h"
#include "automation_dispatch.h"
#include "automation_drawing_digest.h"
#include "automation_meta.h"

#include "tlevel_io.h"
#include "tmetaimage.h"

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

}  // namespace

void runAutomationMetaTests(Context& context) {
  Dispatcher dispatcher(context);
  typesRegisterInTheWorker(dispatcher);
  tzmWriterReportsWriteFailure(context);
  metaDigestIsCanonical();
  metaRoundTripIsAFixedPoint(context);
}

}  // namespace GroundzeroAutomation
