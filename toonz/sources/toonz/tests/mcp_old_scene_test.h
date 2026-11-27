#pragma once

#include <functional>

class QMainWindow;

/// Open, name a column of, save and render each scene the fixture
/// configuration lists, as a person does in the editor, and write what
/// happened to the fixture's evidence file.
///
/// With `live` in the configuration, Live Automation is on for the whole run
/// (`mode` inspect or edit), so the same work is done beside a running bridge.
/// Each scene is loaded with the editor's own loader, its first column is
/// named through the stage object and the scene is saved with the editor's own
/// save; frames 0 to 5 are then rendered with the editor's movie renderer to
/// `<output>/<name>/frame.NNNN.png`.
/// Args:
///   window: The editor window of this launch.
///   completed: Receives 0 when every scene was opened, saved and rendered,
///     else 1.
void startMcpOldSceneTest(QMainWindow* window,
                          std::function<void(int)> completed);
