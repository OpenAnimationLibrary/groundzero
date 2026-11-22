#pragma once

#ifndef LOTTIEEXPORTER_H
#define LOTTIEEXPORTER_H

#include "tgeometry.h"
#include "toonz/tstageobjectid.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <string>
#include <vector>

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
// forward declarations
class TXsheet;
class TVectorImage;
class TPalette;
class TXshSimpleLevel;
class TFrameId;

//=============================================================================

/*!
  The core of File > Export > Lottie (toonz/lottieexport.cpp): it turns an
  xsheet into a Lottie animation (Bodymovin JSON) without any GUI, so that it
  can be tested on a scene built in memory (tests/lottieexport_test.cpp).
  See doc/animate_lottie_export.md for the mapping; the maths are in
  toonz/lottiemath.h.
*/
namespace LottieExport {

//! A raster drawing, given by the caller as a PNG image.
struct RasterImage {
  QByteArray m_png;               //!< PNG file data
  int m_width = 0, m_height = 0;  //!< Size, pixels
  TPointD m_offset;  //!< Offset of the image center from the level origin,
                     //!< in image pixels (TRasterImage::getOffset())
};

//! Fills the image of a raster drawing; returns false if it cannot.
typedef std::function<bool(TXshSimpleLevel *, const TFrameId &, RasterImage &)>
    RasterRenderer;

struct Options {
  int m_r0           = 0;   //!< First exported row of the xsheet
  int m_r1           = -1;  //!< Last exported row, -1 for the last one
  double m_frameRate = 24.0;
  QString m_name;                 //!< Name of the animation
  bool m_embedImages = true;      //!< Raster images as data URIs in the JSON
  bool m_dryRun      = false;     //!< Classify only: raster drawings are not
                                  //!< rendered (m_renderRaster is never called),
                                  //!< their layers take the size of their level
                                  //!< and refer to a placeholder asset, and no
                                  //!< image data or files are made. Every loss
                                  //!< but raster_render_failed, which only a
                                  //!< render can tell, is the full export's
  QString m_imagesFolder;         //!< Otherwise, the folder of the image files,
                                  //!< relative to the JSON file ("x_images/")
  RasterRenderer m_renderRaster;  //!< Empty: raster levels are skipped
};

//! An image file to write next to the JSON file (images not embedded).
struct ImageFile {
  QString m_fileName;  //!< Relative to the images folder
  QByteArray m_data;
};

//! The codes of Loss::m_code, in the order lossCodes() lists them: fx,
//! fx_columns, color_filter, clipping_mask, z_depth, stacking_order, shear,
//! plastic_or_mesh, sound, nested_too_deep, other_level_type,
//! raster_render_failed, special_style_main_color, opacity_envelope_uniform.
DVAPI const QStringList &lossCodes();

//! What a loss names: a stage object (a column, the camera, a pegbar or the
//! table) or a level. A loss met inside a sub-xsheet names the column of the
//! exported xsheet that holds the sub-xsheet.
struct LossTarget {
  TStageObjectId m_object;  //!< NoneId when only a level is named
  std::wstring m_level;     //!< Empty when only a stage object is named
};

//! One kind of thing the export left out or approximated, typed. Its text is
//! in Result::m_skipped; the codes are the contract, not the text.
struct Loss {
  QString m_code;                //!< One of lossCodes()
  bool m_approximated = false;   //!< Approximated, else omitted
  int m_count         = 0;       //!< How many times the exporter met it
  std::vector<LossTarget> m_targets;  //!< Each target once, in the order met
};

//! A note about a vector drawing, raised by vectorShapes().
struct Note {
  QString m_code;  //!< special_style_main_color or opacity_envelope_uniform
  QString m_text;  //!< The line of Result::m_skipped
};

struct Result {
  QJsonObject m_animation;  //!< The Lottie document
  std::vector<ImageFile> m_imageFiles;
  QStringList m_skipped;    //!< What could not be exported, one line each
  std::vector<Loss> m_losses;  //!< The same, typed, one row per code
  int m_contentLayers = 0;  //!< Visible layers (shapes, images, precomps)
  int m_imageCount    = 0;  //!< Raster drawings used (also in a dry run)
  qint64 m_rasterBytes = 0;  //!< Their pixels at 4 bytes each: an upper bound
                             //!< of their PNG files (also in a dry run)
};

//! Exports the rows m_r0 to m_r1 of \b xsheet, its camera being the
//! composition.
DVAPI Result exportXsheet(TXsheet *xsheet, const Options &options);

/*!
  Returns the shapes of a vector drawing (the "shapes" of a shape layer),
  top first: one group per filled region (with its subregions cut as holes,
  even-odd rule) and per stroke (a Lottie stroke when its thickness is about
  constant or the stroke is closed, else its filled outline), stacked as the
  drawing is drawn. \b toLayer maps the drawing coordinates (stage units) to
  the layer's (pixels, y-down). Notes about what is approximated are added
  to \b notes when given, each code and text once.
*/
DVAPI QJsonArray vectorShapes(const TVectorImage *image,
                              const TPalette *palette, const TAffine &toLayer,
                              std::vector<Note> *notes = nullptr);

}  // namespace LottieExport

#endif  // LOTTIEEXPORTER_H
