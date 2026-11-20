import { liveCameraJourney } from "#fixtures/live-camera";
import { liveCellsJourney } from "#fixtures/live-cells";
import { liveColumnsJourney } from "#fixtures/live-columns";
import { liveCurvesJourney } from "#fixtures/live-curves";
import { liveObjectsJourney } from "#fixtures/live-objects";
import { liveSettingsJourney } from "#fixtures/live-settings";

// The live sheet domain's SDK journeys (W4 live sheet contract), one per slice, each in its own
// fixture file. `io` carries the journey's helpers.

/** Run every sheet slice's journey in slice order. */
export async function sheetJourney(io, first, second) {
  for (const journey of [
    liveCellsJourney,
    liveColumnsJourney,
    liveSettingsJourney,
    liveObjectsJourney,
    liveCameraJourney,
    liveCurvesJourney,
  ])
    await journey(io, first, second);
}
