# Compose a Groundzero splash

Use a trusted SVG template containing an image with id="artwork" or id="splash-artwork". The template controls the artwork area and can keep credits or borders visible. The supplied example reserves 26 pixels along the bottom.

From this directory with a Qt 5 development kit (Core, Gui, Svg, Xml) on the CMake search path, run these commands in a Visual Studio developer shell.

```powershell
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
.\build\Release\splashcompose.exe Resources\splash.svg art.png custom.png
```

Choose the resulting PNG in Groundzero's Help > About splash controls. Use a new output filename. The renderer fits the template within 610 × 344 pixels. The command requires an explicit slot and a valid PNG. The library fallback tests also cover missing artwork, local and compiled templates, and high DPI.

Adapted from [OT-Dev's splash helper and tests](https://github.com/OpenAnimationLibrary/opentoonz-dev/tree/d20c50de6cd327cf3f7cd13ad913e6d753c6c7ef/toonz/sources/toonz). This tool builds separately and leaves startup preferences unchanged.
