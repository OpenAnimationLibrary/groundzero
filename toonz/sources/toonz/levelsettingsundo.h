#pragma once

#ifndef LEVELSETTINGSUNDO_H
#define LEVELSETTINGSUNDO_H

#include "toonz/levelproperties.h"
#include "toonz/txshlevel.h"
#include "tfilepath.h"
#include "tgeometry.h"
#include "tundo.h"

#include <QString>
#include <QVariant>

//! The undo entry of one field the Level Settings popup changes on one level.
class LevelSettingsUndo final : public TUndo {
public:
  enum Type {
    Name,
    Path,
    ScanPath,
    DpiType,
    Dpi,
    DoPremulti,
    WhiteTransp,
    Softness,
    Subsampling,
    LevelType,
    ColorSpaceGamma
  };

private:
  TXshLevelP m_xl;
  const Type m_type;
  const QVariant m_before;
  const QVariant m_after;

  void setName(const QString name) const;
  void setPath(const TFilePath path) const;
  void setScanPath(const TFilePath path) const;
  void setDpiType(LevelProperties::DpiPolicy policy) const;
  void setDpi(TPointD dpi) const;
  void setSubsampling(int subsampling) const;
  void setDoPremulti(bool on) const;
  void setSoftness(int softness) const;
  void setWhiteTransp(bool on) const;
  void setColorSpaceGamma(double gamma) const;
  void setValue(const QVariant value) const;

public:
  LevelSettingsUndo(TXshLevel* xl, Type type, const QVariant before,
                    const QVariant after)
      : m_xl(xl), m_type(type), m_before(before), m_after(after) {}

  void undo() const override { setValue(m_before); }

  void redo() const override { setValue(m_after); }

  int getSize() const override { return sizeof *this; }

  QString getHistoryString() override;
};

#endif  // LEVELSETTINGSUNDO_H
