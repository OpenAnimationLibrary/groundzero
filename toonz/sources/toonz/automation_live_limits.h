#pragma once

// The live snapshot's declared limits: advertised by the protocol's limits()
// and enforced by the snapshot, from this one place (AM-LC-1-2).

namespace GroundzeroAutomation {
namespace Live {

constexpr int MaxRootColumns   = 64;
constexpr int MaxStageObjects  = 128;
constexpr int MaxStageChannels = 15;
// Effect nodes the person added (the root graph's internal FX); the graph
// also holds one column FX per root column, the xsheet FX and the outputs.
constexpr int MaxFxNodes   = 64;
constexpr int MaxOutputFx  = 64;
constexpr int MaxLevels    = 256;
// Exposure runs of the whole root sheet: maximal holds of one drawing
// (AM-LS-1; probe P-LS12 measured the inspection cost per run).
constexpr int MaxExposureRuns = 1024;
// 3072 keeps the slowest scalar edit at every limit at once under 17 ms of
// the 20 ms commit rule (AM-LC-1-5: 4096 left 16.9 ms, no margin).
constexpr int MaxCurveKeys = 3072;
// Parameters of the root graph's FX; stage curves are bounded by the stage
// objects (MaxStageObjects * MaxStageChannels).
constexpr int MaxFxParameters = 32 * MaxFxNodes;
constexpr int MaxGraphMembers = MaxFxNodes + MaxRootColumns + 1 + MaxOutputFx;
// One handle per member of a snapshot at the limits: each column, stage
// object and level, and each graph member twice (its FX and native FX).
constexpr int MaxHandles =
    MaxRootColumns + MaxStageObjects + MaxLevels + 2 * MaxGraphMembers;
// A write's freshness check (Digest mode) and live.inspect (View mode, which
// also builds the JSON a client reads), measured at every limit at once.
constexpr int FingerprintDeadlineMs = 25;
constexpr int InspectionDeadlineMs  = 50;

}  // namespace Live
}  // namespace GroundzeroAutomation
