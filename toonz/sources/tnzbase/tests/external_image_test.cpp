// Groundzero portable integration check. Use a trusted executable.
#include "texternfx.h"
#include "tdoubleparam.h"
#include "tparamcontainer.h"
#include <algorithm>
#include "texception.h"
#include "trenderer.h"
#include "tnzimage.h"
#include "tstream.h"
#include "tthread.h"
#include "ttile.h"
#include <QGuiApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QSaveFile>
#include <cstdio>

namespace {
class ExternalImageFixture final : public TBaseRasterFx {
  FX_DECLARATION(ExternalImageFixture)
public:
  bool canHandle(const TRenderSettings &, double) override { return true; }
  bool doGetBBox(double, TRectD &box, const TRenderSettings &) override {
    box = TRectD(0, 0, 8, 8);
    return true;
  }
  void doCompute(TTile &tile, double, const TRenderSettings &) override {
    TRaster32P raster = tile.getRaster();
    raster->fill(TPixel32(18, 52, 86, 255));
  }
};
FX_IDENTIFIER(ExternalImageFixture, "groundzeroExternalImageFixture")

void publicCompute(TRasterFx& effect, TTile& tile, int frame) {
  TRenderer renderer(1);
  renderer.enablePrecomputing(false);
  const auto id = TRenderer::buildRenderId();
  renderer.install(id);
  renderer.declareRenderStart(id);
  renderer.declareFrameStart(frame);
  try {
    effect.compute(tile, frame, TRenderSettings());
  } catch (...) {
    renderer.declareFrameEnd(frame);
    renderer.declareRenderEnd(id);
    renderer.uninstall();
    throw;
  }
  renderer.declareFrameEnd(frame);
  renderer.declareRenderEnd(id);
  renderer.uninstall();
}

bool checkPixels(TExternalProgramFx *fx, bool gmic, int gain = 0) {
  TFxP source = new ExternalImageFixture();
  if (!fx || !fx->getInputPort("src")) return false;
  fx->connect("src", source.getPointer());
  TRaster32P raster(8, 8);
  TTile tile(raster);
  publicCompute(*fx, tile, gain == 2 ? 9 : 0);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x) {
      const auto pixel = raster->pixels(y)[x];
      if (pixel.r != (gain ? 18 * gain : gmic ? 86 : 237) || pixel.g != (gain ? 52 * gain : gmic ? 52 : 203) ||
          pixel.b != (gain ? 86 * gain : gmic ? 18 : 169) || pixel.m != 255)
        return false;
    }
  fx->disconnect("src");
  return true;
}

int run(const QString &program, bool gmic, bool install, bool gain) {
  QFileInfo exe(program);
  if (!exe.isAbsolute() || !exe.isFile() || !exe.isExecutable()) return 2;
  const QString folder = QGuiApplication::applicationDirPath() + "/plugins/externFxs";
  if (!QDir().mkpath(folder)) return 3;
  const QString id = gain ? (gmic ? "GmicGain" : "MagickGain") : gmic ? "GmicSwapRB" : "ImageMagickNegate";
  const QString name = install ? id : id + "Test";
  const QString recipe = gain
      ? (gmic ? "$src -split c -mul[0-2] $Gain -append c -o $out"
              : "$src -channel RGB -evaluate Multiply $Gain +channel PNG32:$out")
      : gmic ? "$src -split c -reverse[0-2] -append c -o $out"
                              : "$src -channel RGB -negate +channel PNG32:$out";
  QFile xml(folder + "/" + name + ".xml");
  if (!xml.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return 4;
  struct Cleanup {
    QFile &file;
    bool keep;
    ~Cleanup() { if (!keep) file.remove(); }
  } cleanup{xml, false};
  auto data = QString(
      "<externFx>\n"
      "  <executable path=\"%1\" launch=\"direct\" args=\"%2\"/>\n"
      "  <inport name=\"src\" ext=\"png\"/>\n"
      "  <outport name=\"out\" ext=\"png\"/>\n"
      "</externFx>\n").arg(QDir::fromNativeSeparators(exe.absoluteFilePath()).toHtmlEscaped(), recipe).toUtf8();
  if (gain) {
    data.replace("<externFx>", "<externFx menu=\"true\">");
    data.replace("</externFx>", "<param name=\"Gain\" type=\"double\" default=\"1\" min=\"0\" max=\"3\" step=\"0.1\"/>\n</externFx>");
  }
  // Use the same temporary declaration without launching another program.
  if (gain && !install && !gmic) {
    auto rejected = [&](const QByteArray &bad) {
      if (xml.write(bad) != bad.size()) return false;
      xml.close();
      std::vector<std::string> names;
      TExternFx::getNames(names);
      return std::find(names.begin(), names.end(), name.toStdString()) ==
                 names.end() &&
             xml.open(QIODevice::WriteOnly | QIODevice::Truncate);
    };
    if (!rejected(QByteArray(data).replace("$Gain", "$Typo")) ||
        !rejected(QByteArray(data).replace("<outport ", "<inport ")) ||
        !rejected(QByteArray(data).replace("<param ", "<outport ext=\"png\" ")))
      return 23;
  }
  if (xml.write(data) != data.size() || !xml.flush()) return 5;
  xml.close();
  TFxP fx = TExternFx::create(name.toStdString());
  auto *node = dynamic_cast<TExternalProgramFx *>(fx.getPointer());
  if (!node) return 20;
  if (gain) {
    std::vector<std::string> names;
    TExternFx::getNames(names);
    if (std::find(names.begin(), names.end(), name.toStdString()) == names.end())
      return 21;
    auto *param = dynamic_cast<TDoubleParam *>(node->getParams()->getParam("Gain"));
    if (!param || param->getDefaultValue() != 1) return 22;
    param->setValue(0, 1);
    param->setValue(9, 2);
  }
  auto verify = [=](TExternalProgramFx *fx) {
    if (!gain) return checkPixels(fx, gmic);
    return checkPixels(fx, gmic, 1) && checkPixels(fx, gmic, 2);
  };
  if (!verify(node)) return 6;
  std::printf("PASS %s: 64 transformed pixels\n", qPrintable(id));
  QTemporaryDir tmp;
  if (!tmp.isValid()) return 7;
  const TFilePath path((tmp.path() + "/effect.xml").toStdWString());
  {
    TOStream out(path);
    out.openChild("fixture");
    node->saveData(out);
    out.closeChild();
    if (!out.checkStatus()) return 8;
  }
  TFxP loaded = new TExternalProgramFx();
  auto *copy = dynamic_cast<TExternalProgramFx *>(loaded.getPointer());
  {
    TIStream in(path);
    std::string tag;
    if (!in.openChild(tag) || tag != "fixture") return 9;
    copy->loadData(in);
    in.closeChild();
  }
  if (!verify(copy)) return 10;
  TFxP clone = copy->clone(false);
  if (!verify(dynamic_cast<TExternalProgramFx *>(clone.getPointer()))) return 11;
  std::puts("PASS saveData/loadData and clone");
  if (install) {
    // Opt-in for the portable test copy only. Do not touch global profiles.
    const QString menu = QGuiApplication::applicationDirPath() +
                         "/portablestuff/profiles/layouts/fxs/fxs.lst";
    QFile original(menu);
    if (!original.open(QIODevice::ReadOnly)) return 13;
    auto bytes = original.readAll();
    if (original.error() != QFileDevice::NoError) return 13;
    original.close();
    const QByteArray entry = "_ext_" + id.toUtf8();
    const int pos = bytes.lastIndexOf("</fxs>");
    if (pos < 0 || bytes.contains(entry)) return 14;
    if (!QFile::copy(menu, menu + ".before-" + id)) return 15;
    const int group = bytes.lastIndexOf("</External>");
    if (group >= 0)
      bytes.insert(group, "  " + entry + "\n  ");
    else
      bytes.insert(pos, "  <External>\n    " + entry + "\n  </External>\n");
    QSaveFile updated(menu);
    if (!updated.open(QIODevice::WriteOnly) ||
        updated.write(bytes) != bytes.size() || !updated.commit()) return 16;
    std::printf("Installed %s in the portable menu.\n", entry.constData());
  }
  cleanup.keep = install;
  return 0;
}
}  // namespace

int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  const auto args = app.arguments();
  if ((args.size() != 3 && !(args.size() == 4 && args.at(3) == "--install")) ||
      (args.at(1) != "imagemagick" && args.at(1) != "gmic"))
    return 1;
  try {
    TThread::init();
    initImageIo();
    TRenderer::initialize();
    // The explicit CLI invocation authorizes only this process, never the editor.
    TExternalProgramPolicy::setAllowed(true);
    const bool gmic = args.at(1) == "gmic";
    const int status = run(args.at(2), gmic, false, true);
    if (status) return status;
    return run(args.at(2), gmic, args.size() == 4, false);
  } catch (const TException &e) {
    std::fprintf(stderr, "External FX: %s\n", qPrintable(QString::fromStdWString(e.getMessage())));
  } catch (...) {
    std::fputs("Unexpected External FX exception\n", stderr);
  }
  return 12;
}
