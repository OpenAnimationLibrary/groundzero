#pragma once

#include <QString>
#include <functional>

class QMainWindow;

/// Drive the Live Automation panel through the editor's own event loop:
/// open it by its command, Connect, attach raw clients, apply an edit,
/// Undo, Revoke, Allow New Clients, copy both setup lines and Disconnect.
/// Args:
///   window: The editor window.
///   root: An existing folder granted at Connect.
///   done: Called once with an empty string on success, else the failure.
void runNativeLivePanelTests(QMainWindow* window, const QString& root,
                             std::function<void(const QString&)> done);
