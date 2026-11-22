#pragma once

namespace GroundzeroAutomation {

// Establish helper ownership before native services or tool dispatch can start.
// Return true for a verified anchor/guardian or an owned Windows Job.
// Raw POSIX returns false; malformed private supervision throws Error.
bool establishAutomationContainment();

// True where the platform can restrict a helper by an operating-system
// sandbox (macOS; contract w7-helper-sandbox). Containment that ends helpers
// with the worker is not enough for a run on a caller's file without it.
bool helperSandboxAvailable();

}  // namespace GroundzeroAutomation
