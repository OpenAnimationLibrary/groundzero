#include "toonz/castcompatibility.h"

#include "toonz/hook.h"
#include "toonz/levelproperties.h"
#include "toonz/sceneresources.h"
#include "toonz/txshlevel.h"
#include "toonz/txshpalettelevel.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshsoundlevel.h"
#include "tpalette.h"
#include "tstream.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <stdexcept>
#include <vector>

namespace CastCompatibility {

QByteArray nativeMetadata(TXshLevel* level) {
  QTemporaryDir directory;
  if (!directory.isValid())
    throw std::runtime_error("Cannot prepare metadata comparison.");
  const TFilePath path(QDir(directory.path()).filePath("comparison.xml"));
  {
    TOStream stream(path);
    stream << level;
  }
  TPersist* loaded = nullptr;
  {
    TIStream stream(path);
    stream >> loaded;
  }
  TXshLevelP clone = dynamic_cast<TXshLevel*>(loaded);
  if (!clone)
    throw std::runtime_error("Cannot read asset metadata for consolidation.");
  clone->setName(L"Cast comparison");
  clone->setCastTags({});
  clone->clearCastCover();
  // These describe asset identity/ownership, not rendering compatibility. The
  // confirmed survivor keeps its own origin; Undo retains each removed level.
  clone->setLibraryProvenance(TXshLevel::LibraryProvenance());
  clone->setSourceExpectedOnDisk(true);
  const TFilePath neutral("asset." + level->getPath().getType());
  if (auto* simple = clone->getSimpleLevel())
    simple->setPath(neutral, true);
  else if (auto* sound = clone->getSoundLevel())
    sound->setPath(neutral);
  else if (auto* palette = clone->getPaletteLevel())
    palette->setPath(neutral);
  {
    TOStream stream(path);
    stream << clone.getPointer();
    if (auto* simple = level->getSimpleLevel()) {
      if (simple->getPalette()) simple->getPalette()->saveData(stream);
      simple->getHookSet()->saveData(stream);
    } else if (auto* palette = level->getPaletteLevel()) {
      if (palette->getPalette()) palette->getPalette()->saveData(stream);
    }
  }
  QFile file(path.getQString());
  if (!file.open(QIODevice::ReadOnly))
    throw std::runtime_error("Cannot read asset metadata comparison.");
  QByteArray serialized = file.readAll();
  // Only remove this clone's exact, validated UUID attribute. Never mutate a
  // live asset's identity or broadly strip authoring fields from the payload.
  const QByteArray identity = " castId=\"" + clone->getCastId().toUtf8() + "\"";
  if (serialized.count(identity) != 1)
    throw std::runtime_error(
        "Cannot normalize asset identity for metadata comparison.");
  serialized.replace(identity, QByteArray());
  return serialized;
}

bool compatible(TXshLevel* a, TXshLevel* b) {
  if (a->getType() != b->getType()) return false;
  std::vector<TFrameId> af, bf;
  a->getFids(af);
  b->getFids(bf);
  if (af != bf) return false;
  if (auto* as = a->getSimpleLevel()) {
    auto* bs = b->getSimpleLevel();
    if (!bs ||
        as->getProperties()->options() != bs->getProperties()->options() ||
        as->getDpi() != bs->getDpi() ||
        as->getResolution() != bs->getResolution() ||
        as->is16BitChannelLevel() != bs->is16BitChannelLevel() ||
        as->isFloatChannelLevel() != bs->isFloatChannelLevel())
      return false;
    TFilePath ap = a->getPath(), bp = b->getPath();
    if (ResourceImporter::extractPsdSuffix(ap) !=
        ResourceImporter::extractPsdSuffix(bp))
      return false;
    for (const auto& fid : af)
      if (as->getFrameStatus(fid) != bs->getFrameStatus(fid)) return false;
    if (bool(as->getPalette()) != bool(bs->getPalette())) return false;
    if (as->getPalette() &&
        as->getPalette()->getGlobalName() != bs->getPalette()->getGlobalName())
      return false;
  } else if (auto* sound = a->getSoundLevel()) {
    if (!b->getSoundLevel() ||
        sound->getFrameRate() != b->getSoundLevel()->getFrameRate())
      return false;
  }
  return nativeMetadata(a) == nativeMetadata(b);
}

}  // namespace CastCompatibility
