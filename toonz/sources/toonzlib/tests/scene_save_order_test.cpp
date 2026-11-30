// SPDX-License-Identifier: BSD-3-Clause

// A scene file must not depend on where its objects sit in memory. The effect
// sets of the xsheet (<internal> and <terminal>) are std::set<TFx *>, ordered
// by address, so two saves of one scene by two processes wrote their effects
// in different orders and numbered their stream objects differently (BUGS
// E27, E28). Each case below builds the objects so that their address order
// is the opposite of the order the writer must use, saves the scene and reads
// the order back from the file. A file older than 1.16 has no effect ids, and
// the loader numbers its effects by type as it meets them: they must be met in
// the order of the file, not of their addresses (W8-19).

#include "toonz/fxdag.h"
#include "toonz/levelset.h"
#include "toonz/preferences.h"
#include "toonz/scenefx.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txsheet.h"
#include "tconvert.h"
#include "tenv.h"
#include "texception.h"
#include "tfilepath.h"
#include "tfx.h"
#include "tstream.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QStringList>
#include <QTemporaryDir>

#include <algorithm>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string &message) {
  if (!condition) throw std::runtime_error(message);
}

// Qt 5's QList equality uses stdext iterators removed by newer MSVC versions.
bool sameList(const QStringList &left, const QStringList &right) {
  if (left.size() != right.size()) return false;
  for (int i = 0; i < left.size(); ++i)
    if (left.at(i) != right.at(i)) return false;
  return true;
}

QString saveText(ToonzScene &scene, const QString &dir, const QString &name) {
  const QString path = QDir(dir).filePath(name);
  scene.saveCopy(TFilePath(path.toStdWString()));
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "cannot read the saved scene");
  return QString::fromUtf8(file.readAll());
}

QString section(const QString &text, const QString &tag) {
  const QRegularExpression block(
      QString("<%1>(.*?)</%1>").arg(tag),
      QRegularExpression::DotMatchesEverythingOption);
  const QRegularExpressionMatch match = block.match(text);
  require(match.hasMatch(),
          "the saved scene has no <" + tag.toStdString() + ">");
  return match.captured(1);
}

QStringList captures(const QString &text, const QString &pattern) {
  QStringList found;
  QRegularExpressionMatchIterator it =
      QRegularExpression(pattern).globalMatch(text);
  while (it.hasNext()) found << it.next().captured(1);
  return found;
}

// The effect ids of a set (<internal> or <terminal>) in the order the file
// lists them. An effect the file already wrote, a column effect with its
// column, is only a reference in the set: its id is the one of its definition.
QStringList fxIdsOfSet(const QString &text, const QString &tag) {
  const QString idPattern = "<fxId>\\s*\"?([A-Za-z0-9]+)\"?\\s*</fxId>";
  const QRegularExpression node(
      "<fxnode>\\s*<(\\w+) id='(\\d+)'(/?)>(.*?)</fxnode>",
      QRegularExpression::DotMatchesEverythingOption);
  QStringList found;
  QRegularExpressionMatchIterator it = node.globalMatch(section(text, tag));
  while (it.hasNext()) {
    const QRegularExpressionMatch entry = it.next();
    const bool reference                = !entry.captured(3).isEmpty();
    const QString where = reference ? text : entry.captured(4);
    const QRegularExpression id(
        reference ? QString("<%1 id='%2'>.*?%3")
                        .arg(entry.captured(1), entry.captured(2), idPattern)
                  : idPattern,
        QRegularExpression::DotMatchesEverythingOption);
    const QRegularExpressionMatch match = id.match(where);
    require(match.hasMatch(), "an effect of <" + tag.toStdString() +
                                  "> has no id in the file");
    found << match.captured(1);
  }
  return found;
}

QStringList fxIds(const std::vector<TFx*>& fxs) {
  QStringList found;
  for (TFx* fx : fxs) found << QString::fromStdWString(fx->getFxId());
  return found;
}

QString idName(const QString &prefix, int number) {
  return QString("%1%2").arg(prefix).arg(number, 2, 10, QLatin1Char('0'));
}

// E31: the levels of a cast folder are written in the order the scene lists
// them, whatever their addresses.
void castFolderLevelsAreWrittenInLevelOrder(const QString &dir) {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  TLevelSet *levelSet = scene.getLevelSet();

  // The level with the highest address is inserted first
  std::vector<TXshChildLevel *> levels;
  for (int i = 0; i < 6; ++i)
    levels.push_back(new TXshChildLevel(idName("sub", i).toStdWString()));
  std::sort(levels.begin(), levels.end(),
            std::greater<TXshChildLevel *>());
  for (TXshChildLevel *level : levels) {
    level->setScene(&scene);
    require(levelSet->insertLevel(level), "cannot insert a level");
  }

  std::vector<TXshLevel *> listed;
  levelSet->listLevels(listed, levelSet->getDefaultFolder());
  require(int(listed.size()) == levelSet->getLevelCount(),
          "the default folder lists " + std::to_string(listed.size()) +
              " levels");
  for (int i = 0; i < levelSet->getLevelCount(); ++i)
    require(listed[i] == levelSet->getLevel(i),
            "the folder lists its levels in another order than the scene");

  const QString text = saveText(scene, dir, "cast.tnz");
  const QString levelSetText = section(text, "levelSet");
  const QString defined = section(levelSetText, "levels");
  const QRegularExpression folder(
      "<folder[^>]*type=['\"]default['\"][^>]*>(.*?)</folder>",
      QRegularExpression::DotMatchesEverythingOption);
  const QRegularExpressionMatch match = folder.match(levelSetText);
  require(match.hasMatch(), "the saved cast has no default folder");
  const QStringList expected =
      captures(defined, "<childLevel id='(\\d+)'>");
  const QStringList written =
      captures(section(match.captured(1), "levels"),
               "<childLevel id='(\\d+)'/>");
  require(expected.size() == 6, "the scene lists " +
                                    std::to_string(expected.size()) +
                                    " levels, not 6");
  require(sameList(written, expected),
          "the default folder writes its levels in the order " +
              written.join(' ').toStdString() + ", not " +
              expected.join(' ').toStdString());
  std::cout << "  cast folder: written in the order of the scene's levels"
            << std::endl;
}

// E27 and E28: the effects of both sets are written column effects first, by
// column index, then the others by effect id, whatever their addresses.
void effectSetsAreWrittenInAFixedOrder(const QString &dir) {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  TXsheet *xsh       = scene.getXsheet();
  FxDag *dag         = xsh->getFxDag();
  TXshLevel *drawing = scene.createNewLevel(PLI_XSHLEVEL, L"Drawing");
  require(drawing, "cannot create a vector level");

  // Column index 0 gets the column effect with the highest address
  const std::greater<TFx *> later;
  std::vector<TXshLevelColumn *> columns;
  for (int i = 0; i < 3; ++i) columns.push_back(new TXshLevelColumn());
  std::sort(columns.begin(), columns.end(),
            [&](TXshLevelColumn *a, TXshLevelColumn *b) {
              return later(a->getFx(), b->getFx());
            });
  QStringList expectedTerminal;
  for (int i = 0; i < 3; ++i) {
    xsh->insertColumn(i, columns[i]);
    xsh->setCell(0, i, TXshCell(drawing, TFrameId(1)));
    const QString id = idName("column", i);
    columns[i]->getFx()->setFxId(id.toStdWString());
    expectedTerminal << id;
  }

  // Effect ids rise as the addresses fall, and alternate between the sets
  std::vector<TFx *> effects;
  for (int i = 0; i < 12; ++i) effects.push_back(TFx::create("invertFx"));
  for (TFx *effect : effects) require(effect, "invertFx is not registered");
  std::sort(effects.begin(), effects.end(), later);
  QStringList expectedInternal;
  for (int i = 0; i < 12; ++i) {
    const bool internal = i % 2 == 0;
    if (internal)
      dag->getInternalFxs()->addFx(effects[i]);
    else
      dag->addToXsheet(effects[i]);
    const QString id = idName("invert", i);
    effects[i]->setFxId(id.toStdWString());
    (internal ? expectedInternal : expectedTerminal) << id;
  }
  xsh->updateFrameCount();

  const QString text         = saveText(scene, dir, "effects.tnz");
  const QStringList internal = fxIdsOfSet(text, "internal");
  const QStringList terminal = fxIdsOfSet(text, "terminal");
  require(sameList(internal, expectedInternal),
          "<internal> is not written by effect id: " +
              internal.join(' ').toStdString());
  require(sameList(terminal, expectedTerminal),
          "<terminal> is not written by column index, then effect id: " +
              terminal.join(' ').toStdString());
  std::cout << "  effect sets: written by column index, then effect id"
            << std::endl;

  // The lists that feed results and file names use the same order.
  std::vector<TFx*> listed;
  dag->getFxs(listed);
  require(sameList(fxIds(listed), expectedInternal),
          "FxDag::getFxs is not ordered by effect id");
  require(
      sameList(fxIds(dag->getInternalFxs()->orderedFxs()), expectedInternal),
      "orderedFxs is not ordered by effect id");
  require(
      sameList(fxIds(dag->getTerminalFxs()->orderedFxs()), expectedTerminal),
      "orderedFxs is not ordered by column index, then effect id");
  std::cout << "  effect lists: ordered by column index, then effect id"
            << std::endl;
}

// The ids of the effects named invertNN in a built render tree, in the order
// a walk of its input ports meets them.
void collectInverts(TFx* fx, QStringList& ids) {
  if (!fx) return;
  const QString id = QString::fromStdWString(fx->getFxId());
  if (id.startsWith("invert")) ids << id;
  for (int port = 0; port < fx->getInputPortCount(); ++port)
    collectInverts(fx->getInputPort(port)->getFx(), ids);
}

// A scene whose only terminals are four effects fed by one column, and the
// order the renderer composites them in. The four tie in the renderer's sort
// (same Z, stacking order and column).
QStringList compositedTerminals(bool idsRiseWithAddress) {
  ToonzScene scene;
  TProjectManager::instance()->initializeScene(&scene);
  TXsheet* xsh       = scene.getXsheet();
  FxDag* dag         = xsh->getFxDag();
  TXshLevel* drawing = scene.createNewLevel(PLI_XSHLEVEL, L"Drawing");
  require(drawing, "cannot create a vector level");
  TXshLevelColumn* column = new TXshLevelColumn();
  xsh->insertColumn(0, column);
  xsh->setCell(0, 0, TXshCell(drawing, TFrameId(1)));
  dag->removeFromXsheet(column->getFx());

  std::vector<TFx*> effects;
  for (int i = 0; i < 4; ++i) effects.push_back(TFx::create("invertFx"));
  for (TFx* effect : effects) require(effect, "invertFx is not registered");
  if (idsRiseWithAddress)
    std::sort(effects.begin(), effects.end(), std::less<TFx*>());
  else
    std::sort(effects.begin(), effects.end(), std::greater<TFx*>());
  for (int i = 0; i < 4; ++i) {
    effects[i]->setFxId(idName("invert", i).toStdWString());
    require(effects[i]->getInputPortCount() > 0, "invertFx has no input");
    effects[i]->getInputPort(0)->setFx(column->getFx());
    dag->getInternalFxs()->addFx(effects[i]);
    dag->addToXsheet(effects[i]);
  }
  xsh->updateFrameCount();

  const TFxP built = buildSceneFx(&scene, 0.0, 1, false);
  QStringList ids;
  collectInverts(built.getPointer(), ids);
  return ids;
}

// Effects that tie in the renderer's sort are composited in one order,
// whichever of them sits lower in memory: a render must not depend on where
// the effects were allocated.
void tiedTerminalsAreCompositedInOneOrder() {
  const QStringList rising  = compositedTerminals(true);
  const QStringList falling = compositedTerminals(false);
  require(rising.size() == 4,
          "the render tree does not hold the four terminals: " +
              rising.join(' ').toStdString());
  require(sameList(rising, falling),
          "tied terminals are composited by address: " +
              rising.join(' ').toStdString() + " and " +
              falling.join(' ').toStdString());
  std::cout << "  tied terminals: composited in one order (" +
                   rising.join(' ').toStdString() + ")"
            << std::endl;
}

// W8-19: the ids a file older than 1.16 is given count up in the order of the
// file. The file lists the effects by id (invert00, invert01, ...) and the
// loader reads them in that order.
void oldFileEffectsAreNumberedInFileOrder(const QString &dir) {
  const int count = 8;
  QStringList names;
  const QString path = QDir(dir).filePath("old-effects.tnz");
  {
    FxDag dag;
    std::vector<TFx *> effects;
    for (int i = 0; i < count; ++i) effects.push_back(TFx::create("invertFx"));
    for (TFx *effect : effects) require(effect, "invertFx is not registered");
    std::sort(effects.begin(), effects.end(), std::greater<TFx *>());
    for (int i = 0; i < count; ++i) {
      dag.getInternalFxs()->addFx(effects[i]);
      effects[i]->setFxId(idName("invert", i).toStdWString());
      effects[i]->setName(idName("effect", i).toStdWString());
      names << idName("effect", i);
    }
    TOStream os(TFilePath(path.toStdWString()));
    os.openChild("dag");
    dag.saveData(os, 0);
    os.closeChild();
  }

  FxDag loaded;
  TIStream is(TFilePath(path.toStdWString()));
  std::string tag;
  require(is.matchTag(tag) && tag == "dag", "the saved effects have no <dag>");
  is.setVersion(VersionNumber(1, 15));
  loaded.loadData(is);
  require(is.matchEndTag(), "the saved effects are not closed");

  const std::vector<TFx *> &fileOrder = loaded.getInternalFxs()->loadedOrder();
  require(int(fileOrder.size()) == count,
          "the file lists " + std::to_string(fileOrder.size()) + " effects");
  for (int i = 0; i < count; ++i) {
    TFx *effect = fileOrder[i];
    require(QString::fromStdWString(effect->getName()) == names[i],
            "the loader met the effects in another order than the file's");
    const QString id = QString::fromStdWString(effect->getFxId());
    require(id.endsWith(QString("%1").arg(i + 1, 2, 10, QLatin1Char('0'))),
            "effect " + std::to_string(i) + " of the file got the id " +
                id.toStdString());
  }
  std::cout << "  file older than 1.16: effects numbered in the order of the "
               "file"
            << std::endl;
}

}  // namespace

int main(int argc, char *argv[]) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir storage;
    require(storage.isValid(), "cannot create a temporary directory");
    const QString stuff = QDir(storage.path()).filePath("stuff");
    require(
        QDir().mkpath(QDir(stuff).filePath("profiles/layouts/rooms/Default")),
        "cannot create the stuff directory");
    TEnv::setStuffDir(TFilePath(stuff.toStdWString()));
    Preferences::instance()->setValue(compressSceneFiles, false);
    effectSetsAreWrittenInAFixedOrder(storage.path());
    castFolderLevelsAreWrittenInLevelOrder(storage.path());
    oldFileEffectsAreNumberedInFileOrder(storage.path());
    tiedTerminalsAreCompositedInOneOrder();
  } catch (const std::exception &error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  } catch (const TException &error) {
    std::cerr << "FAIL: " << ::to_string(error.getMessage()) << std::endl;
    return 1;
  }
  std::cout << "scene_save_order: PASS" << std::endl;
  return 0;
}
