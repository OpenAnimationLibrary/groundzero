#pragma once

#ifndef TSTUFFSYNC_INCLUDED
#define TSTUFFSYNC_INCLUDED

#include <QString>

#include "tcommon.h"

#undef DVAPI
#undef DVVAR
#ifdef TNZCORE_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

//=========================================================
// Keeps a user's stuff folder in step with the read-only template an installed
// application carries.
//
// The template is the stuff folder the application ships. The user's folder is
// a writable copy of it that also holds everything the user makes: profiles,
// layouts, library items, projects. The two are kept apart so the application
// folder is never written, and an update of the application never replaces
// work.
//
// A file belongs to the template, and may be replaced, only while it is
// byte-identical to the template file the last sync installed. A file the user
// changed, created or deleted is never touched. The record of what was
// installed is a hidden file in the user's folder, so deleting the user's
// folder starts again from a fresh copy.
//=========================================================
namespace TStuffSync {

struct Result {
  bool ok = false;
  // Set when ok is false: what failed, with the path.
  QString error;
  // Template files newly written.
  int copied = 0;
  // Files still identical to an older template file, replaced by the new one.
  int updated = 0;
  // Files the template no longer has, removed because the user never changed them.
  int removed = 0;
  // Template files left alone because the user changed or deleted them, or put
  // their own file or folder in their place.
  int kept = 0;
};

// Name of the record, inside the user's folder.
DVAPI QString stateFileName();

// Bring `userDir` up to date with `templateDir`. Nothing is done when the
// record in `userDir` already names `templateId`, an identifier of this
// version of the template that changes whenever any template file does.
//
// A missing `userDir` is created from the template in a staging folder that is
// renamed into place when the copy is whole, so a failed first copy leaves
// nothing a later run takes for finished. An existing one is updated file by
// file; if any file fails the record keeps its old identifier, so the next run
// tries again.
//
// Processes serialize on a lock file beside `userDir`; one that cannot take
// the lock within `lockWaitMs` fails.
DVAPI Result sync(const QString &templateDir, const QString &userDir,
                  const QString &templateId, int lockWaitMs = 30000);

}  // namespace TStuffSync

#endif
