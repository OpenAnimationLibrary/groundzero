# Integrated FFmpeg development SDK

The feature is off by default. Use a trusted native FFmpeg 8 SDK. No download,
SDK compilation or media test runs during ordinary Groundzero builds.
The existing recorder executable is separate and must never supply linked
libraries. This SDK is for development pending distribution review.

Use clean FFmpeg n8.1.2 sources (38b88335f99e76ed89ff3c93f877fdefce736c13).
From a native build shell with a C compiler and assembler, set PREFIX to a new
absolute installation directory. Build once outside the Groundzero tree.

```sh
./configure --prefix="$PREFIX" --disable-autodetect --disable-programs \
  --disable-doc --disable-static --enable-shared --disable-avdevice \
  --disable-avfilter --disable-network --disable-gpl --disable-nonfree \
  --disable-version3
make -j4
make install
```

Append --toolchain=msvc --enable-mediafoundation for an x64
Visual Studio developer environment with MSYS2 build tools, or
--enable-videotoolbox on macOS. Use the command as shown on Linux. Confirm the Windows
configuration includes h264_mf. The SDK needs include/, lib/ and, on Windows,
bin/ with versioned DLLs and unversioned MSVC import libraries in bin/ or lib/.
Use a native build for each platform and architecture. Keep the SDK bin
directory on PATH when running Windows development tools.

From the Groundzero root, validate independently with
`cmake -S toonz/sources/media -B build-media -DGZ_FFMPEG_ROOT=/absolute/sdk`.
For application builds append `-DWITH_GZ_FFMPEG=ON -DGZ_FFMPEG_ROOT=/absolute/sdk`
to the normal configure command. The check executes code from the SDK and
verifies the reported LGPL 2.1-or-later license and ABI of all five libraries.
It cannot audit provenance, transitive dependencies or patent rights.

Cache by source revision, configure flags, platform, architecture and toolchain.
Before redistribution, review every dependency, include notices, license text,
matching source, patches and build instructions, and keep libraries replaceable.
See https://ffmpeg.org/legal.html. Never enable GPL, nonfree or libx264 in this SDK.
