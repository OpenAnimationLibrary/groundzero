# External image tools in Groundzero

Use a separate, writable Windows portable package with external_image_test.exe, or build the target with BUILD_RELIABILITY_TESTS enabled. Supply a trusted absolute path to ImageMagick 7 or the G'MIC command-line program. The G'MIC-Qt plug-in is a separate product. Neither program ships in this package.

## Verify before installing

Close Groundzero and open PowerShell in the portable directory. Replace each example path with the path on your computer. Each effect works independently.

```powershell
$magick = 'C:\Program Files\ImageMagick-7.x\magick.exe'
$gmic = 'C:\Tools\gmic\gmic.exe'
.\external_image_test.exe imagemagick $magick
.\external_image_test.exe gmic $gmic
```

Each invocation creates a temporary local XML declaration and authorizes the test process only. Exit code zero means the 8 × 8 test, FX data round trip and clone checks passed. Both use RGB (18, 52, 86) and full opacity.

| Menu ID | Expected output | Operation |
| --- | --- | --- |
| _ext_ImageMagickNegate | (237, 203, 169) | Negate RGB |
| _ext_GmicSwapRB | (86, 52, 18) | Reverse the first three channels |

## Add to the portable FX menu

```powershell
.\external_image_test.exe imagemagick $magick --install
.\external_image_test.exe gmic $gmic --install
```

The installer repeats the test, creates the local definition in plugins/externFxs, backs up portablestuff/profiles/layouts/fxs/fxs.lst with a .before-<effect> suffix and adds the menu ID under External. Existing definitions and backups are never overwritten. Keep a clean portable copy for rollback.

1. Start Groundzero and enable **Preferences → Preview/Render → Run External Effect Programs** only for trusted work. This preference covers all installed external effects. Installation leaves it off unless previously enabled.
2. Connect a Color Card to one effect at a time using the FX Schematic. Check Preview, bypass, save and reopen a small 8-bit test scene.
3. Compare a rendered PNG with the expected opaque RGB. Standalone TComposer requires explicit `-allowexternalprograms`. Disable the preference and confirm rendering is blocked.
4. A second workstation needs its own installation with matching effect name, ports, formats and parameter names. Executable paths may differ. Local definitions supply the program and arguments. Reopen scenes after changing a definition.

For removal close the application, remove only the two generated XML files and their menu entries, or restore the backups in reverse order if no unrelated menu changes were made.

## Limits

Direct mode uses whitespace-separated literal tokens, with a file placeholder at the end of a token. It launches without shell parsing or environment expansion. The timeout is 60 seconds per invocation. Legacy definitions keep their existing syntax. These two effects are fixed, pointwise operations. Groundzero may start a process per tile. Check performance before using large scenes. Spatial filters need separate handling for tile borders.
