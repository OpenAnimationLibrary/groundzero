#include "automation_live_w6.h"

#include "automation_expression_graph.h"
#include "automation_live_core.h"
#include "automation_live_snapshot.h"

#include "ext/plasticskeleton.h"
#include "ext/plasticskeletondeformation.h"
#include "tdoubleparam.h"
#include "tnotanimatableparam.h"
#include "tspectrumparam.h"
#include "tstroke.h"
#include "ttonecurveparam.h"
#include "toonz/hook.h"
#include "toonz/navigationtags.h"
#include "toonz/poselibrary.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/tpinnedrangeset.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectspline.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshnoteset.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshsoundcolumn.h"
#include "toonz/txshsoundtextlevel.h"

#include <cmath>
#include <set>

namespace GroundzeroAutomation {
namespace Live {
namespace {

double finite(double value) {
  if (!std::isfinite(value))
    throw Error("unsupported_target",
                "Native metadata contains a nonfinite number.");
  return value;
}

QString limited(const QString& text) {
  if (text.size() > 4096)
    throw Error("resource_limit",
                "Native metadata string exceeds 4096 characters.");
  return text;
}

void point(SnapshotWriter& writer, const char* key, const TPointD& value) {
  writer.array(key, [&]() {
    writer.number(nullptr, finite(value.x));
    writer.number(nullptr, finite(value.y));
  });
}

void color(SnapshotWriter& writer, const char* key, const TPixel32& value) {
  writer.array(key, [&]() {
    for (int channel : {int(value.r), int(value.g), int(value.b), int(value.m)})
      writer.integer(nullptr, channel);
  });
}

const char* statusName(int status) {
  switch (status & TStageObject::STATUS_MASK) {
  case TStageObject::PATH:
    return "path";
  case TStageObject::PATH_AIM:
    return "path_aim";
  case TStageObject::IK:
    return "ik";
  default:
    return "xy";
  }
}

const char* channelName(int channel) {
  static const char* const names[] = {
      "rotation", "x",          "y",          "z",       "stacking_order",
      "scale_x",  "scale_y",    "scale",      "path",    "shear_x",
      "shear_y",  "rotation_x", "rotation_y", "focus_z", "aperture",
      "am_rotation_x", "am_rotation_y", "am_scale_z", "am_center_z"};
  static_assert(sizeof names / sizeof *names == TStageObject::T_ChannelCount,
                "One name per native stage channel");
  return channel >= 0 && channel < TStageObject::T_ChannelCount ? names[channel]
                                                                : "weight";
}

// A curve as its own object: its record fields, inside the key budget.
void curveObject(W6Reader& reader, const char* key, TDoubleParam* curve) {
  reader.writer.object(key, [&]() { reader.curve(curve); });
}

void writeSpline(W6Reader& reader, const TStageObjectSpline& spline) {
  SnapshotWriter& writer = reader.writer;
  writer.object("spline", [&]() {
    writer.integer("id", spline.getId());
    writer.boolean("opened", spline.isOpened());
    const TStroke* stroke = spline.getStroke();
    writer.array("points", [&]() {
      for (int index = 0; stroke && index < stroke->getControlPointCount();
           ++index) {
        reader.check();
        const TThickPoint control = stroke->getControlPoint(index);
        writer.array(nullptr, [&]() {
          writer.number(nullptr, finite(control.x));
          writer.number(nullptr, finite(control.y));
          writer.number(nullptr, finite(control.thick));
        });
      }
    });
  });
}

void writeOffsetLayers(W6Reader& reader, const TStageObject& object) {
  SnapshotWriter& writer = reader.writer;
  writer.array("offset_layers", [&]() {
    for (int index = 0; index < object.getOffsetLayerCount(); ++index) {
      const TStageObject::OffsetLayer& layer = object.getOffsetLayer(index);
      writer.object(nullptr, [&]() {
        writer.string("name", limited(QString::fromStdWString(layer.m_name)));
        writer.boolean("enabled", layer.m_enabled);
        curveObject(reader, "weight", layer.m_weight.getPointer());
        writer.array("channels", [&]() {
          for (int channel = 0; channel < TStageObject::T_ChannelCount;
               ++channel) {
            TDoubleParam* curve = layer.m_channels[channel].getPointer();
            if (!curve) continue;
            writer.object(nullptr, [&]() {
              writer.string("channel", channelName(channel));
              reader.curve(curve);
            });
          }
        });
      });
    }
  });
}

void writePublished(SnapshotWriter& writer, const TStageObject& object) {
  writer.array("published", [&]() {
    for (int index = 0; index < object.getPublishedChannelCount(); ++index) {
      const TStageObject::PublishedChannel& port =
          object.getPublishedChannel(index);
      writer.object(nullptr, [&]() {
        writer.string("name", limited(QString::fromStdWString(port.m_name)));
        writer.string("channel", channelName(port.m_channel));
        writer.string("layer", limited(QString::fromStdWString(port.m_layer)));
      });
    }
  });
}

void writePins(SnapshotWriter& writer, const TPinnedRangeSet& pins) {
  writer.object("pinned_ranges", [&]() {
    writer.array("ranges", [&]() {
      for (int index = 0; index < pins.getRangeCount(); ++index) {
        const TPinnedRangeSet::Range* range = pins.getRangeByIndex(index);
        writer.array(nullptr, [&]() {
          writer.integer(nullptr, range->first);
          writer.integer(nullptr, range->second);
        });
      }
    });
    const TAffine& placement = pins.getPlacement();
    writer.array("placement", [&]() {
      for (double value : {placement.a11, placement.a12, placement.a13,
                           placement.a21, placement.a22, placement.a23})
        writer.number(nullptr, finite(value));
    });
  });
}

void writeSkeleton(W6Reader& reader, const PlasticSkeletonDeformation& skd,
                   int id) {
  SnapshotWriter& writer          = reader.writer;
  const PlasticSkeletonP skeleton = skd.skeleton(id);
  writer.object(nullptr, [&]() {
    writer.integer("skeleton_id", id);
    writer.array("vertices", [&]() {
      if (!skeleton) return;
      for (auto it = skeleton->vertices().begin();
           it != skeleton->vertices().end(); ++it) {
        reader.check();
        writer.object(nullptr, [&]() {
          writer.string("name", limited(it->name()));
          writer.integer("parent", it->parent());
          point(writer, "position", it->P());
          writer.number("min_angle", finite(it->m_minAngle));
          writer.number("max_angle", finite(it->m_maxAngle));
          writer.boolean("interpolate", it->m_interpolate);
          writer.integer("hook_number", skd.hookNumber(id, int(it.index())));
        });
      }
    });
  });
}

void writePlastic(W6Reader& reader, const PlasticSkeletonDeformation& skd) {
  SnapshotWriter& writer = reader.writer;
  writer.object("plastic", [&]() {
    writer.array("skeletons", [&]() {
      PlasticSkeletonDeformation::skelId_iterator id, end;
      skd.skeletonIds(id, end);
      for (; id != end; ++id) writeSkeleton(reader, skd, *id);
    });
    curveObject(reader, "skeleton_ids", skd.skeletonIdsParam().getPointer());
    writer.array("vertex_deformations", [&]() {
      PlasticSkeletonDeformation::vd_iterator it, end;
      skd.vertexDeformations(it, end);
      for (; it != end; ++it)
        writer.object(nullptr, [&]() {
          writer.string("name", limited(*(*it).first));
          writer.array("params", [&]() {
            for (const TDoubleParamP& param : (*it).second->m_params)
              writer.object(nullptr,
                            [&]() { reader.curve(param.getPointer()); });
          });
        });
    });
  });
}

void writeHooks(W6Reader& reader, TXshLevel& level, const HookSet& hooks) {
  SnapshotWriter& writer = reader.writer;
  std::vector<TFrameId> frames;
  level.getFids(frames);
  writer.array("hooks", [&]() {
    for (int index = 0; index < hooks.getHookCount(); ++index) {
      Hook* hook = hooks.getHook(index);
      if (!hook) continue;
      writer.object(nullptr, [&]() {
        writer.integer("id", hook->getId());
        writer.integer("tracker_object", hook->getTrackerObjectId());
        writer.number("tracker_width", finite(hook->getTrackerRegionWidth()));
        writer.number("tracker_height", finite(hook->getTrackerRegionHeight()));
        writer.array("frames", [&]() {
          for (const TFrameId& frame : frames) {
            reader.check();
            if (!hook->isKeyframe(frame)) continue;
            writer.object(nullptr, [&]() {
              writer.integer("number", frame.getNumber());
              writer.string("suffix", frame.getLetter());
              point(writer, "a", hook->getAPos(frame));
              point(writer, "b", hook->getBPos(frame));
            });
          }
        });
      });
    }
  });
}

void writeTexts(W6Reader& reader, const TXshSoundTextLevel& level) {
  QByteArray texts;
  for (int index = 0; index < level.getFrameCount(); ++index) {
    reader.check();
    texts.append(level.getFrameText(index).toUtf8()).append('\0');
  }
  reader.writer.opaque("texts", texts);
}

// A sound column's clips are its exposure runs (one cell per row they
// cover); its volume is the one field they do not show.
void writeSound(SnapshotWriter& writer, const TXshSoundColumn& sound) {
  writer.object("sound",
                [&]() { writer.number("volume", finite(sound.getVolume())); });
}

void writePoseEntries(SnapshotWriter& writer, const char* key,
                      const std::vector<PoseLibrary::Entry>& entries) {
  writer.array(key, [&]() {
    for (const PoseLibrary::Entry& entry : entries)
      writer.object(nullptr, [&]() {
        writer.string("object",
                      QString::fromStdString(entry.m_objectId.toString()));
        writer.string("channel",
                      limited(QString::fromStdString(entry.m_channel)));
        writer.number("value", finite(entry.m_value));
      });
  });
}

void writePoses(W6Reader& reader, const PoseLibrary* library) {
  SnapshotWriter& writer = reader.writer;
  writer.object("poses", [&]() {
    if (!library) return;
    writePoseEntries(writer, "base", library->getBase());
    writer.array("poses", [&]() {
      for (int index = 0; index < library->getPoseCount(); ++index) {
        reader.check();
        const PoseLibrary::Pose& pose = library->getPose(index);
        writer.object(nullptr, [&]() {
          writer.string("name", limited(pose.m_name));
          writePoseEntries(writer, "entries", pose.m_entries);
          // The thumbnail is a picture of the viewer, not pose data: its
          // size only (up to 1024 poses of PNG bytes would not fit the
          // traversal budget).
          writer.integer("thumbnail_bytes", pose.m_thumbnail.size());
        });
      }
    });
  });
}

void writeNotes(W6Reader& reader, const TXshNoteSet& notes) {
  SnapshotWriter& writer = reader.writer;
  writer.array("notes", [&]() {
    for (int index = 0; index < notes.getCount(); ++index)
      writer.object(nullptr, [&]() {
        writer.integer("row", notes.getNoteRow(index));
        writer.integer("column", notes.getNoteCol(index));
        writer.integer("color_index", notes.getNoteColorIndex(index));
        point(writer, "position", notes.getNotePos(index));
        writer.opaque("text", notes.getNoteHtmlText(index).toUtf8());
      });
  });
}

void writeStoryboard(W6Reader& reader, NavigationTags& tags) {
  SnapshotWriter& writer = reader.writer;
  writer.array("storyboard", [&]() {
    for (const NavigationTags::Tag& tag : tags.m_tags) {
      reader.check();
      writer.object(nullptr, [&]() {
        writer.integer("frame", tag.m_frame);
        writer.string("label", limited(tag.m_label));
        writer.integer("color", qint64(tag.m_color.rgba()));
        writer.opaque("notes", tag.m_notes.toUtf8());
      });
    }
  });
}

template <typename T>
bool notAnimatable(SnapshotWriter& writer, TParam& param,
                   const std::function<QString(const T&)>& text) {
  auto* value = dynamic_cast<TNotAnimatableParam<T>*>(&param);
  if (!value) return false;
  writer.string("type", "opaque");
  writer.string("value", limited(text(value->getValue())));
  return true;
}

}  // namespace

QString liveLevelKind(const TXshLevel& level) {
  switch (level.getType()) {
  case PLI_XSHLEVEL:
    return "vector";
  case TZP_XSHLEVEL:
    return "toonz_raster";
  case OVL_XSHLEVEL:
    return "raster";
  case MESH_XSHLEVEL:
    return "mesh";
  case META_XSHLEVEL:
    return "meta";
  case CHILD_XSHLEVEL:
    return "sub_xsheet";
  case SND_XSHLEVEL:
    return "sound";
  case SND_TXT_XSHLEVEL:
    return "annotation_text";
  default:
    return {};
  }
}

QString liveColumnKind(const TXshColumn& column) {
  switch (column.getColumnType()) {
  case TXshColumn::eLevelType:
    return "level";
  case TXshColumn::eZeraryFxType:
    return "generator";
  case TXshColumn::eSoundType:
    return "sound";
  case TXshColumn::eSoundTextType:
    return "annotation";
  case TXshColumn::eMeshType:
    return "mesh";
  default:
    return {};
  }
}

void writeW6StageFields(W6Reader& reader, TStageObject& object) {
  SnapshotWriter& writer = reader.writer;
  if (object.getStatus() != TStageObject::XY) {
    writer.string("status", statusName(object.getStatus()));
    writer.boolean("uppk", (object.getStatus() & TStageObject::UPPK_MASK) != 0);
  }
  if (const TStageObjectSpline* spline = object.getSpline())
    writeSpline(reader, *spline);
  if (object.getOffsetLayerCount()) writeOffsetLayers(reader, object);
  if (object.getPublishedChannelCount()) writePublished(writer, object);
  const TPinnedRangeSet* pins = object.getPinnedRangeSet();
  if (pins && pins->getRangeCount()) writePins(writer, *pins);
  if (const PlasticSkeletonDeformationP skd =
          object.getPlasticSkeletonDeformation())
    writePlastic(reader, *skd);
  if (object.getControllerWidget() != -1)
    writer.object("controller", [&]() {
      writer.integer("widget", object.getControllerWidget());
      writer.string("pad_y", QString::fromStdString(
                                 object.getControllerPadY().toString()));
    });
}

void writeW6LevelFields(W6Reader& reader, TXshLevel& level) {
  SnapshotWriter& writer = reader.writer;
  if (TXshChildLevel* child = level.getChildLevel())
    writer.object("sheet", [&]() {
      const TXsheet* sheet = child->getXsheet();
      writer.integer("columns", sheet ? sheet->getColumnCount() : 0);
      writer.integer("frames", sheet ? sheet->getFrameCount() : 0);
    });
  const HookSet* hooks = level.getHookSet();
  if (hooks && hooks->getHookCount()) writeHooks(reader, level, *hooks);
  if (const TXshSoundTextLevel* text = level.getSoundTextLevel())
    writeTexts(reader, *text);
  const TXshSimpleLevel* simple = level.getSimpleLevel();
  if (simple && !simple->getMorphHints().empty())
    writer.opaque("morph_hints",
                  QByteArray::fromStdString(simple->getMorphHints()));
}

void writeW6ColumnFields(W6Reader& reader, TXshColumn& column) {
  SnapshotWriter& writer = reader.writer;
  if (const TXshCellColumn* cells = column.getCellColumn()) {
    const QMap<int, int> marks = cells->getCellMarks();
    if (!marks.isEmpty())
      writer.array("cell_marks", [&]() {
        for (auto it = marks.begin(); it != marks.end(); ++it)
          writer.array(nullptr, [&]() {
            writer.integer(nullptr, it.key());
            writer.integer(nullptr, it.value());
          });
      });
  }
  if (TXshSoundColumn* sound = column.getSoundColumn())
    writeSound(writer, *sound);
}

void writeSceneContent(W6Reader& reader, ToonzScene& scene) {
  SnapshotWriter& writer = reader.writer;
  TXsheet* sheet         = scene.getTopXsheet();
  writer.object("scene_content", [&]() {
    writePoses(reader, scene.getPoseLibrary());
    writeNotes(reader, *sheet->getNotes());
    writer.array("cell_mark_definitions", [&]() {
      for (const TSceneProperties::CellMark& mark :
           scene.getProperties()->getCellMarks())
        writer.object(nullptr, [&]() {
          writer.string("name", limited(mark.name));
          color(writer, "color", mark.color);
        });
    });
    writeStoryboard(reader, *sheet->getNavigationTags());
  });
}

void requireNoLiveExpressionRewrite(SceneState& state,
                                    const ColumnRenumbering& renumber,
                                    TStageObject* removed) {
  const std::vector<ExpressionTextRewrite> rewrites =
      planColumnRenumbering(nullptr, *rootSheet(state), renumber, removed);
  if (rewrites.empty()) return;
  QJsonArray keys;
  for (const ExpressionTextRewrite& rewrite : rewrites) {
    if (keys.size() >= 256) break;
    const TDoubleParam* curve =
        rewrite.object->getParam(TStageObject::Channel(rewrite.channel));
    keys.append(
        QJsonObject{{"object_id", objectHandle(state, rewrite.object)},
                    {"channel", expressionChannelName(rewrite.channel)},
                    {"frame", int(curve->keyframeIndexToFrame(rewrite.key))}});
  }
  throw Error("unsupported_target",
              "Expressions name columns this edit renumbers, and live writes "
              "do not rewrite expression texts; use the detached tool.",
              {{"reason", "expression_rewrite"}, {"keys", keys}});
}

bool writeOpaqueParameter(SnapshotWriter& writer, TParam& param) {
  if (notAnimatable<std::wstring>(writer, param, [](const std::wstring& v) {
        return QString::fromStdWString(v);
      }))
    return true;
  if (notAnimatable<TFilePath>(
          writer, param, [](const TFilePath& v) { return v.getQString(); }))
    return true;
  if (notAnimatable<double>(writer, param, [](const double& v) {
        return QString::number(finite(v), 'g', 17);
      }))
    return true;
  if (!dynamic_cast<TSpectrumParam*>(&param) &&
      !dynamic_cast<TToneCurveParam*>(&param))
    return false;
  std::set<double> frames{0};
  param.getKeyframes(frames);
  if (frames.size() > 1024)
    throw Error("resource_limit", "An effect parameter exceeds 1024 keys.");
  writer.string("type", "opaque");
  writer.array("values", [&]() {
    for (double frame : frames)
      writer.array(nullptr, [&]() {
        writer.number(nullptr, finite(frame));
        writer.string(
            nullptr,
            limited(QString::fromStdString(param.getValueAlias(frame, 9))));
      });
  });
  return true;
}

}  // namespace Live
}  // namespace GroundzeroAutomation
