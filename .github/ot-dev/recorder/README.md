# Groundzero Windows session recorder (experimental)

All Groundzero Windows builds include **Windows > Screen Recorder**.
Recording captures the application window only. Windows packages include the
dedicated encoder. For local builds, run the build-ffmpeg.sh script in this
directory from the repository root using MSYS2 UCRT64 before configuring CMake,
or set GROUNDZERO_RECORDER_DIR to an existing recorder-encoder directory.
CMake copies that directory to otdev-recorder beside the executable.
Keep the sources, build recipe and licenses together with the encoder.

Every session starts with recording off and **Ready** on the **Screen Recorder**
panel, without a startup prompt. Click the round button with the red circle to
start recording. The first start in each session asks for consent; **Do Not
Record**, Escape or close leaves recording off. After consent, recording can be
restarted throughout the session without another prompt. Consent is not saved
for future launches; old `[OtDevRecorder]` choices are ignored.
`OTDEV_RECORD=off` is no longer needed to suppress startup recording. There is no
automatic or command-line start.

After opt-in, continuous capture saves clips under
`recordings` beside the user preferences in release builds and under
`portablestuff/recordings` in portable CI builds. The recording
panel shows the current recording state and duration. Stopping finishes the
current clip; Start is unavailable while the clip is prepared for playback.
Starting again creates a separate clip. The gear opens **Recorder Settings**,
which includes the action to open the recordings folder.
Nothing is uploaded and no recordings are automatically deleted. The recorder
stops with a visible error when free space falls below 1 GiB. Files have
collision-resistant UTC names and are split every 10 minutes of encoded frames.

## Panel and shortcuts

The compact panel has three icon buttons:

- **Record / Stop**: the red circle starts recording and becomes a square that
  stops the active recording, including a paused recording.
- **Pause / Resume**: pause bars suspend capture; the play triangle resumes the
  same recording. This button is unavailable while recording is off or a stopped
  clip is saving.
- **Recorder Settings**: the gear opens or closes a modeless settings window
  containing the full recording status, current capture region, **Select
  Region...**, **Clear Region**, and **Open Recordings Folder**. Opening settings
  does not start recording. Settings close before region selection begins.

The buttons retain descriptive tooltips and accessible names. Existing Start,
Stop, and Pause/Resume actions remain available through shortcut commands.

The `HH:MM:SS` display counts frames accepted for encoding at the recorder's
nominal 12 fps. Paused and dropped time is omitted. Duration accumulates across
the automatic ten-minute clip splits, remains visible after stopping, and resets
when a new recording successfully begins. After Stop, **Saving...** disables the
transport until finalization finishes; **Saved** leaves the Record button
available for the next recording. Detailed pause reasons are available in
Recorder Settings; recording failures retain the existing error dialog.

**Windows > Screen Recorder** reopens the panel after closing it. The checked
menu item reflects panel visibility; selecting it again hides the panel. Opening
the panel does not start or resume recording. The entry is also available in saved
room menus when the recorder is included in the Windows build.

**Preferences > Interface > Show Session Recording Panel** also controls visibility
and is on by default. The panel initially docks at the bottom. Drag its title bar to
another dock edge or double-click it to float it anywhere on screen. Its title-bar
close button hides it. Visibility, dock area and floating geometry are remembered
in the active `preferences.ini`; reopening a panel does not start capture.

Closing or hiding the panel pauses an active recording without ending the clip.
Starting or resuming through a shortcut shows the controls again. Minimizing or
hiding the application does not change the visibility preference.

Use **Configure Shortcuts** to assign keys. **Screen Recorder** is
under **Menu Commands > Windows** (the existing
`MI_ToggleSessionRecordingPanel` shortcut ID is retained); these commands are under **Misc**:

- Start Session Recording; Stop Session Recording.
- Pause / Resume Session Recording; Pause Session Recording; Resume Session Recording.
- Select Recording Region; Clear Recording Region; Cancel Recording Region Selection.
- Open Session Recordings Folder.
- Recorder Settings.

No keys are assigned by default. Assignments use OpenToonz's existing shortcut
storage and conflict handling, and work while the panel is hidden or floating.
Assigned recording shortcuts remain available during region selection; other
application shortcuts remain suppressed until selection finishes.

## Pause and region selection

- **Pause** keeps the current clip open but captures no new frames. **Resume**
  continues that clip; paused time is omitted. **Stop Recording** finishes the clip
  even while paused. Pause is also available before the first frame is captured.
- The default on every launch is **All OpenToonz Windows**, using the same eligible
  application windows as before. Region selections are not saved between launches.
- Open **Recorder Settings** and choose **Select Region...**, then drag a rectangle
  inside the main window or an eligible floating panel. Selection pauses an active
  recording and temporarily intercepts application mouse/keyboard input. The panel
  remains usable. **Escape**, right-click or **Cancel Selection** keeps the previous region;
  clicks and drags smaller than 8 x 8 logical pixels are ignored.
- An active recording stays paused after selecting or cancelling. Press **Resume**
  when ready. The selection outline is removed before capture can resume.
- The region follows its selected window when it moves, retaining its size and
  position within that window. Resizing clips unavailable portions to black rather
  than expanding the selection. If the window is hidden, minimized or closed,
  capture pauses; it never falls back to recording all windows automatically.
- **Clear Region** returns to **All OpenToonz Windows** and pauses an active
  recording until **Resume**. Existing native-dialog/inactive-app pauses still apply.
- The recorder crops the application composition before fitting it into the fixed
  1920x1080 video, preserving proportions with black margins. Eligible popups inside
  the region can still appear. Desktop pixels and unrelated applications remain
  excluded; no FFmpeg capture device or new encoder filter is required.

## Capture boundary and limitations

- Qt renders the main client area and visible Qt windows parented to it (including
  floating panels, menus and dialogs). OpenGL widget framebuffers are explicitly
  composed. Gaps between windows are black. No desktop pixels or OS window frames
  are read; unrelated applications, notification windows and native dialogs are
  not inputs. Qt windows without a main-window ownership chain are omitted.
- Native file dialogs, minimized/inactive application state, and unrecognized
  native foreground windows pause capture. In-app browsers, artwork, scene names
  and paths **can** appear in recordings. This is app confinement, not redaction.
- Output is fixed 1920x1080 at nominal 12 fps, letterboxed to the current UI extent.
  Resizing and DPI changes do not change raw-frame size. No audio is recorded.
  Captures run on the GUI thread; slow rendering or encoder backpressure can drop
  frames. Paused/dropped time is omitted, so this is not a timing/latency benchmark.
- The visible Windows cursor is composed into the video, including native and
  custom tool cursor shapes and their hotspots. Cursor position and size follow
  the same UI scaling and letterboxing as the panels. It appears only over a
  captured client area and is clipped to those areas, never drawn over desktop
  gaps, unrelated windows or excluded dialogs. Hidden cursors remain hidden;
  animated system cursors currently use their first image. Windows draws the
  cursor into an in-memory copy of our own frame, without reading screen pixels.
- Playback output is H.264 Constrained Baseline, level 4.0, 8-bit YUV 4:2:0 in a
  conventional MP4. Capture uses x264's ultrafast/zerolatency preset at CRF 18.
  Working files end in `.recording.mp4`. FFmpeg's `hybrid_fragmented` mode keeps
  completed fragments readable during capture, then writes the normal MP4 index
  at EOF without re-encoding. Stop, clip rotation and orderly shutdown prepare
  the video automatically, then rename it to `.mp4`. The panel shows **Saving...**
  and Recorder Settings shows **Preparing recording for playback...** while
  finishing (up to 15 seconds).
  Interrupted or failed files retain the working suffix for recovery; the last
  fragment may be lost. Existing recordings are never overwritten.
- This replaces MPEG-4 Part 2 in permanently fragmented MP4, which some players
  could decode only after conversion. The new format applies to new recordings;
  videos from older builds are not automatically converted. The MP4 index is at
  the end, suitable for local playback/download; this is not a streaming server.
- A pinned minimal FFmpeg n8.1.2 build has no network, capture-device, or audio
  inputs. It accepts raw video over a pipe and writes MP4. The standalone encoder
  links a pinned x264 build and is built with GPL enabled. The package includes
  matching FFmpeg and x264 source archives, their GPL/license texts, configuration
  output, and build recipe. It lives in `otdev-recorder`, separate from OpenToonz's
  existing user-configured FFmpeg export integration; neither library is linked
  into OpenToonz itself.

## Validation

Repository policy places builds and tests in CI; see `CLAUDE.md`. The Python
source integration test entry point is:

`python -m unittest discover -s .github/ot-dev/recorder -p 'test_*.py' -v`

The standalone CMake/QtTest target in this directory tests startup-off behavior
(including legacy saved choices), on-demand consent, escape/opt-out through the
compact Record button, modeless settings and their shortcut, panel visibility and
placement persistence, Interface checkbox synchronization, hidden/floating-panel
shortcuts, repeated start/stop, pause/resume, duration freeze/reset/finalization,
region selection/cancellation, window-relative cropping and resize boundaries,
capture ownership, and real encoder output. The pause test decodes a clip to
verify that content displayed only while paused is absent.

For standalone pixel tests, run the following command from the root of a clean
checkout in MSYS2 UCRT64.

```bash
bash .github/ot-dev/recorder/build-ffmpeg.sh --with-test-decoder
```

Before running CTest, set `OTDEV_TEST_FFMPEG` to the absolute path of
`recorder-encoder/ffmpeg.exe` and `OTDEV_TEST_DECODER` to the absolute path of
`recorder-test-decoder/ffmpeg.exe`. The decoder uses the same pinned FFmpeg
sources with assembly disabled. It stays outside the application package.

The encoder test round-trips changing color bars and neutral tones at both 64x64
and the actual 1920x1080 capture size, checking all 30 decoded frames across a
keyframe boundary. The recorder explicitly uses `bicubic+accurate_rnd` scaling
to avoid an incompatible MMX filter layout in the minimal FFmpeg build, which
otherwise produced pink chroma and horizontal stripes despite valid MP4 output.
Playback tests inspect top-level MP4 boxes to ensure completed files are no
longer fragmented, verify Stop and shutdown publish completed filenames, and
kill a live encoder to confirm earlier fragments remain decodable. On Windows,
the actual encoded clips must also decode all frames and seek through the native
Media Foundation H.264 decoder, without using FFmpeg or a third-party codec pack.
Windows cursor tests cover movement, shape changes, hotspots, inversion masks,
hidden cursors, floating panels, selected-region transforms and clipping/exclusion.
They run at normal and 200% DPI with two video sizes. Region selection and resize
tests also run at 200% DPI.

The Windows application and release workflows compile the recorder into
OpenToonz and cache only the encoder and its accompanying files. On a cache
miss, the build script encodes a short MP4 and checks that the file is nonempty.
These workflows do not run the standalone recorder tests.
Interactive acceptance in the extracted artifact must additionally check the
Viewer, Style Editor, Xsheet, FX Schematic, floating panels, popup menus, native file dialogs,
overlapping external windows, multi-monitor/high-DPI use, shutdown/cancelled quit,
and several minutes of recording/playback. CI alone does not establish visual
correctness or acceptable performance across Windows GPU drivers.

References: [Qt widget rendering](https://doc.qt.io/qt-6/qwidget.html#render),
[OpenGL framebuffer capture](https://doc.qt.io/qt-6/qopenglwidget.html#grabFramebuffer),
[FFmpeg formats](https://ffmpeg.org/ffmpeg-formats.html),
[pinned FFmpeg source](https://github.com/FFmpeg/FFmpeg/commit/38b88335f99e76ed89ff3c93f877fdefce736c13).
