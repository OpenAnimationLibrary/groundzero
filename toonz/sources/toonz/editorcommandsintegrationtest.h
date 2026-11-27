#pragma once

/** Native checks of the editor's sheet commands that need the running
 * application: Insert Column and Load Level undo on empty columns, the
 * storyboard move over a locked stage object, and Insert Frame and Remove
 * Frame over every track of the sheet.
 *
 * Throws:
 *   std::runtime_error: If a command leaves the sheet other than documented.
 */
void runEditorCommandNativeChecks();
