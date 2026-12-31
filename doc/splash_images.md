# Splash images in Groundzero

Open **Help → About Groundzero** to preview the startup image. With the
built-in artwork, the path field and **Restore Default** are disabled.

- **Browse** selects a PNG, JPEG, BMP or SVG. The preview changes immediately.
  Keep that file available for the next launch. A missing or unreadable image
  falls back to the embedded artwork. Hover over the field to see its saved path.
- **Restore Default** clears the selection and leaves the images on disk.
- To reuse an older `splash.svg` beside the executable, select it with **Browse**.
  Startup no longer searches the installation directory for overrides.

## Use a scene frame

Stop playback and position the playhead on the desired scene frame. Right-click
the frame numbers in the Xsheet or Timeline and choose **Update Splash (Frame N)**.
The number identifies the playhead frame, even when you click a different row.

The command renders the camera composition with effects to a single PNG
in the active Stuff folder under `splash/`. Each program and user has a separate
snapshot. Updating again replaces only that snapshot. The scene, play range,
render destination and original artwork stay unchanged. You can see the new
path and preview in **About** and the image at the next launch.

## Prepare artwork

The splash has a 610 × 344 layout. A 1220 × 688 image works well on high-DPI
screens. Other proportions fit without cropping. Leave the area around
77% of the image height clear for loading messages. The file size limit is
64 MiB, with a 64 megapixel limit for raster images.

The selection is saved in the current user's settings folder. Files inside
Stuff use relative paths so a portable installation can move as a unit.
No splash preference is written to the scene, and scene compatibility is unchanged.
