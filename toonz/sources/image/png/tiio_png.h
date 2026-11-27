#pragma once

#ifndef TIIO_PNG_INCLUDED
#define TIIO_PNG_INCLUDED

#include "tiio.h"
// #include "timage_io.h"
#include "tproperty.h"
#include <QCoreApplication>

//===========================================================================

namespace Tiio {

//===========================================================================

class PngWriterProperties final : public TPropertyGroup {
  Q_DECLARE_TR_FUNCTIONS(PngWriterProperties)
public:
  // TEnumProperty m_pixelSize;
  TBoolProperty m_matte;
  // Write 16 bits per channel instead of 8; the editor's PNG options stay
  // 8-bit unless this is on.
  TBoolProperty m_sixteenBit;

  PngWriterProperties();
  void updateTranslation() override;
};

//===========================================================================

Tiio::Reader *makePngReader();
Tiio::Writer *makePngWriter();

}  // namespace Tiio

#endif  // TIIO_PNG_INCLUDED