#pragma once

#ifndef CASTCOMPATIBILITY_INCLUDED
#define CASTCOMPATIBILITY_INCLUDED

#include "tcommon.h"

#include <QByteArray>

#undef DVAPI
#undef DVVAR
#ifdef TOONZLIB_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

class TXshLevel;

// When two cast levels are interchangeable for consolidation: the rule of the
// native Cast's Consolidate command, without its check that neither level has
// unsaved changes, which belongs to the caller that compares saved files.
namespace CastCompatibility {

// The level's native serialization with its identity, name, tags, cover,
// Library origin and path normalized away, followed by its palette and hooks.
// Throws std::runtime_error when the level cannot be written or read back.
DVAPI QByteArray nativeMetadata(TXshLevel* level);

// Same type, drawing ids, level options, DPI, resolution, channel depth, PSD
// layer suffix, frame status, palette global name, sound frame rate and
// native metadata.
DVAPI bool compatible(TXshLevel* a, TXshLevel* b);

}  // namespace CastCompatibility

#endif
