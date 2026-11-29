#include "tools/brushpresetdata.h"

#include "tools/brushpaintmode.h"
#include "tstream.h"

namespace {
// The Draw Order of a vector preset that names none.
enum DrawOrder { OverAll = 0, UnderAll, PaletteOrder };
}  // namespace

//*******************************************************************************
//    Brush Data implementation
//*******************************************************************************

VectorBrushData::VectorBrushData()
    : m_name()
    , m_min(0.0)
    , m_max(0.0)
    , m_acc(0.0)
    , m_smooth(0.0)
    , m_drawOrder(PaletteOrder)
    , m_breakAngles(false)
    , m_pressure(false)
    , m_cap(0)
    , m_join(0)
    , m_miter(0)
    , m_fluidWidth(0)
    , m_paintMode(BrushPaintMode::MODE_NORMAL)
    , m_styleInfoVersion(0)
    , m_hasVectorStyle(false)
    , m_vectorStyleTagId(0)
    , m_vectorStyleName("")
    , m_hasTexture(false)
    , m_texturePath("")
    , m_textureScale(1.0)
    , m_textureRotation(0.0)
    , m_textureDispX(0.0)
    , m_textureDispY(0.0)
    , m_textureContrast(1.0)
    , m_textureType(1)
    , m_textureIsPattern(false)
    , m_hasStyleSnapshot(false)
    , m_snapshotStyleTagId(0)
    , m_snapshotBrushIdName("")
    , m_snapshotFilePath("") {}

//----------------------------------------------------------------------------------------------------------

VectorBrushData::VectorBrushData(const std::wstring& name)
    : m_name(name)
    , m_min(0.0)
    , m_max(0.0)
    , m_acc(0.0)
    , m_smooth(0.0)
    , m_drawOrder(PaletteOrder)
    , m_breakAngles(false)
    , m_pressure(false)
    , m_cap(0)
    , m_join(0)
    , m_miter(0)
    , m_fluidWidth(0)
    , m_paintMode(BrushPaintMode::MODE_NORMAL)
    , m_styleInfoVersion(0)
    , m_hasVectorStyle(false)
    , m_vectorStyleTagId(0)
    , m_vectorStyleName("")
    , m_hasTexture(false)
    , m_texturePath("")
    , m_textureScale(1.0)
    , m_textureRotation(0.0)
    , m_textureDispX(0.0)
    , m_textureDispY(0.0)
    , m_textureContrast(1.0)
    , m_textureType(1)
    , m_textureIsPattern(false)
    , m_hasStyleSnapshot(false)
    , m_snapshotStyleTagId(0)
    , m_snapshotBrushIdName("")
    , m_snapshotFilePath("") {}

//----------------------------------------------------------------------------------------------------------

void VectorBrushData::saveData(TOStream& os) {
  os.openChild("Name");
  os << m_name;
  os.closeChild();
  os.openChild("Thickness");
  os << m_min << m_max;
  os.closeChild();
  os.openChild("Accuracy");
  os << m_acc;
  os.closeChild();
  os.openChild("Smooth");
  os << m_smooth;
  os.closeChild();
  os.openChild("Draw_Order");
  os << m_drawOrder;
  os.closeChild();
  os.openChild("Break_Sharp_Angles");
  os << (int)m_breakAngles;
  os.closeChild();
  os.openChild("Pressure_Sensitivity");
  os << (int)m_pressure;
  os.closeChild();
  os.openChild("Cap");
  os << m_cap;
  os.closeChild();
  os.openChild("Join");
  os << m_join;
  os.closeChild();
  os.openChild("Miter");
  os << m_miter;
  os.closeChild();
  // Only written when used: presets without Fluid Width stay as they were
  // (and builds that do not know the tag skip it).
  if (m_fluidWidth > 0) {
    os.openChild("Fluid_Width");
    os << m_fluidWidth;
    os.closeChild();
  }
  // Only written when not Normal, for the same reasons
  const BrushPaintMode::Mode paintMode =
      BrushPaintMode::modeFromIndex(m_paintMode);
  if (paintMode != BrushPaintMode::MODE_NORMAL) {
    os.openChild("Paint_Mode");
    os << std::string(BrushPaintMode::toString(paintMode));
    os.closeChild();
  }
  // Style snapshot (version 2 = generic)
  os.openChild("StyleInfoVersion");
  os << 2;
  os.closeChild();
  // Legacy fields (kept for backward compatibility)
  os.openChild("HasVectorStyle");
  os << (int)m_hasVectorStyle;
  os.closeChild();
  if (m_hasVectorStyle) {
    os.openChild("VectorStyleTagId");
    os << m_vectorStyleTagId;
    os.closeChild();
    os.openChild("VectorStyleName");
    os << m_vectorStyleName;
    os.closeChild();
  }
  os.openChild("HasTexture");
  os << (int)m_hasTexture;
  os.closeChild();
  if (m_hasTexture) {
    os.openChild("TexturePath");
    os << m_texturePath;
    os.closeChild();
    os.openChild("TextureScale");
    os << m_textureScale;
    os.closeChild();
    os.openChild("TextureRotation");
    os << m_textureRotation;
    os.closeChild();
    os.openChild("TextureDispX");
    os << m_textureDispX;
    os.closeChild();
    os.openChild("TextureDispY");
    os << m_textureDispY;
    os.closeChild();
    os.openChild("TextureContrast");
    os << m_textureContrast;
    os.closeChild();
    os.openChild("TextureType");
    os << m_textureType;
    os.closeChild();
    os.openChild("TextureIsPattern");
    os << (int)m_textureIsPattern;
    os.closeChild();
  }
  // Generic style snapshot (version >= 2)
  os.openChild("StyleSnapshot");
  os << (int)m_hasStyleSnapshot;
  os.closeChild();
  if (m_hasStyleSnapshot) {
    os.openChild("SnapshotTagId");
    os << m_snapshotStyleTagId;
    os.closeChild();
    os.openChild("SnapshotBrushId");
    os << m_snapshotBrushIdName;
    os.closeChild();
    os.openChild("SnapshotFile");
    os << m_snapshotFilePath;
    os.closeChild();
    os.openChild("SnapshotParamCount");
    os << (int)m_snapshotParams.size();
    os.closeChild();
    for (const auto& param : m_snapshotParams) {
      os.openChild("SNP");
      os << param.first << param.second;
      os.closeChild();
    }
  }
}

//----------------------------------------------------------------------------------------------------------

void VectorBrushData::loadData(TIStream& is) {
  std::string tagName;
  int val;

  // The preset manager reads every preset into the same object, and the tag
  // below is absent when Fluid Width is off, so start from the default.
  m_fluidWidth = 0;
  // The same for the paint mode, absent when Normal (and in older presets).
  m_paintMode = BrushPaintMode::MODE_NORMAL;

  while (is.matchTag(tagName)) {
    if (tagName == "Name")
      is >> m_name, is.matchEndTag();
    else if (tagName == "Thickness")
      is >> m_min >> m_max, is.matchEndTag();
    else if (tagName == "Accuracy")
      is >> m_acc, is.matchEndTag();
    else if (tagName == "Smooth")
      is >> m_smooth, is.matchEndTag();
    else if (tagName == "Draw_Order")
      is >> m_drawOrder, is.matchEndTag();
    else if (tagName == "Break_Sharp_Angles")
      is >> val, m_breakAngles = val, is.matchEndTag();
    else if (tagName == "Pressure_Sensitivity")
      is >> val, m_pressure = val, is.matchEndTag();
    else if (tagName == "Cap")
      is >> m_cap, is.matchEndTag();
    else if (tagName == "Join")
      is >> m_join, is.matchEndTag();
    else if (tagName == "Miter")
      is >> m_miter, is.matchEndTag();
    else if (tagName == "Fluid_Width")
      is >> m_fluidWidth, is.matchEndTag();
    else if (tagName == "Paint_Mode") {
      std::string mode;
      is >> mode, is.matchEndTag();
      m_paintMode = BrushPaintMode::fromString(mode);
    }
    // Style snapshot fields
    else if (tagName == "StyleInfoVersion")
      is >> m_styleInfoVersion, is.matchEndTag();
    else if (tagName == "HasVectorStyle")
      is >> val, m_hasVectorStyle = val, is.matchEndTag();
    else if (tagName == "VectorStyleTagId")
      is >> m_vectorStyleTagId, is.matchEndTag();
    else if (tagName == "VectorStyleName")
      is >> m_vectorStyleName, is.matchEndTag();
    else if (tagName == "HasTexture")
      is >> val, m_hasTexture = val, is.matchEndTag();
    else if (tagName == "TexturePath")
      is >> m_texturePath, is.matchEndTag();
    else if (tagName == "TextureScale")
      is >> m_textureScale, is.matchEndTag();
    else if (tagName == "TextureRotation")
      is >> m_textureRotation, is.matchEndTag();
    else if (tagName == "TextureDispX")
      is >> m_textureDispX, is.matchEndTag();
    else if (tagName == "TextureDispY")
      is >> m_textureDispY, is.matchEndTag();
    else if (tagName == "TextureContrast")
      is >> m_textureContrast, is.matchEndTag();
    else if (tagName == "TextureType")
      is >> m_textureType, is.matchEndTag();
    else if (tagName == "TextureIsPattern")
      is >> val, m_textureIsPattern = val, is.matchEndTag();
    // Generic style snapshot (version >= 2)
    else if (tagName == "StyleSnapshot")
      is >> val, m_hasStyleSnapshot = val, is.matchEndTag();
    else if (tagName == "SnapshotTagId")
      is >> m_snapshotStyleTagId, is.matchEndTag();
    else if (tagName == "SnapshotBrushId")
      is >> m_snapshotBrushIdName, is.matchEndTag();
    else if (tagName == "SnapshotFile")
      is >> m_snapshotFilePath, is.matchEndTag();
    else if (tagName == "SnapshotParamCount")
      is >> val, is.matchEndTag();
    else if (tagName == "SNP") {
      int idx;
      double dval;
      is >> idx >> dval;
      m_snapshotParams.push_back({idx, dval});
      is.matchEndTag();
    } else
      is.skipCurrentTag();
  }
}

//----------------------------------------------------------------------------------------------------------

PERSIST_IDENTIFIER(VectorBrushData, "VectorBrushData");

//*******************************************************************************
//    Brush Preset Manager implementation
//*******************************************************************************

void VectorBrushPresetManager::load(const TFilePath& fp) {
  m_fp = fp;

  std::string tagName;
  VectorBrushData data;

  TIStream is(m_fp);
  try {
    while (is.matchTag(tagName)) {
      if (tagName == "version") {
        VersionNumber version;
        is >> version.first >> version.second;

        is.setVersion(version);
        is.matchEndTag();
      } else if (tagName == "brushes") {
        while (is.matchTag(tagName)) {
          if (tagName == "brush") {
            is >> data, m_presets.insert(data);
            is.matchEndTag();
          } else
            is.skipCurrentTag();
        }

        is.matchEndTag();
      } else
        is.skipCurrentTag();
    }
  } catch (...) {
  }
}

//------------------------------------------------------------------

void VectorBrushPresetManager::save() {
  TOStream os(m_fp);

  os.openChild("version");
  os << 1 << 21;
  os.closeChild();

  os.openChild("brushes");

  std::set<VectorBrushData>::iterator it, end = m_presets.end();
  for (it = m_presets.begin(); it != end; ++it) {
    os.openChild("brush");
    os << (TPersist&)*it;
    os.closeChild();
  }

  os.closeChild();
}

//------------------------------------------------------------------

void VectorBrushPresetManager::addPreset(const VectorBrushData& data) {
  m_presets.erase(data);  // Overwriting insertion
  m_presets.insert(data);
  save();
}

//------------------------------------------------------------------

void VectorBrushPresetManager::removePreset(const std::wstring& name) {
  m_presets.erase(VectorBrushData(name));
  save();
}

//*******************************************************************************
//    Brush Data implementation
//*******************************************************************************

BrushData::BrushData()
    : m_name()
    , m_min(0.0)
    , m_max(0.0)
    , m_smooth(0.0)
    , m_hardness(0.0)
    , m_opacityMin(0.0)
    , m_opacityMax(0.0)
    , m_pencil(false)
    , m_pressure(false)
    , m_drawOrder(0)
    , m_modifierSize(0.0)
    , m_modifierOpacity(0.0)
    , m_modifierEraser(0.0)
    , m_modifierLockAlpha(0.0)
    , m_eraserMode(0)
    , m_assistants(false)
    , m_styleInfoVersion(0)
    , m_hasMyPaint(false)
    , m_myPaintPath("")
    , m_hasTexture(false)
    , m_texturePath("")
    , m_textureScale(1.0)
    , m_textureRotation(0.0)
    , m_textureDispX(0.0)
    , m_textureDispY(0.0)
    , m_textureContrast(1.0)
    , m_textureType(1)
    , m_textureIsPattern(false)
    , m_hasStyleSnapshot(false)
    , m_snapshotStyleTagId(0)
    , m_snapshotBrushIdName("")
    , m_snapshotFilePath("") {}

//----------------------------------------------------------------------------------------------------------

BrushData::BrushData(const std::wstring& name)
    : m_name(name)
    , m_min(0.0)
    , m_max(0.0)
    , m_smooth(0.0)
    , m_hardness(0.0)
    , m_opacityMin(0.0)
    , m_opacityMax(0.0)
    , m_pencil(false)
    , m_pressure(false)
    , m_drawOrder(0)
    , m_modifierSize(0.0)
    , m_modifierOpacity(0.0)
    , m_modifierEraser(0.0)
    , m_modifierLockAlpha(0.0)
    , m_eraserMode(0)
    , m_assistants(false)
    , m_styleInfoVersion(0)
    , m_hasMyPaint(false)
    , m_myPaintPath("")
    , m_hasTexture(false)
    , m_texturePath("")
    , m_textureScale(1.0)
    , m_textureRotation(0.0)
    , m_textureDispX(0.0)
    , m_textureDispY(0.0)
    , m_textureContrast(1.0)
    , m_textureType(1)
    , m_textureIsPattern(false)
    , m_hasStyleSnapshot(false)
    , m_snapshotStyleTagId(0)
    , m_snapshotBrushIdName("")
    , m_snapshotFilePath("") {}

//----------------------------------------------------------------------------------------------------------

void BrushData::saveData(TOStream& os) {
  os.openChild("Name");
  os << m_name;
  os.closeChild();
  os.openChild("Thickness");
  os << m_min << m_max;
  os.closeChild();
  os.openChild("Smooth");
  os << m_smooth;
  os.closeChild();
  os.openChild("Hardness");
  os << m_hardness;
  os.closeChild();
  os.openChild("Opacity");
  os << m_opacityMin << m_opacityMax;
  os.closeChild();
  os.openChild("Draw_Order");
  os << m_drawOrder;
  os.closeChild();
  os.openChild("Pencil");
  os << (int)m_pencil;
  os.closeChild();
  os.openChild("Pressure_Sensitivity");
  os << (int)m_pressure;
  os.closeChild();
  os.openChild("Modifier_Size");
  os << m_modifierSize;
  os.closeChild();
  os.openChild("Modifier_Opacity");
  os << m_modifierOpacity;
  os.closeChild();
  os.openChild("Modifier_Eraser");
  os << (int)m_modifierEraser;
  os.closeChild();
  os.openChild("Eraser_Mode");
  os << m_eraserMode;
  os.closeChild();
  os.openChild("Modifier_LockAlpha");
  os << (int)m_modifierLockAlpha;
  os.closeChild();
  os.openChild("Assistants");
  os << (int)m_assistants;
  os.closeChild();
  os.openChild("StyleInfoVersion");
  os << 3;  // Version 3 = generic style snapshot (all style types)
  os.closeChild();
  // Legacy fields (kept for backward compatibility with older OpenToonz
  // versions)
  os.openChild("HasMyPaint");
  os << (int)m_hasMyPaint;
  os.closeChild();
  if (m_hasMyPaint) {
    os.openChild("MyPaintPath");
    os << m_myPaintPath;
    os.closeChild();
  }
  os.openChild("HasTexture");
  os << (int)m_hasTexture;
  os.closeChild();
  if (m_hasTexture) {
    os.openChild("TexturePath");
    os << m_texturePath;
    os.closeChild();
    os.openChild("TextureScale");
    os << m_textureScale;
    os.closeChild();
    os.openChild("TextureRotation");
    os << m_textureRotation;
    os.closeChild();
    os.openChild("TextureDispX");
    os << m_textureDispX;
    os.closeChild();
    os.openChild("TextureDispY");
    os << m_textureDispY;
    os.closeChild();
    os.openChild("TextureContrast");
    os << m_textureContrast;
    os.closeChild();
    os.openChild("TextureType");
    os << m_textureType;
    os.closeChild();
    os.openChild("TextureIsPattern");
    os << (int)m_textureIsPattern;
    os.closeChild();
  }
  // Generic style snapshot (version >= 3)
  // Captures ALL parameters of any TColorStyle in a type-agnostic way.
  os.openChild("StyleSnapshot");
  os << (int)m_hasStyleSnapshot;
  os.closeChild();
  if (m_hasStyleSnapshot) {
    os.openChild("SnapshotTagId");
    os << m_snapshotStyleTagId;
    os.closeChild();
    os.openChild("SnapshotBrushId");
    os << m_snapshotBrushIdName;
    os.closeChild();
    os.openChild("SnapshotFile");
    os << m_snapshotFilePath;
    os.closeChild();
    os.openChild("SnapshotParamCount");
    os << (int)m_snapshotParams.size();
    os.closeChild();
    for (const auto& param : m_snapshotParams) {
      os.openChild("SNP");
      os << param.first << param.second;
      os.closeChild();
    }
  }
}

//----------------------------------------------------------------------------------------------------------

void BrushData::loadData(TIStream& is) {
  std::string tagName;
  int val;

  while (is.matchTag(tagName)) {
    if (tagName == "Name")
      is >> m_name, is.matchEndTag();
    else if (tagName == "Thickness")
      is >> m_min >> m_max, is.matchEndTag();
    else if (tagName == "Smooth")
      is >> m_smooth, is.matchEndTag();
    else if (tagName == "Hardness")
      is >> m_hardness, is.matchEndTag();
    else if (tagName == "Opacity")
      is >> m_opacityMin >> m_opacityMax, is.matchEndTag();
    else if (tagName == "Selective" ||
             tagName == "Draw_Order")  // "Selective" is left to keep backward
                                       // compatibility
      is >> m_drawOrder, is.matchEndTag();
    else if (tagName == "Pencil")
      is >> val, m_pencil = val, is.matchEndTag();
    else if (tagName == "Pressure_Sensitivity")
      is >> val, m_pressure = val, is.matchEndTag();
    else if (tagName == "Modifier_Size")
      is >> m_modifierSize, is.matchEndTag();
    else if (tagName == "Modifier_Opacity")
      is >> m_modifierOpacity, is.matchEndTag();
    else if (tagName == "Modifier_Eraser")
      is >> val, m_modifierEraser = val, is.matchEndTag();
    else if (tagName == "Eraser_Mode")
      is >> m_eraserMode, is.matchEndTag();
    else if (tagName == "Modifier_LockAlpha")
      is >> val, m_modifierLockAlpha = val, is.matchEndTag();
    else if (tagName == "Assistants")
      is >> val, m_assistants = val, is.matchEndTag();
    else if (tagName == "StyleInfoVersion")
      is >> m_styleInfoVersion, is.matchEndTag();
    else if (tagName == "HasMyPaint")
      is >> val, m_hasMyPaint = val, is.matchEndTag();
    else if (tagName == "MyPaintPath")
      is >> m_myPaintPath, is.matchEndTag();
    // Texture style snapshot (version >= 2)
    else if (tagName == "HasTexture")
      is >> val, m_hasTexture = val, is.matchEndTag();
    else if (tagName == "TexturePath")
      is >> m_texturePath, is.matchEndTag();
    else if (tagName == "TextureScale")
      is >> m_textureScale, is.matchEndTag();
    else if (tagName == "TextureRotation")
      is >> m_textureRotation, is.matchEndTag();
    else if (tagName == "TextureDispX")
      is >> m_textureDispX, is.matchEndTag();
    else if (tagName == "TextureDispY")
      is >> m_textureDispY, is.matchEndTag();
    else if (tagName == "TextureContrast")
      is >> m_textureContrast, is.matchEndTag();
    else if (tagName == "TextureType")
      is >> m_textureType, is.matchEndTag();
    else if (tagName == "TextureIsPattern")
      is >> val, m_textureIsPattern = val, is.matchEndTag();
    // Generic style snapshot (version >= 3)
    else if (tagName == "StyleSnapshot")
      is >> val, m_hasStyleSnapshot = val, is.matchEndTag();
    else if (tagName == "SnapshotTagId")
      is >> m_snapshotStyleTagId, is.matchEndTag();
    else if (tagName == "SnapshotBrushId")
      is >> m_snapshotBrushIdName, is.matchEndTag();
    else if (tagName == "SnapshotFile")
      is >> m_snapshotFilePath, is.matchEndTag();
    else if (tagName == "SnapshotParamCount")
      is >> val,
          is.matchEndTag();  // Count is informational; actual params follow
    else if (tagName == "SNP") {
      int idx;
      double dval;
      is >> idx >> dval;
      m_snapshotParams.push_back({idx, dval});
      is.matchEndTag();
    } else
      is.skipCurrentTag();
  }
}

//----------------------------------------------------------------------------------------------------------

PERSIST_IDENTIFIER(BrushData, "BrushData");

//*******************************************************************************
//    Brush Preset Manager implementation
//*******************************************************************************

void BrushPresetManager::load(const TFilePath& fp) {
  m_fp = fp;

  std::string tagName;
  BrushData data;

  TIStream is(m_fp);
  try {
    while (is.matchTag(tagName)) {
      if (tagName == "version") {
        VersionNumber version;
        is >> version.first >> version.second;

        is.setVersion(version);
        is.matchEndTag();
      } else if (tagName == "brushes") {
        while (is.matchTag(tagName)) {
          if (tagName == "brush") {
            is >> data, m_presets.insert(data);
            is.matchEndTag();
          } else
            is.skipCurrentTag();
        }

        is.matchEndTag();
      } else
        is.skipCurrentTag();
    }
  } catch (...) {
  }
}

//------------------------------------------------------------------

void BrushPresetManager::save() {
  TOStream os(m_fp);

  os.openChild("version");
  os << 1 << 19;
  os.closeChild();

  os.openChild("brushes");

  std::set<BrushData>::iterator it, end = m_presets.end();
  for (it = m_presets.begin(); it != end; ++it) {
    os.openChild("brush");
    os << (TPersist&)*it;
    os.closeChild();
  }

  os.closeChild();
}

//------------------------------------------------------------------

void BrushPresetManager::addPreset(const BrushData& data) {
  m_presets.erase(data);  // Overwriting insertion
  m_presets.insert(data);
  save();
}

//------------------------------------------------------------------

void BrushPresetManager::removePreset(const std::wstring& name) {
  m_presets.erase(BrushData(name));
  save();
}

//************************************************************************
//   Preset files read record by record
//************************************************************************

namespace {

// The managers' reading loop, with a fresh record for every <brush>.
template <class Data>
PresetRecords<Data> readPresets(const TFilePath& fp) {
  PresetRecords<Data> result;
  std::string tagName;
  TIStream is(fp);
  try {
    while (is.matchTag(tagName)) {
      if (tagName == "version") {
        VersionNumber version;
        is >> version.first >> version.second;
        is.setVersion(version);
        is.matchEndTag();
      } else if (tagName == "brushes") {
        while (is.matchTag(tagName)) {
          if (tagName == "brush") {
            Data data;
            is >> data;
            result.records.push_back(data);
            is.matchEndTag();
          } else
            is.skipCurrentTag();
        }
        is.matchEndTag();
      } else
        is.skipCurrentTag();
    }
  } catch (...) {
    result.damaged = true;
  }
  return result;
}

}  // namespace

PresetRecords<VectorBrushData> readVectorBrushPresets(const TFilePath& fp) {
  return readPresets<VectorBrushData>(fp);
}

PresetRecords<BrushData> readBrushPresets(const TFilePath& fp) {
  return readPresets<BrushData>(fp);
}
