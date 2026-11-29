#pragma once

#ifndef BRUSHPRESETDATA_H
#define BRUSHPRESETDATA_H

// The records of the brush preset files and the managers that read and write
// those files: brush_vector.txt for the vector Brush, brush_toonzraster.txt
// and brush_raster.txt for the Toonz raster and raster Brush.

#include "tcommon.h"
#include "tfilepath.h"
#include "tpersist.h"

#include <set>
#include <string>
#include <utility>
#include <vector>

#undef DVAPI
#undef DVVAR
#ifdef TNZTOOLS_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

//************************************************************************
//    Brush Data declaration
//************************************************************************

struct DVAPI VectorBrushData final : public TPersist {
  PERSIST_DECLARATION(VectorBrushData)
  // frameRange, snapSensitivity and snap are not included
  // Those options are not really a part of the brush settings,
  // just the overall tool.

  std::wstring m_name;
  double m_min, m_max, m_acc, m_smooth;
  int m_drawOrder;
  bool m_breakAngles, m_pressure;
  int m_cap, m_join, m_miter;
  // Fluid Width (speed sensitive width), 0 = off. Only saved when not 0, so
  // presets that do not use it are written exactly as before.
  int m_fluidWidth;
  // Paint mode (BrushPaintMode::Mode), 0 = Normal. Only saved when not Normal,
  // so presets that do not use it are written exactly as before.
  int m_paintMode;

  // Style snapshot information (for strict preset restoration)
  int m_styleInfoVersion;  // 0 = old, 1 = full snapshot

  // Vector style info: Generated, Trail, or VectorBrush
  bool m_hasVectorStyle;   // true if non-solid style was active
  int m_vectorStyleTagId;  // TagId of the style (e.g., 3000 for VectorBrush)
  std::string
      m_vectorStyleName;  // brush/pattern name for VectorBrush/Trail styles

  // Texture style info (kept for backward compatibility)
  bool m_hasTexture;          // true if Texture style was active
  std::string m_texturePath;  // path to texture image
  double m_textureScale;
  double m_textureRotation;
  double m_textureDispX;
  double m_textureDispY;
  double m_textureContrast;
  int m_textureType;  // 0=FIXED, 1=AUTOMATIC, 2=RANDOM
  bool m_textureIsPattern;

  // Generic style snapshot (version >= 2)
  // Replaces individual vector/texture fields for new presets.
  // Captures ALL parameters of ANY TColorStyle generically.
  bool m_hasStyleSnapshot;            // true if generic snapshot present
  int m_snapshotStyleTagId;           // TColorStyle::getTagId() for recreation
  std::string m_snapshotBrushIdName;  // TColorStyle::getBrushIdName()
  std::string m_snapshotFilePath;  // Primary file (texture image, VectorBrush)
  std::vector<std::pair<int, double>>
      m_snapshotParams;  // (paramIndex, numericValue)

  VectorBrushData();
  VectorBrushData(const std::wstring& name);

  bool operator<(const VectorBrushData& other) const {
    return m_name < other.m_name;
  }

  void saveData(TOStream& os) override;
  void loadData(TIStream& is) override;
};

//************************************************************************
//    Brush Preset Manager declaration
//************************************************************************

class DVAPI VectorBrushPresetManager {
  TFilePath m_fp;                       //!< Presets file path
  std::set<VectorBrushData> m_presets;  //!< Current presets container

public:
  VectorBrushPresetManager() {}

  void load(const TFilePath& fp);
  void save();

  const TFilePath& path() { return m_fp; };
  const std::set<VectorBrushData>& presets() const { return m_presets; }

  void addPreset(const VectorBrushData& data);
  void removePreset(const std::wstring& name);
};

//************************************************************************
//  Toonz Raster Brush Data declaration
//************************************************************************

struct DVAPI BrushData final : public TPersist {
  PERSIST_DECLARATION(BrushData)
  // frameRange, snapSensitivity and snap are not included
  // Those options are not really a part of the brush settings,
  // just the overall tool.

  std::wstring m_name;
  double m_min, m_max, m_smooth, m_hardness, m_opacityMin, m_opacityMax;
  bool m_pencil, m_pressure;
  int m_drawOrder;
  double m_modifierSize, m_modifierOpacity;
  bool m_modifierEraser, m_modifierLockAlpha;
  int m_eraserMode;
  bool m_assistants;

  // Style snapshot information (for strict preset restoration)
  int m_styleInfoVersion;  // 0 = old, 1 = MyPaint only, 2 = full snapshot

  // MyPaint style info (version >= 1)
  bool m_hasMyPaint;          // true if preset was created with MyPaint style
  std::string m_myPaintPath;  // path to MyPaint brush if applicable

  // Texture style info (version >= 2, kept for backward compatibility)
  bool m_hasTexture;          // true if preset was created with Texture style
  std::string m_texturePath;  // path to the texture image
  double m_textureScale;      // texture scale
  double m_textureRotation;   // texture rotation
  double m_textureDispX;      // texture displacement X
  double m_textureDispY;      // texture displacement Y
  double m_textureContrast;   // texture contrast
  int m_textureType;          // 0=FIXED, 1=AUTOMATIC, 2=RANDOM
  bool m_textureIsPattern;    // is pattern mode

  // Generic style snapshot (version >= 3)
  // Replaces individual texture/mypaint fields for new presets.
  // Captures ALL parameters of ANY TColorStyle generically.
  bool m_hasStyleSnapshot;            // true if generic snapshot present
  int m_snapshotStyleTagId;           // TColorStyle::getTagId() for recreation
  std::string m_snapshotBrushIdName;  // TColorStyle::getBrushIdName()
  std::string
      m_snapshotFilePath;  // Primary file (MyPaint brush, texture image)
  std::vector<std::pair<int, double>>
      m_snapshotParams;  // (paramIndex, numericValue)

  BrushData();
  BrushData(const std::wstring& name);

  bool operator<(const BrushData& other) const { return m_name < other.m_name; }

  void saveData(TOStream& os) override;
  void loadData(TIStream& is) override;
};

//************************************************************************
//   Toonz Raster Brush Preset Manager declaration
//************************************************************************

class DVAPI BrushPresetManager {
  TFilePath m_fp;                 //!< Presets file path
  std::set<BrushData> m_presets;  //!< Current presets container

public:
  BrushPresetManager() {}

  void load(const TFilePath& fp);
  void save();

  const TFilePath& path() { return m_fp; };
  const std::set<BrushData>& presets() const { return m_presets; }

  void addPreset(const BrushData& data);
  void removePreset(const std::wstring& name);
};

//************************************************************************
//   Preset files read record by record
//************************************************************************

//! Every \<brush\> record of a preset file in file order, each read into a
//! record of its own: unlike the managers, no record carries values of the
//! one before it, and records with the same name are all kept. \b damaged
//! says that reading stopped at a record that could not be read; the
//! records before it are kept.
template <class Data>
struct PresetRecords {
  std::vector<Data> records;
  bool damaged = false;
};

DVAPI PresetRecords<VectorBrushData> readVectorBrushPresets(
    const TFilePath& fp);
DVAPI PresetRecords<BrushData> readBrushPresets(const TFilePath& fp);

#endif  // BRUSHPRESETDATA_H
