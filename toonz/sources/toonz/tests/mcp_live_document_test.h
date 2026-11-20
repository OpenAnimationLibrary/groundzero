#pragma once

#include <QString>

// Save the prepared fixture scene into `folder`/doc-root and drive
// live.document.save there. Leaves the scene titled and saved; the caller
// resets the scene afterwards.
void runNativeLiveDocumentTests(const QString& folder);
