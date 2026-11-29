# Media cache

When a scene uses a movie file, GroundZero extracts its frames once and keeps them in
`$CACHE/ffmpeg` so later reads are fast. These cached frames can be recreated from the source
movie at any time. **File > Manage Media Cache...** shows how much space they take and lets you
set a size budget or remove the ones that are not in use.

## The dialog

The dialog inspects the cache when it opens and shows the cached size, the size currently in
use and the number of generations in use. A generation is the set of frames extracted from one
movie.

| Control | What it does |
| --- | --- |
| Cache budget | A size in MiB, saved with the cache. At 0 the field reads "No automatic cleanup" and no cleanup runs on its own. |
| Refresh | Inspects the cache again and updates the totals. |
| Save Budget and Clean | Saves the budget. When the budget is above 0 it also removes unused generations, oldest access first, until the cache fits or only protected generations remain. |
| Remove Unused Media | After a confirmation, removes every generation that is not in use. |
| Cancel Operation | Stops the running operation. Generations already removed stay removed; no further ones are removed. |

Inspection and cleanup run in the background, so the dialog stays responsive. While one runs,
the other buttons are disabled. Closing the dialog during an operation cancels it and closes the
dialog when it ends.

With a positive budget, cleanup also runs on its own in the background after a movie reader
closes.

## What is protected

- A generation that a reader has open, in this GroundZero session or another one, is never
  removed. Open readers can therefore keep the cache above the budget. The dialog then reports
  that the budget could not be reached because media still in use is protected.
- Source movies, export scratch files, folders the manager does not recognize and symbolic
  links are ignored and left alone.
- Frames of a partial extraction count toward the size. They are protected while their reader
  is alive and can be removed after a crash.

## Related commands

- **File > Clear Cache Folder** leaves `$CACHE/ffmpeg` alone. Its message points to Manage Media
  Cache for cached video frames.
- Removing cached frames does not touch the movies. The frames are extracted again the next
  time a scene reads the movie.

## Limits

- Cache cleanup is not part of the document undo. Nothing in a scene changes, and the removed
  frames are regenerated from the unchanged movies.
- Older builds do not take part in this protection. A build that deletes the shared cache
  folder by itself can remove generations a current session is using.
