#pragma once

#ifndef STAGEPLAYER_H
#define STAGEPLAYER_H

// TnzCore includes
#include "timage.h"
#include "trastercm.h"
#include "tgl.h"

// TnzExt includes
#include "ext/ttexturesstorage.h"

// TnzLib includes
#include "toonz/columncoloreffect.h"

#undef DVAPI
#undef DVVAR
#ifdef TOONZLIB_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

//=============================================================================

//    Forward declarations

class TXsheet;
class TXshSimpleLevel;
class TXshColumn;
class TStageObject;

//=============================================================================

namespace Stage {

DVVAR extern const double inch;

//*****************************************************************************************
//    Stage::OnionSkinExtent  declaration
//*****************************************************************************************

//! What the visit of a frame found of its onion skins: how far they reach, which
//! of them are the nearest, and whether they are Shift and Trace ghosts. The
//! visitor of the visit keeps it (see Stage::Visitor::m_onionSkin), so that
//! visits on other threads, such as the ones of the icon worker, do not change
//! it.
struct OnionSkinExtent {
  double m_frontSize       = 0;  //!< Distance of the farthest front onion skin
  double m_backSize        = 0;  //!< Distance of the farthest back onion skin
  double m_firstFront      = 0;  //!< Distance of the nearest front onion skin
  double m_firstBack       = 0;  //!< Distance of the nearest back onion skin
  double m_lastBackVisible = 0;  //!< Distance of the farthest visible back one
  bool m_shiftAndTrace     = false;  //!< Whether Shift and Trace is enabled
};

//*****************************************************************************************
//    Stag::Player  declaration
//*****************************************************************************************

//! Stage::Player is the class that gets visited during standard (simplified)
//! scene drawing.
/*!
  Whenever a Toonz scene needs to be drawn on screen (a simplified form of scene
rendering,
  without fxs and other stuff), a SceneBuilder instance traverses the scene
content and
  compiles a sequence of Stage::Player objects (ordered by Z and stacking
order).
\n\n
  A Stage::Player consists roughly of all the data necessary to draw an image of
a level, in
  particular the image itself.
  Further data include the placement affine and the scaling dpi affine that can
be composed
  to get the actual affine the image must be rendered with. Other data is
available; check
  the public class members for details.
\n\n
  Once the sequence has been completed, a heir of the Stage::Visitor class can
then visit
  each of the Stage::Player objects and perform scene rendering.
*/

class DVAPI Player {
public:
  std::vector<int> m_masks;

  TAffine m_placement;  //!< Placement affine (no dpi)
  TAffine m_dpiAff;     //!< The affine corresponding to m_image's dpi

  double m_z;   //!< Z coordinate of the rendered image (? cumulative ?)
  double m_so;  //!< Secondary stacking parameter (used on equal Zs)

  int m_onionSkinDistance;  //!< Temporal distance from an onion skin
                            //!'companion' (supposedly)
  double m_onionSkinOpacity;  //!< Custom onion skin opacity, or -1 for Auto

  int m_ancestorColumnIndex;  //!< Index of this object's hierarchycal root
                              //!(top-most column)
  bool m_isCurrentColumn;  //!< Whether this player emanates from (a descendant
                           //! of) the current column
  bool m_isCurrentXsheetLevel;  //!< Whether the player's xsheet is the \a
                                //! current one
  bool m_isEditingLevel;
  bool m_isVisibleinOSM;  // Whether the current frame is in the onion skin
  int m_isGuidedDrawingEnabled = 0;
  int m_guidedFrontStroke      = -1;
  int m_guidedBackStroke       = -1;
  TXshSimpleLevel *m_sl;  //!< (not owned) The player's simple level
  TFrameId m_fid;         //!< The player's frame in m_sl
  //! The generated frame shown instead of the drawing, where the cell is in a
  //! shape tween
  TImageP m_tweenImage;
  TFrameId
      m_currentFrameId;  // The current frame selected in the level or xsheet
  TXsheet *m_xsh;        //!< (not owned) The player's xsheet
  int m_column;          //!< The player's xsheet column
  bool m_useColumnDrawer = false;
  int m_frame;  //!< The player's xhseet row (could be not the current, due to
                //! onion skin?)

  bool m_isPlaying;  //!< Whether this player is in a 'play >' status or rather
                     //!'paused'
  //!< image rendering. I guess. Don't know why this should be useful.

  UCHAR m_opacity;   //!< Opacity the image should be rendered with.
  int m_bingoOrder;  //!< Probably obsolete. Ignore it.

  TPixel32 m_filterColor;

  //! Whether the image is shown as coloured outlines (Outline View of its
  //! column). Used by the viewer painter for vector and Toonz raster images.
  bool m_outlineView = false;
  TPixel32 m_outlineColor;  //!< The outline colour, if m_outlineView
  //! The Color Effect of the column (and of the sub-xsheet columns holding
  //! it) at the player's frame; the identity if there is none.
  ColumnColorEffect::Transform m_colorEffect;

public:
  Player();

  TImageP image() const;  //!< Returns the image associated to m_sl at m_fid

  //! Returns the texture data associated to the player
  /*!
\note In case of vector images or sub-xsheet levels, the texture will have a
fixed 1024 x 1024 resolution.
*/
  DrawableTextureDataP texture() const;
};

}  // namespace Stage

#endif  // STAGEPLAYER_H
