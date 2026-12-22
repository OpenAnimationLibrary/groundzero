# Make a custom FX with an XML file

This Groundzero experiment runs a locally installed command-line image tool. To create a new effect you need a text editor and a compatible tool. You do not need a compiler or the OpenToonz plug-in SDK.

## Try RGB Gain

For G’MIC, use [GMIC Gain.xml](GMIC%20Gain.xml) with the G’MIC command-line executable. It splits the channels, multiplies the RGB channels and rejoins them. Alpha stays unchanged. Both examples use `launch="direct"`. Keep that setting for automatic menu discovery. Direct templates use space-separated tokens. Each placeholder must end its token.

1. Use a writable copy of this Groundzero build and a trusted ImageMagick 7 installation. In Windows PowerShell, `(Get-Command magick.exe).Source` shows the full path if ImageMagick is on PATH.
2. Close Groundzero. Copy [RGB Gain.xml](RGB%20Gain.xml) to `plugins/externFxs` beside OpenToonz.exe. Create these folders if needed. Replace the example executable path with your actual absolute path, using forward slashes.
3. Restart. Check **Insert FX → External → RGB Gain** or the FX Schematic Add, Insert and Replace menus. The file name supplies the menu label. No fxs.lst edit is required.
4. Under **Preferences → Preview/Render**, enable **Run External Effect Programs** only after reviewing the installed definitions. This setting covers all installed external programs, including local batch renders. It starts off. Standalone TComposer requires explicit `-allowexternalprograms`.
5. Insert RGB Gain between a Color Card and the output. Set the card to opaque RGB (18, 52, 86). Key Gain at 1 on frame 1 and 2 on frame 10 in FX Settings. Inspect the curve in the Function Editor. In an 8-bit scene without color transformations, expect (18, 52, 86) then (36, 104, 172).
6. Save and reopen. Check the same frames. Test on a copy of a scene because older versions may not read the new animation data.

## Make your own

Copy the XML to a new filename such as `Red Gain.xml`. Change `-channel RGB` to `-channel R` and restart. With Gain at 2 the same card should become (36, 52, 86). The new file creates an independent entry. To remove it, close Groundzero and remove just that XML.

```xml
<externFx menu="true">
  <executable launch="direct" path="C:/Program Files/ImageMagick-7.x/magick.exe" args="$src -channel RGB -evaluate Multiply $Gain +channel PNG32:$out"/>
  <inport name="src" ext="png"/>
  <outport name="out" ext="png"/>
  <param name="Gain" type="double" default="1" min="0" max="3" step="0.1"/>
</externFx>
```

- Use `menu="true"` to opt into automatic discovery. Existing manually listed definitions may omit it to avoid duplicate entries.
- Use distinct alphanumeric port and parameter names. Each dollar placeholder refers to a port file or a numeric value evaluated at the current frame. For direct effects, reference every port and control in the arguments. Provide at least one input and exactly one output and keep the same pixel dimensions.
- Use double parameters for adjustable controls. For menu effects, omit bounds or supply both minimum and maximum. A positive step requires bounds. XML-sensitive characters in attributes must be escaped.
- Use only trusted local definitions. The application launches an executable directly. Do not use shell operators. This is not a sandbox. Each tile can start a process with a 60-second timeout. Start with a small 8-bit scene and pointwise operations. Filters that sample neighboring pixels can show tile seams.

## Move a scene

If an effect is missing from the menus, check the Message Center for its XML file name. Groundzero reports each distinct problem once per session. Check the executable path and permissions, then confirm each placeholder matches a declared name exactly.

Legacy effects without direct launch keep the old scene layout. Direct effects with controls save a curves block that older Groundzero and stock OpenToonz readers may reject. Existing curves survive resaving on a machine without the definition.

Install a reviewed copy of the same definition on the second computer. Keep its file name, port names, directions, formats and ordered parameter names. Update the local executable path as needed. A scene cannot authorize a program or override its arguments. A missing or incompatible definition blocks computation. Reopen scenes after changing definitions.
