// The brush preset files of the editor (brush_vector.txt,
// brush_toonzraster.txt and brush_raster.txt in the configuration folder)
// are read and written through the three Brush tools exactly as the editor
// does it: the tools load them when their options are first asked for, the
// "Preset:" option applies a preset, and the commands of the Brush Preset
// panel add and remove one, which rewrites the whole file.
//
//   brushpreset_test <data folder>            compare
//   brushpreset_test <data folder> --update   record expected/
//
// The data folder is tnztools/tests/brushpreset. input/ holds the three
// preset files the tools start from: presets written by the editor, and
// older and damaged records. expected/ holds what the tools read from them
// and every file after a removal and after additions, byte for byte.
//
// The same records and managers are exported for callers without a tool
// (tools/brushpresetdata.h). expected/resaved holds each input file read and
// written back by its manager, and expected/records.txt each record read into
// a record of its own.

#include "../brushstroke/harness.h"

#include "tools/brushpresetdata.h"
#include "toonz/imagestyles.h"
#include "toonzqt/brushpresetbridge.h"
#include "toonzqt/menubarcommand.h"
#include "tenv.h"
#include "timagecache.h"
#include "tstream.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <iostream>

namespace {

using namespace brushstroke;

// The ids of the Brush Preset panel commands, from toonz/menubarcommandids.h.
const char* const addPresetCommand    = "MI_AddBrushPreset";
const char* const removePresetCommand = "MI_RemoveBrushPreset";

struct Brush {
  const char* name;
  const char* file;
  TXshSimpleLevel* (Fixture::*newLevel)();
};

const Brush brushes[] = {
    {"vector", "brush_vector.txt", &Fixture::newVectorLevel},
    {"toonzraster", "brush_toonzraster.txt", &Fixture::newToonzRasterLevel},
    {"raster", "brush_raster.txt", &Fixture::newFullColorLevel}};

QString configFile(const Brush& brush) {
  return (TEnv::getConfigDir() + brush.file).getQString();
}

QByteArray readFile(const QString& path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "cannot read " + path.toStdString());
  return file.readAll();
}

void writeFile(const QString& path, const QByteArray& bytes) {
  require(QDir().mkpath(QFileInfo(path).path()),
          "cannot create the folder of " + path.toStdString());
  QFile file(path);
  require(file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
              file.write(bytes) == bytes.size(),
          "cannot write " + path.toStdString());
}

// A preset file as the tools wrote it. Its line ends depend on the platform.
QByteArray readPresets(const QString& path) {
  return readFile(path).replace("\r\n", "\n");
}

// The files of the data folder end every line with '$'. The preset files
// have lines that end in spaces, which the repository does not accept in a
// commit; the mark keeps them, and shows where a file ends without a line
// end.
QByteArray readStored(const QString& path) {
  QByteArray stored = readFile(path).replace("\r\n", "\n");
  const bool cut    = !stored.endsWith('\n');
  if (cut) stored += '\n';
  require(stored.count('\n') == stored.count("$\n"),
          "a line does not end with '$' in " + path.toStdString());
  stored.replace("$\n", "\n");
  if (cut) stored.chop(1);
  return stored;
}

void writeStored(const QString& path, QByteArray bytes) {
  const bool cut = !bytes.isEmpty() && !bytes.endsWith('\n');
  bytes.replace("\n", "$\n");
  if (cut) bytes += '$';
  writeFile(path, bytes);
}

std::string describeStyle(TColorStyle* style) {
  if (!style) return "style none";
  const TPixel32 colour = style->getMainColor();
  std::string text = "style tag=" + std::to_string(style->getTagId()) +
                     " brushId=" + style->getBrushIdName() +
                     " colour=" + std::to_string(colour.r) + "," +
                     std::to_string(colour.g) + "," + std::to_string(colour.b) +
                     "," + std::to_string(colour.m) + " params=";
  for (int i = 0; i < style->getParamCount(); ++i) {
    switch (style->getParamType(i)) {
    case TColorStyle::BOOL:
      text += std::to_string(style->getParamValue(TColorStyle::bool_tag(), i));
      break;
    case TColorStyle::INT:
    case TColorStyle::ENUM:
      text += std::to_string(style->getParamValue(TColorStyle::int_tag(), i));
      break;
    case TColorStyle::DOUBLE:
      text += QString::number(
                  style->getParamValue(TColorStyle::double_tag(), i), 'g', 17)
                  .toStdString();
      break;
    default:
      text += "?";
      break;
    }
    text += " ";
  }
  return text;
}

// Every option of the tool, as the options bar would show it.
std::string describeOptions(TTool* tool) {
  std::string text;
  TPropertyGroup* previous = nullptr;
  for (int group = 0; group < 2; ++group) {
    TPropertyGroup* properties = tool->getProperties(group);
    if (!properties || properties == previous) continue;
    previous = properties;
    for (int i = 0; i < properties->getPropertyCount(); ++i) {
      TProperty* property = properties->getProperty(i);
      text += "  " + property->getName() + " = " +
              property->getValueAsString() + "\n";
    }
  }
  return text;
}

std::vector<std::wstring> presetNames(TTool* tool) {
  TEnumProperty* presets = dynamic_cast<TEnumProperty*>(
      tool->getProperties(0)->getProperty("Preset:"));
  require(presets, "the Brush has no Preset option");
  return presets->getRange();
}

// What the tool reads from its preset file: the presets it lists, and the
// options and the style each of them sets.
std::string loadAll(Fixture& f, const Brush& brush) {
  f.begin();
  (f.*brush.newLevel)();
  TTool* tool      = f.useTool("T_Brush");
  std::string text = std::string("brush ") + brush.name + "\n";
  for (const std::wstring& name : presetNames(tool)) {
    f.setStyle(2);
    f.setEnumValue("Preset:", name);
    text += "preset " + QString::fromStdWString(name).toStdString() + "\n" +
            describeOptions(tool) + "  " +
            describeStyle(f.app.getCurrentLevelStyle()) + "\n";
  }
  return text;
}

void removePreset(Fixture& f, const Brush& brush, const wchar_t* name) {
  f.begin();
  (f.*brush.newLevel)();
  f.useTool("T_Brush");
  f.setEnumValue("Preset:", name);
  CommandManager::instance()->execute(removePresetCommand);
}

int addTextureStyle(Fixture& f) {
  TRaster32P texture(4, 4);
  texture->fill(TPixel32(90, 120, 30));
  TTextureStyle* style =
      new TTextureStyle(texture, TFilePath("fixture/weave.png"));
  TPalette* palette = f.level()->getPalette();
  const int id      = palette->addStyle(style);
  palette->getPage(0)->addStyle(id);
  return id;
}

void addPreset(const char* name) {
  BrushPresetBridge::setPendingPresetName(name);
  CommandManager::instance()->execute(addPresetCommand);
}

// Adds two presets to each tool: one made with a plain colour, one with a
// texture style, whose parameters the preset records.
void addPresets(Fixture& f, const Brush& brush) {
  f.begin();
  (f.*brush.newLevel)();
  f.useTool("T_Brush");
  f.setEnumValue("Preset:", L"<custom>");
  const bool vector = std::string(brush.name) == "vector";
  const bool toonz  = std::string(brush.name) == "toonzraster";
  f.setPair("Size", 2, 7.5);
  f.setBool("Pressure", false);
  if (vector) {
    f.setNumber("Accuracy:", 62.5);
    f.setNumber("Smooth:", 3);
    f.setEnum("Draw Order", 1);
    f.setEnum("Paint:", 2);
    f.setBool("Break", true);
    f.setNumber("Fluid Width:", 35);
    f.setEnum("Cap", 2);
    f.setEnum("Join", 0);
    f.setNumber("Miter:", 9);
  } else {
    f.setNumber("Hardness:", 42.5);
    f.setNumber("ModifierSize", -1.25);
    f.setBool("ModifierEraser", true);
    f.setBool("Lock Alpha", true);
    f.setBool("Assistants", false);
  }
  if (toonz) {
    f.setNumber("Smooth:", 4);
    f.setEnum("Draw Order:", 2);
    f.setBool("Pencil", true);
    f.setEnum("ModifierEraserMode", 1);
  }
  if (!vector && !toonz) {
    f.setPair("Opacity", 12.5, 80);
    f.setNumber("ModifierOpacity", 55);
  }
  f.setStyle(1);
  addPreset("Added plain");
  f.setStyle(addTextureStyle(f));
  addPreset("Added texture");
}

// A copy of an input file read and written back by the exported manager.
template <class Manager>
QByteArray resave(const QString& dataDir, const Brush& brush,
                  const QString& folder) {
  const QString copy = folder + "/" + brush.file;
  writeFile(copy, readStored(dataDir + "/input/" + brush.file));
  Manager manager;
  manager.load(TFilePath(copy.toStdWString()));
  manager.save();
  return readPresets(copy);
}

// Every <brush> of an input file read into a record of its own with the
// exported reader, as a caller that must not carry values from one preset to
// the next reads them.
PresetRecords<VectorBrushData> readAll(const TFilePath& fp,
                                       const VectorBrushData*) {
  return readVectorBrushPresets(fp);
}

PresetRecords<BrushData> readAll(const TFilePath& fp, const BrushData*) {
  return readBrushPresets(fp);
}

template <class Data>
std::string readRecords(const QString& dataDir, const Brush& brush,
                        const QString& folder) {
  const QString copy = folder + "/" + brush.file;
  writeFile(copy, readStored(dataDir + "/input/" + brush.file));
  std::string text = std::string("file ") + brush.file + "\n";
  const PresetRecords<Data> read = readAll(TFilePath(copy.toStdWString()),
                                           static_cast<const Data*>(nullptr));
  for (const Data& data : read.records)
    text += "  " + QString::fromStdWString(data.m_name).toStdString() +
            ": size " + QString::number(data.m_min).toStdString() + " to " +
            QString::number(data.m_max).toStdString() + ", style version " +
            std::to_string(data.m_styleInfoVersion) + ", " +
            std::to_string(data.m_snapshotParams.size()) +
            " snapshot parameters\n";
  if (read.damaged) text += "  reading stopped at a damaged record\n";
  return text;
}

struct Outcome {
  QString path;      // below the data folder
  QByteArray bytes;  // what the tools produced
};

void runExported(const QString& dataDir, std::vector<Outcome>& outcomes) {
  QTemporaryDir folder;
  require(folder.isValid(), "cannot create a folder for the resaved files");
  const QString path = folder.path();
  outcomes.push_back(
      {QString("expected/resaved/") + brushes[0].file,
       resave<VectorBrushPresetManager>(dataDir, brushes[0], path)});
  for (int i = 1; i < 3; ++i)
    outcomes.push_back({QString("expected/resaved/") + brushes[i].file,
                        resave<BrushPresetManager>(dataDir, brushes[i], path)});
  std::string records = readRecords<VectorBrushData>(dataDir, brushes[0], path);
  for (int i = 1; i < 3; ++i)
    records += readRecords<BrushData>(dataDir, brushes[i], path);
  outcomes.push_back(
      {"expected/records.txt", QByteArray::fromStdString(records)});
}

std::vector<Outcome> run(Fixture& f, const QString& dataDir) {
  std::vector<Outcome> outcomes;
  QByteArray loaded;
  for (const Brush& brush : brushes)
    loaded += QByteArray::fromStdString(loadAll(f, brush));
  outcomes.push_back({"expected/loaded.txt", loaded});
  for (const Brush& brush : brushes) {
    removePreset(f, brush, L"Remove me");
    outcomes.push_back({QString("expected/after_remove/") + brush.file,
                        readPresets(configFile(brush))});
  }
  for (const Brush& brush : brushes) {
    addPresets(f, brush);
    outcomes.push_back({QString("expected/after_add/") + brush.file,
                        readPresets(configFile(brush))});
  }
  f.begin();
  runExported(dataDir, outcomes);
  return outcomes;
}

int check(const QString& dataDir, bool update) {
  for (const Brush& brush : brushes) {
    const QString config = configFile(brush);
    writeFile(config, readStored(dataDir + "/input/" + brush.file));
  }
  Application application;
  Fixture fixture(application, QString());
  int failed = 0;
  for (const Outcome& outcome : run(fixture, dataDir)) {
    const QString path = dataDir + "/" + outcome.path;
    if (update) {
      writeStored(path, outcome.bytes);
      continue;
    }
    const bool same = QFile::exists(path) && readStored(path) == outcome.bytes;
    std::cout << "brushpreset: " << outcome.path.toStdString()
              << (same ? " identical" : " FAIL: differs from") << std::endl;
    if (same) continue;
    ++failed;
    std::cout << "---- produced ----\n"
              << outcome.bytes.left(6000).toStdString() << "------------------"
              << std::endl;
  }
  return failed ? 1 : 0;
}

}  // namespace

int main(int argc, char* argv[]) {
  try {
    require(argc >= 2 && argc <= 3 &&
                (argc == 2 || std::string(argv[2]) == "--update"),
            "usage: brushpreset_test <data folder> [--update]");
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir root;
    require(root.isValid(), "cannot create the private profile folder");
    qputenv("TOONZROOT", root.path().toUtf8());
    require(QDir().mkpath(root.path() + "/profiles"),
            "cannot create the private profiles folder");
    qputenv("TOONZPROFILES", (root.path() + "/profiles").toUtf8());
    QApplication qtApplication(argc, argv);
    initializeProfile(root.path(), argv[0]);
    const int result = check(QString::fromLocal8Bit(argv[1]), argc == 3);
    TImageCache::instance()->clear(true);
    return result;
  } catch (const std::exception& error) {
    std::cerr << "brushpreset: FAIL: " << error.what() << std::endl;
    return 1;
  }
}
