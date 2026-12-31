# JPEG XL in Groundzero

Groundzero reads JPEG XL still images and numbered sequences and can export
lossless JPEG XL frames. It runs three programs from
[libjxl](https://github.com/libjxl/libjxl). The programs are installed
separately. Building Groundzero requires no additional codec library.

## Set up the tools

1. Install a matched set of `cjxl`, `djxl` and `jxlinfo` from the
   [libjxl releases](https://github.com/libjxl/libjxl/releases) or a package
   manager. Keep their runtime libraries with them. The original OT-Dev
   experiments used libjxl 0.12.0.
2. Open **Preferences > Decoder/Encoder** and set **JPEG XL Tools Path**
   to the folder containing all three programs. On Windows, a folder such as
   `C:/libjxl/bin` should contain all three `.exe` files. Groundzero resolves
   relative paths from the application executable's directory.
3. Set **JPEG XL Timeout (seconds)** if needed. The default is 600 seconds
   per invocation. The programs use private temporary folders, so allow
   space for uncompressed staging files.

The next image operation uses the new settings. For background rendering,
make sure the tools are available to `tcomposer` on the rendering machine.
If the programs are missing or incompatible, the format stays listed and
Groundzero reports an error when you use it.

## Load and export drawings

Load a `.jxl` image or a sequence such as `walk.0001.jxl` and
`walk.0002.jxl` like other raster levels. Choose **jxl** in **Export Level**
to export drawings, or select **jxl** as the file format in **Output Settings**
to render a scene. In **Options**, choose the following settings.

- **Bit Depth** selects 8 or 16 bits per channel. Choose 16 to retain
  high-precision source samples.
- **Alpha Channel** keeps transparency. Clear it to use the existing
  background handling.
- **Effort** controls encoding work from 1 to 9. The default is 7.

The encoder uses lossless compression. The selected bit depth, raster
conversion and alpha handling still determine which samples it receives.
Groundzero writes X and Y resolution as TIFF properties in an XMP box.
It reads those properties on import and retains the level's channel depth
for resaving. Other Exif and XMP metadata may be lost.

This implementation accepts single SDR images with sRGB transfer, integer
samples up to 16 bits, RGB or grayscale color, and optional straight alpha.
It rejects animation, float/HDR samples, unsupported profiles, premultiplied
JXL alpha and extra channels. Tool versions that report incompatible
capabilities or metadata may also be rejected.

Scenes reference the image files on disk. Stock OpenToonz builds without
a JPEG XL reader cannot load the referenced JXL levels. Export PNG or TIFF
copies and relink the levels before sharing with those builds.

## Experimental handling of other formats

**Use JPEG XL tools for other formats (Experimental)** defaults to off.
JPEG XL itself works independently of this setting. When enabled, Groundzero
checks the codecs available in the selected programs.

| Format | Behavior when enabled |
| --- | --- |
| PNG | Try a lossless JXL conversion. Preserve resolution, alpha and bit depth, with native fallback. |
| JPEG/JPG | Try the tools on import. JPG export uses the native quality settings and accepts only byte-identical JPEG reconstruction. |
| PPM, PNM | Read binary RGB data and write RGB. PNM also accepts grayscale input. |
| PGM, PGX | Read integer grayscale data and convert color to grayscale on export. PGX samples must be unsigned. |
| PAM | Read integer RGB or grayscale and write RGB or RGBA. |
| EXR, GIF, APNG and other formats | Keep their existing handlers. |

The five additional portable formats require the experimental setting and a
compatible tool set. Groundzero has no native fallback for these formats.
The reader rejects ASCII Netpbm, PBM, PFM, concatenated images and unsupported
sample layouts.

## What happens on failure

For experimental PNG and JPG exports, Groundzero finishes the native file
first. If a tool fails, times out or produces invalid output, Groundzero uses
the completed native file. Supported imports can likewise fall back to the
native reader. Successful fallback writes a diagnostic without interrupting
the user.

Each routed output replaces its destination only after a successful write
and final commit. If a sequence stops partway through, frames already written
remain on disk. Image inspection may require a full conversion, which adds
time and temporary storage for thumbnails and long sequences.

## Verification

The `tiio_jxl` regression test checks registration, disabled and missing
tools, preservation of an existing destination and PNG fallback. Setting
`JXL_TEST_TOOLS_DIR` to the matched tools directory at CMake configuration
time adds `tiio_jxl_roundtrip` for 16-bit color, alpha, unequal X/Y DPI and
the saved level's depth settings.

In a packaged build, check numbered-level import, **Export Level**, scene
rendering, `tcomposer`, alpha over a colored background, Unicode paths,
timeouts and a failed conversion over an existing file.

Adapted from [OT-Dev #277](https://github.com/OpenAnimationLibrary/opentoonz-dev/pull/277)
by Rodney Baker. The original implementation and the Groundzero adaptation
used AI assistance.
