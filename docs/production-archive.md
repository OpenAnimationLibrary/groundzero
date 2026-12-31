# Production Archive / Make Portable

Choose **File > Export > Production Archive / Make Portable** and select a mode.

| Mode | What the folder contains | Save All |
| --- | --- | --- |
| Full Production Archive | Your choice of program files, the entire active stuff directory, and the current project with external resources | Yes |
| Current Scene + Program | The running build, shared startup files, the saved scene, project settings and referenced resources | Yes |
| Make Portable | The running build and shared startup files, with empty project and library folders | No |

The full archive opens by default. Its checkboxes are remembered independently of the portable modes. All modes can also create a ZIP alongside the finished folder. Extract it before launching. Keep the whole folder together when moving it.

Use **Open Production Archive.cmd** on Windows or **Open Production Archive.command** on macOS and Linux when supplied. Make Portable starts without a scene argument. Program packaging requires a Windows installation, macOS app bundle or Linux AppImage. Native Linux builds can export data using the full archive with program files unchecked.

The exporter copies the installation it runs from. Review the folder before sharing. Custom plugins and files stored in program directories may travel with it. Full stuff backups can include personal settings, recordings and other projects. Use a destination outside the project and installation to avoid including earlier exports in future full backups.

Scene and palette paths are adjusted in the copies. No new scene format is required. Stock OpenToonz may lack Groundzero levels or effects. Check external dependencies inside third-party files separately. A folder marked incomplete is not a backup.

## Manual verification

1. In an untitled scene with unsaved drawings, use Make Portable with ZIP enabled. Confirm there is no save prompt, the scene stays dirty, and neither output includes the drawings, other scenes or user settings.
2. Add a second scene and unrelated drawings to a project. Export Current Scene + Program with a referenced image sequence, palette, sound and external model. Move the result, make the originals unavailable and reopen with the launcher. Check the resources and confirm the second scene and unrelated drawings are absent.
3. Export the full project and confirm both scenes open. Check the content switches and ZIP independently. Cancel Save All and verify no archive is created.
4. Repeat from a portable installation with a recording in progress. Confirm the clip finishes, recording resumes and the new portable has no nested copy of the original projects.
