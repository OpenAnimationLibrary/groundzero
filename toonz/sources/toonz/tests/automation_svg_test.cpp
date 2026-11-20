#include "automation_svg.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>
#include <string>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error("svg: " + message);
}

QString writeSvg(const QTemporaryDir& folder, const QByteArray& text) {
  const QString path = QDir(folder.path()).filePath("scan.svg");
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(text) == text.size(),
          "cannot write the fixture");
  return path;
}

QString refusal(const QTemporaryDir& folder, const QByteArray& text) {
  try {
    scanSvg(writeSvg(folder, text));
  } catch (const Error& error) {
    return error.code + ":" + error.details.value("reason").toString();
  }
  return "accepted";
}

QByteArray svg(const QByteArray& body, const QByteArray& root = "") {
  return "<svg xmlns=\"http://www.w3.org/2000/svg\" " + root + ">" + body +
         "</svg>";
}

// What the native reader drops is named before it runs; what would overrun
// its buffers never reaches it.
void preScanNamesLossesAndRefusesOverruns() {
  QTemporaryDir folder;
  const SvgScan plain =
      scanSvg(writeSvg(folder, svg("<path d=\"M0 0 L1 1\" fill=\"red\"/>")));
  require(plain.losses.isEmpty() && plain.elements == 2,
          "a plain path reported losses");
  const SvgScan rich = scanSvg(writeSvg(
      folder, svg("<defs><linearGradient id=\"g\"/></defs>"
                  "<g><text>hi</text><path d=\"M0 0\" fill=\"url(#g)\" "
                  "style=\"display: none\"/><image width=\"50%\"/></g>")));
  require(rich.losses ==
              QStringList({"gradients", "group_hierarchy", "hidden_elements",
                           "images", "paint_servers", "percentages", "text"}),
          "the losses of a rich SVG were not all named: " +
              rich.losses.join(",").toStdString());
  require(
      refusal(folder, svg("<path id=\"" + QByteArray(60, 'a') +
                          "\" d=\"M0 0\"/>")) == "invalid_asset:id_too_long",
      "a long id reached the native reader");
  require(refusal(folder, svg("", "width=\"10" + QByteArray(20, 'm') + "\"")) ==
              "invalid_asset:unit_too_long",
          "a long unit reached the native reader");
  require(refusal(folder, "<html/>") == "invalid_asset:not_svg",
          "a non-SVG root was accepted");
  require(refusal(folder, "<svg><path>") == "invalid_asset:malformed",
          "malformed XML was accepted");
  QByteArray deep;
  for (int level = 0; level < 70; ++level) deep += "<g>";
  for (int level = 0; level < 70; ++level) deep += "</g>";
  require(refusal(folder, svg(deep)) == "resource_limit:",
          "65 levels of nesting were accepted");
}

}  // namespace

void runAutomationSvgTests(Context&) {
  preScanNamesLossesAndRefusesOverruns();
  std::cout << "automation-svg-test: pre-scan losses and bounds PASS"
            << std::endl;
}

}  // namespace GroundzeroAutomation
