// Exercise the production FX directly with a deterministic raster source. This
// target intentionally does not link tnzstdfx: it compiles the same FX source.
#include "../lut3dbakefx.cpp"
#include "tparamcontainer.h"
#include "tstream.h"
#include "tfilepath.h"
#include "toonz/sceneresources.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"

#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>
#include <QFile>
#include <QTextStream>

#include <future>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}
void expectClose(float actual, float expected, float tolerance = 0.00002f) {
  require(std::fabs(actual - expected) <= tolerance, "Unexpected LUT result");
}
void writeFile(const QString &path, const QString &contents) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly | QIODevice::Text), "Write failed");
  QTextStream stream(&file);
  stream << contents;
}
QString cube(int size, int look = 0, const QString &domain = QString()) {
  QString result;
  QTextStream stream(&result);
  stream << "TITLE \"LUT Bake regression fixture\"\nLUT_3D_SIZE " << size
         << "\n"
         << domain;
  for (int b = 0; b < size; ++b)
    for (int g = 0; g < size; ++g)
      for (int r = 0; r < size; ++r) {
        float rr = float(r) / (size - 1), gg = float(g) / (size - 1),
              bb = float(b) / (size - 1);
        if (look == 1) {
          rr *= gg;
          gg = 0.2f + 0.5f * gg;
          bb = 1.0f - bb;
        }
        if (look == 2) {
          rr = 1.0f - rr;
          gg = 1.0f - gg;
          bb = 1.0f - bb;
        }
        if (look == 3) {
          rr = -1.0f;
          gg = 2.0f;
          bb = 0.5f;
        }
        stream << rr << " " << gg << " " << bb << "\n";
      }
  return result;
}
void setPath(Lut3DBakeFx &fx, const QString &path) {
  TStringParamP param = TParamP(fx.getParams()->getParam("lutFile"));
  require(bool(param), "Missing LUT file parameter");
  param->setValue(path.toStdWString());
}
class Source final : public TStandardRasterFx {
  TRasterP m_raster;

public:
  explicit Source(const TRasterP &raster) : m_raster(raster) {}
  const TPersistDeclaration *getDeclaration() const override { return nullptr; }
  bool canHandle(const TRenderSettings &, double) override { return true; }
  bool doGetBBox(double, TRectD &bbox, const TRenderSettings &) override {
    bbox = TRectD(0, 0, m_raster->getLx(), m_raster->getLy());
    return true;
  }
  std::string getAlias(double, const TRenderSettings &) const override {
    return "lut-test-source";
  }
  void compute(TTile &tile, double, const TRenderSettings &) override {
    tile.getRaster()->copy(m_raster);
  }
  void doCompute(TTile &tile, double frame,
                 const TRenderSettings &ri) override {
    compute(tile, frame, ri);
  }
};
void connectSource(Lut3DBakeFx &fx, const TRasterP &raster) {
  fx.getInputPort(0)->setFx(new Source(raster));
}
void testParser(const QString &path) {
  QString error;
  for (int size : {2, 3, 17}) {
    writeFile(path, cube(size, 1));
    Lut3D lut;
    require(lut.load(path, &error), "Cube load failed");
    for (int i = 0; i < 100; ++i) {
      float r = float(i) / 99, g = float((i * 37) % 100) / 99,
            b        = float((i * 59) % 100) / 99;
      const float er = r * g, eg = 0.2f + 0.5f * g, eb = 1.0f - b;
      lut.convert(r, g, b);
      expectClose(r, er);
      expectClose(g, eg);
      expectClose(b, eb);
    }
  }
  writeFile(path, cube(2, 0, "DOMAIN_MIN -1 0 2\nDOMAIN_MAX 1 2 6\n"));
  Lut3D lut;
  require(lut.load(path), "Domain load failed");
  float r = 0, g = 0.5f, b = 5;
  lut.convert(r, g, b);
  expectClose(r, 0.5f);
  expectClose(g, 0.25f);
  expectClose(b, 0.75f);
  r = -10;
  g = 10;
  b = 1;
  lut.convert(r, g, b);
  expectClose(r, 0);
  expectClose(g, 1);
  expectClose(b, 0);
  writeFile(path, cube(2, 0, "LUT_3D_INPUT_RANGE -1 1\n"));
  require(lut.load(path), "Range load failed");
  r = g = b = 0;
  lut.convert(r, g, b);
  expectClose(r, 0.5f);
  writeFile(
      path,
      cube(2, 0, "DOMAIN_MIN -3e38 -3e38 -3e38\nDOMAIN_MAX 3e38 3e38 3e38\n"));
  require(lut.load(path), "Wide domain load failed");
  r = g = b = 0;
  lut.convert(r, g, b);
  expectClose(r, 0.5f);
  writeFile(path, cube(2));
  require(lut.load(path), "Identity load failed");
  r = std::numeric_limits<float>::quiet_NaN();
  g = std::numeric_limits<float>::infinity();
  b = -g;
  lut.convert(r, g, b);
  expectClose(r, 0);
  expectClose(g, 1);
  expectClose(b, 0);

  const QStringList invalid = {
      "LUT_3D_SIZE 2\n0 0 0\n",
      "LUT_3D_SIZE 1000000\n",
      "LUT_1D_SIZE 2\n",
      "LUT_3D_SIZE 2\nNaN 0 0\n",
      cube(2, 0, "DOMAIN_MIN 1 0 0\nDOMAIN_MAX 1 1 1\n"),
      cube(2) + "0 0 0\n"};
  for (const QString &text : invalid) {
    writeFile(path, text);
    error.clear();
    require(!lut.load(path, &error) && !error.isEmpty() && !lut.isValid(),
            "Malformed LUT accepted or stale data retained");
  }
  require(!lut.load(path + ".missing", &error), "Missing file accepted");
}
void test3dl(const QString &path) {
  const QString header = "3DMESH\nMesh 1 16\n";
  QString table;
  QTextStream stream(&table);
  for (int r = 0; r < 3; ++r)
    for (int g = 0; g < 3; ++g)
      for (int b = 0; b < 3; ++b)
        stream << qRound(r * 65535.0 / 2) << " " << qRound(g * 65535.0 / 2)
               << " " << qRound(b * 65535.0 / 2) << "\n";
  Lut3D lut;
  const QString identity  = header + "0 512 1023\n" + table;
  const QStringList valid = {
      identity,
      header + "0 127 255\n" + table,
      header + "0 2048 4095\n" + table,
      header + "0 32768 65535\n" + table,
      // Allow one code value of rounding in the endpoint and midpoint.
      header + "0 510 1022\n" + table,
      header + "0 513 1024\n" + table,
      identity + "LUT8\n",
      identity + "# footer\nLUT8\n\ngamma 1.0\n# end\n",
  };
  for (const QString &text : valid) {
    writeFile(path, text);
    require(lut.load(path), "3dl load failed");
    float r = 0.25f, g = 0.5f, b = 0.75f;
    lut.convert(r, g, b);
    expectClose(r, 0.25f);
    expectClose(g, 0.5f);
    expectClose(b, 0.75f);
  }

  const auto reject = [&](const QString &text, const QString &reason) {
    writeFile(path, text);
    QString error;
    require(!lut.load(path, &error) && !lut.isValid(),
            "Invalid 3dl accepted or stale data retained");
    if (!error.contains(reason))
      throw std::runtime_error(QString("Expected '%1' in 3dl diagnostic: %2")
                                   .arg(reason, error)
                                   .toStdString());
  };
  reject("0 512 1023\n" + table, "Flame");
  reject(header + "0 1023\n" + table, "wrong size");
  for (const char *grid :
       {"0 x 1023", "-1 512 1023", "0 0 1023", "0 1024 1023"})
    reject(header + grid + "\n" + table, "strictly increasing");
  reject(header + "1 512 1023\n" + table, "full-range");
  reject(header + "0 510 1021\n" + table, "full-range");
  reject(header + "0 513 1023\n" + table, "Nonuniform");
  reject(identity + "0 0 0\n", "after the .3dl color table");
  reject(identity + "gamma 1\n", "after the .3dl color table");
  reject(identity + "LUT8\ngamma 2.2\n", "Only gamma 1");
  reject(identity + "LUT8\ngamma NaN\n", "Only gamma 1");
  reject(identity + "LUT8\ngamma 1\n0 0 0\n", "after the .3dl footer");
}
template <class PIXEL>
void testRaster(const QString &path) {
  const float max = float(PIXEL::maxChannelValue);
  TRasterPT<PIXEL> input(8, 1), output(8, 1);
  for (int i = 0; i < 8; ++i) {
    const int a         = qRound(max * i / 7.0f);
    input->pixels(0)[i] = PIXEL(a / 2, a / 4, a * 3 / 4, a);
  }
  Lut3DBakeFx fx;
  connectSource(fx, input);
  setPath(fx, path);
  TTile tile;
  tile.setRaster(output);
  TRenderSettings ri;
  writeFile(path, cube(2, 1));
  fx.doCompute(tile, 0, ri);
  for (int i = 1; i < 8; ++i) {
    const PIXEL &src = input->pixels(0)[i], &dst = output->pixels(0)[i];
    expectClose(float(dst.r), float(src.r) * float(src.g) / src.m, 1.0f);
    expectClose(float(dst.g), 0.2f * src.m + 0.5f * src.g, 1.0f);
    expectClose(float(dst.b), float(src.m - src.b), 1.0f);
    require(dst.m == src.m, "Alpha changed");
  }
  require(output->pixels(0)[0].m == 0 && output->pixels(0)[0].r == 0,
          "Transparent pixel changed");
  setPath(fx, QString());
  fx.doCompute(tile, 0, ri);
  for (int i = 0; i < 8; ++i)
    require(input->pixels(0)[i] == output->pixels(0)[i],
            "Empty path did not bypass");
}
void testFloatAndReload(const QString &path) {
  TRasterFP input(1, 1), output(1, 1);
  auto &src = input->pixels(0)[0];
  src.r     = 0.25f;
  src.g     = 0.125f;
  src.b     = 0.375f;
  src.m     = 0.5f;
  Lut3DBakeFx fx;
  connectSource(fx, input);
  setPath(fx, path);
  writeFile(path, cube(2, 1));
  TTile tile;
  tile.setRaster(output);
  TRenderSettings ri;
  ri.m_bpp = 128;
  fx.doCompute(tile, 0, ri);
  expectClose(output->pixels(0)[0].r, 0.0625f);
  expectClose(output->pixels(0)[0].g, 0.1625f);
  expectClose(output->pixels(0)[0].b, 0.125f);
  expectClose(output->pixels(0)[0].m, 0.5f);
  require(!fx.toBeComputedInLinearColorSpace(true, true),
          "LUT sampled in linear RGB");
  const auto oldAlias = fx.getAlias(0, ri);
  writeFile(path, cube(2, 2) + "# changed file size\n");
  require(oldAlias != fx.getAlias(0, ri), "Stale render cache alias");
  fx.doCompute(tile, 0, ri);
  expectClose(output->pixels(0)[0].r, 0.25f);
  expectClose(output->pixels(0)[0].g, 0.375f);
  writeFile(path, cube(2, 3) + "# clipping fixture\n");
  fx.doCompute(tile, 0, ri);
  expectClose(output->pixels(0)[0].r, 0);
  expectClose(output->pixels(0)[0].g, 0.5f);
  expectClose(output->pixels(0)[0].b, 0.25f);
  std::vector<std::future<void>> tasks;
  for (int i = 0; i < 8; ++i)
    tasks.push_back(std::async(std::launch::async, [&]() {
      TRasterFP raster(1, 1);
      TTile t;
      t.setRaster(raster);
      fx.doCompute(t, 0, ri);
      expectClose(raster->pixels(0)[0].g, 0.5f);
    }));
  for (auto &task : tasks) task.get();
  const auto validAlias = fx.getAlias(0, ri);
  require(QFile::remove(path), "Could not remove fixture");
  require(validAlias != fx.getAlias(0, ri), "Missing LUT kept cached alias");
  bool failed = false;
  try {
    fx.doCompute(tile, 0, ri);
  } catch (const TException &) {
    failed = true;
  }
  require(failed, "Missing LUT silently rendered");
}
void testPersistence(const QString &file, const QString &lutPath) {
  {
    Lut3DBakeFx fx;
    setPath(fx, lutPath);
    TOStream os(TFilePath(file.toStdWString()));
    // The pointer overload includes the type tag used by the factory on load.
    os << &fx;
  }
  TIStream is(TFilePath(file.toStdWString()));
  TPersist *loaded = nullptr;
  is >> loaded;
  std::unique_ptr<TPersist> owner(loaded);
  auto *fx = dynamic_cast<Lut3DBakeFx *>(loaded);
  require(fx != nullptr, "FX type failed to reload");
  TFilePathParamP path = TParamP(fx->getParams()->getParam("lutFile"));
  require(path && path->getFileFilter() == "3D LUT files (*.cube *.3dl)",
          "Reload lost the LUT file field or its filter");
  require(path->getValue() == lutPath.toStdWString(),
          "LUT path did not persist");
}

// A scene names its LUT with an alias of the project or the scene folder, as a
// package the worker saved does ($scenefolder/resources/look.cube). The scene
// builder decodes it on the render clone; the effect must read the decoded
// file, and keep the coded path it is saved with.
std::shared_ptr<TProject> makeProject(const QString &root) {
  auto project = std::make_shared<TProject>();
  for (const char *folder : {"extras", "scenes"}) {
    const QString path = root + "/" + folder;
    require(QDir().mkpath(path), "Could not create a project folder");
    project->setFolder(folder, TFilePath(path));
  }
  return project;
}
TRasterFP renderPixel(Lut3DBakeFx &fx) {
  TRasterFP output(1, 1);
  TTile tile;
  tile.setRaster(output);
  TRenderSettings ri;
  ri.m_bpp = 128;
  fx.doCompute(tile, 0, ri);
  return output;
}
// Give two different files exactly the same revision on purpose. A fresh
// load would see the second file, while a render clone must reuse its snapshot.
void testCloneCache(const QString &path) {
  TRasterFP input(1, 1);
  input->pixels(0)[0] = TPixelF(0.25f, 0.125f, 0.375f, 0.5f);
  Lut3DBakeFx original;
  setPath(original, path);
  connectSource(original, input);
  const auto cloneFx = [&]() {
    TFxP owner = original.clone(false);
    auto *fx   = dynamic_cast<Lut3DBakeFx *>(owner.getPointer());
    require(fx != nullptr, "Missing render clone");
    connectSource(*fx, input);
    return owner;
  };
  const auto renderClone = [&]() {
    TFxP owner = cloneFx();
    return renderPixel(*static_cast<Lut3DBakeFx *>(owner.getPointer()));
  };
  const auto assignRevision = [&](const QString &contents) {
    writeFile(path, contents);
    QFile file(path);
    require(
        file.open(QIODevice::ReadWrite) &&
            file.setFileTime(QDateTime::fromMSecsSinceEpoch(1600000000000LL),
                             QFileDevice::FileModificationTime),
        "Could not set the fixture revision");
  };

  const QString inverted = cube(2, 2);
  QString invalid        = inverted;
  invalid.replace("LUT_3D_SIZE", "BAD_3D_SIZE");
  assignRevision(inverted);
  expectClose(renderPixel(original)->pixels(0)[0].g, 0.375f);
  assignRevision(invalid);
  expectClose(renderClone()->pixels(0)[0].g, 0.375f);

  // A changed revision must discard the old success. The error, too, must
  // survive cloning, but must not prevent recovery once the file changes.
  const auto failure = [&]() -> std::wstring {
    try {
      renderClone();
    } catch (const TException &e) {
      return e.getMessage();
    }
    throw std::runtime_error("A failed LUT revision unexpectedly rendered");
  };
  assignRevision(invalid + "# v2\n");
  const auto error = failure();
  require(error.find(L"BAD_3D_SIZE") != std::wstring::npos,
          "Missing original LUT diagnostic");
  assignRevision(inverted + "# v2\n");
  require(failure() == error, "Render clone did not reuse the cached failure");
  writeFile(path, cube(2) + "# repaired\n");
  expectClose(renderClone()->pixels(0)[0].g, 0.125f);
}
void testDecodedScenePath(const QString &root) {
  auto project = makeProject(root + "/project");
  ToonzScene scene;
  scene.setProject(project);
  scene.setScenePath(project->getScenesPath() + "test.tnz");
  // Inverts the colors: the premultiplied (.25, .125, .375, .5) becomes
  // (.25, .375, .125, .5)
  writeFile(root + "/project/scenes/look.cube", cube(2, 2));
  writeFile(root + "/project/extras/look.cube", cube(2, 2));
  TRasterFP input(1, 1);
  input->pixels(0)[0] = TPixelF(0.25f, 0.125f, 0.375f, 0.5f);

  for (const QString &coded :
       {QString("$scenefolder/look.cube"), QString("+extras/look.cube")}) {
    Lut3DBakeFx original;
    connectSource(original, input);
    setPath(original, coded);
    require(original.filePath() == TFilePath(coded.toStdWString()),
            "The effect lost its coded path");
    bool failed = false;
    try {
      renderPixel(original);
    } catch (const TException &) {
      failed = true;
    }
    require(failed, "An undecoded alias was read as a file name");

    TFxP owner = original.clone(false);
    auto *clone = dynamic_cast<Lut3DBakeFx *>(owner.getPointer());
    require(clone != nullptr, "The render clone is not a LUT bake");
    connectSource(*clone, input);
    resolveSceneFxResources(clone, &scene);
    const TRasterFP baked = renderPixel(*clone);
    expectClose(baked->pixels(0)[0].r, 0.25f);
    expectClose(baked->pixels(0)[0].g, 0.375f);
    expectClose(baked->pixels(0)[0].b, 0.125f);
    require(clone->filePath() == TFilePath(coded.toStdWString()),
            "Resolving a render clone changed the path it is saved with");
    require(original.filePath() == clone->filePath(),
            "Resolving a render clone changed the original");

    // The decoded path serves the render clone's own clones, and the path as
    // written serves a path changed after the decoding
    TFxP second = clone->clone(false);
    auto *again = dynamic_cast<Lut3DBakeFx *>(second.getPointer());
    connectSource(*again, input);
    expectClose(renderPixel(*again)->pixels(0)[0].g, 0.375f);
    const QString plain = root + "/plain.cube";
    writeFile(plain, cube(2));
    setPath(*again, plain);
    expectClose(renderPixel(*again)->pixels(0)[0].g, 0.125f);
  }
}
}  // namespace
int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  QTemporaryDir dir;
  try {
    require(dir.isValid(), "Temporary directory unavailable");
    const QString path =
        dir.filePath(QString::fromUtf8("LUT \xe8\x89\xb2.cube"));
    testParser(path);
    test3dl(dir.filePath("identity.3dl"));
    testRaster<TPixel32>(path);
    testRaster<TPixel64>(path);
    testFloatAndReload(path);
    testPersistence(dir.filePath("bake.fx"), path);
    testCloneCache(dir.filePath("revision.cube"));
    testDecodedScenePath(dir.path());
    std::cout
        << "PASS: LUT formats, domains, interpolation, invalid files, "
           "8/16/float RGB, alpha, cache reload, concurrency, persistence and "
           "scene-relative paths\n";
    return 0;
  } catch (const TException &e) {
    std::cerr << "FAIL: "
              << QString::fromStdWString(e.getMessage()).toStdString() << "\n";
  } catch (const std::exception &e) {
    std::cerr << "FAIL: " << e.what() << "\n";
  }
  return 1;
}
