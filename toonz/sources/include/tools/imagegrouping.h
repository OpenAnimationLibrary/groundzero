#pragma once

#ifndef IMAGE_GROUPING_INCLUDED
#define IMAGE_GROUPING_INCLUDED

#include "tcommon.h"
#include <QObject>

class StrokeSelection;
class TVectorImage;
class QMenu;

#undef DVAPI
#undef DVVAR
#ifdef TNZTOOLS_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

class DVAPI TGroupCommand final : public QObject {
  Q_OBJECT
public:
  enum {
    NONE                 = 0,
    FRONT                = 1,
    FORWARD              = 2,
    BACKWARD             = 4,
    BACK                 = 8,
    GROUP                = 16,
    UNGROUP              = 32,
    UNGROUP_ALL          = 64,
    UNGROUP_ALL_SELECTED = 128
  };

  StrokeSelection *m_sel;

  TGroupCommand() : m_sel(0) {}

  void setSelection(StrokeSelection *sel) { m_sel = sel; }
  UCHAR getGroupingOptions();

  //! Raises the selected strokes of \b vimg that lie apart to the next
  //! selected one, until they are one run, and keeps them selected: what Group
  //! does before it groups them. Returns false, with the drawing and the
  //! selection as they were, when a raise would cut a group in two.
  static bool gatherSelection(TVectorImage *vimg, StrokeSelection *selection);

  void addMenuItems(QMenu *menu);

  void back() {
    if (!(getGroupingOptions() & BACK)) return;
    moveGroup(BACK);
  }
  void backward() {
    if (!(getGroupingOptions() & BACKWARD)) return;
    moveGroup(BACKWARD);
  }
  void front() {
    if (!(getGroupingOptions() & FRONT)) return;
    moveGroup(FRONT);
  }
  void forward() {
    if (!(getGroupingOptions() & FORWARD)) return;
    moveGroup(FORWARD);
  }
  void group();
  void ungroup();
  //! Remove selected groups and descendants inside the entered group.
  void ungroupSelectedAll();
  //! Remove every explicit group and subgroup from the current vector drawing.
  void ungroupAll();
  void enterGroup();
  void exitGroup();

private:
  void moveGroup(UCHAR moveType);
};

#endif
