# Deep EXR levels

Use **Load Level** on an EXR file or numbered sequence. A deep scanline
image with base HALF or FLOAT R, G, B, A and Z channels opens as a read-only
**Deep EXR level**. Check the type in Level Settings. For a multipart source,
choose **Choose parts and layers** to select a deep part alongside a flat
beauty or other passes. A flat primary stays first even when a deep part
appears earlier in the file.

## What the Viewer shows

Groundzero reads sample counts and channels on demand. For the preview it
orders premultiplied point samples by increasing Z, keeps file order at equal
depth and composites front to back in scene-linear light. Display gamma
applies to the result. Empty pixels and display padding are transparent.
Offset data windows, negative values and highlights above 1 are supported.

Deep tiles and subsampled channels have no preview. ZBack is optional.
A frame containing a volume interval (ZBack different from Z) retains its
source but has no point preview. A missing named part in a sequence leaves
that frame unavailable. Reordering parts does not change their identity.

## Keeping the source

Save the scene to store the source path, selected part and level settings.
**Save Level As** copies the original document or sequence byte for byte,
including other parts, auxiliary channels, metadata and sample order. Keep
these source files with the scene. The cached preview is disposable.

The new scene tag is `deepExrLevel`. Older Groundzero versions and stock
OpenToonz cannot be assumed to read it. For interchange with a flat-only
application, render a separate ordinary EXR and keep the original.

## Inspection and validation

`exr_inspect FILE.exr` reports part storage, windows, channel names, sampling
and sample types without decoding pixels. The deep reader keeps UINT
identifiers as integers and expands HALF exactly into float. Limits apply to
file size, pixels, samples, channels, prefix and pointer tables. Level decoding
uses a 512 MiB buffer budget. Preview storage, the image cache and OpenEXR's
own allocations are separate.

The `tiio_exr_level` regression covers mixed and deep-only sources, scene
reload, HDR preview, empty pixels, volume rejection and byte-for-byte copying.
The `exrdocument` suite covers native deep transport and malformed files.
