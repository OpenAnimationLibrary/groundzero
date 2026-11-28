# Developing Stylesheets
Stylesheets are written with [LESS](http://lesscss.org/), which is a dynamic preprocessor stylesheet language that can be compiled into Qt stylesheets.

> [!TIP]
> List of [LESS Functions](http://lesscss.org/functions/).

## Recommended Setup

### Windows
Although any LESS compiler will work fine, here is a recommended setup.

1. Install [Visual Studio Code](https://code.visualstudio.com/) by Microsoft.
2. Add the [Easy LESS](https://marketplace.visualstudio.com/items?itemName=mrcrowl.easy-less) extension (by **mrcrowl**) from the marketplace which will be used as the compiler (on save).
3. In VSCode, open `stuff/config/qss/Default/less` in the repository.

A `settings.json` file is already included to ensure developers work to the same standards located in `.vscode`. If the file must be created manually then the following should apply.

``` json
  "editor.tabSize": 2,
  "less.compile": {
  "compress":  false,
  "sourceMap": false,
  "out":       false
}
```

> [!TIP]
> [How to Change Settings in Visual Studio Code](https://code.visualstudio.com/docs/getstarted/settings).

### Linux

On Linux you can use the recommended VSCode setup or use a command-line compiler `lessc`.

Ubuntu:

    $ apt install node-less

Fedora:

    $ dnf install nodejs-less

## How To Compile

### Windows

The Easy LESS extension uses a **compile on save** feature, so the theme files must be saved to generate an output.

```
less/themes/default/default-theme.less
less/themes/others/default-green-theme.less
less/themes/others/blue-theme.less
less/themes/others/dark-theme.less
less/themes/others/darker-theme.less
less/themes/others/clay-theme.less
less/themes/others/neutral-theme.less
less/themes/others/light-theme.less
less/themes/others/charcoal-theme.less
less/themes/others/slate-theme.less
less/themes/others/midnight-theme.less
less/themes/others/synthwave-theme.less
```

### Linux / macOS / any shell
From the source directory root, this compiles every theme to the output named
in its `// out:` header (uncompressed, which is how the `.qss` files are
committed). It uses `lessc` from `PATH`, or `npx` when only Node.js is
installed:
```
$ python3 ci-scripts/compile_qss.py
```

To compile a single theme, name it:
```
$ python3 ci-scripts/compile_qss.py Charcoal
```

To check that the committed `.qss` files match their LESS sources withou
writing anything (exits non-zero when one is stale):
```
$ python3 ci-scripts/compile_qss.py --check
```

The equivalent `lessc` call for one theme, run from
`stuff/config/qss/Default/less`, is:
```
$ lessc themes/others/blue-theme.less ../../Blue/Blue.qss
```

### Committing compiled stylesheets
The compiled `.qss` files under `stuff/config/qss/<Theme>/` are committed. After editing
any LESS file, run `python3 ci-scripts/compile_qss.py` and commit the generated `.qss`
files with the LESS change. The Linux Build workflow runs `compile_qss.py --check` and
fails with a "Stale stylesheet" error for every `.qss` that differs from its LESS sources.

## How They Work
The stylesheets use LESS to separate the layout structure from theme colors. A shared base skeleton defines the component structure without hard-coded colors, while individual theme files provide color variables.

Each theme is compiled with the same base layout to generate the final QSS files for different color schemes.

### Cascade Hierarchy
The include pathway is important as certain parts need to be included before others so they can be overridden later. The important chain is as follows as defined in `_main.less`:

``` LESS
// Base
@import 'base/_styles.less';

// Layouts
@import 'layouts/_mainwindow.less'; // load mainwindow first!
@import 'layouts/_user-controls.less';

// Others (at this point any order is fine)
```

The `_mainwindow.less` file contains classes for ScrollBars, Tabs, and general window styles that other panels may override, so it is important this is included early.

## Variables
The themes use a variable-driven system where a set of base variables define the interface colors and properties. Many variables may be derived from others such as using LESS color functions like `darken()`. This allows a theme to change the entire interface appearance by overriding only a few base variables.

Example:

``` LESS
@bg-color: black;

@panel-bg-color: darken(@bg-color, 5%);
@border-color: darken(@bg-color, 15%);
```

If a theme overrides `@bg-color`, all derived colors automatically update. This keeps themes consistent and reduces the number of values that must be manually maintained.

> [!TIP]
> For a full list of available color variables and properties, view `themes/default/default-theme.less`.

# Adding New Features
This is an example of how to add new features into the layout files.

``` LESS
#NewWindow {
  background-color: @bg-color;
  border: 1 solid @accent-color;

  & QPushButton#OK {
    background-color: @button-bg-color;
    border-color: @button-border-color;
    color: @button-text-color;
    padding: 3;
    &:hover {
      border-color: @hl-bg-color;
    }
  }
}
```

To reuse styles from another class you can reference another class as a mixin:

``` LESS
#NewWindow {
  .some-style(); // import properties
}
```

> [!NOTE]
> This is more stable than using `extend`, even if it produces a larger `.qss` output.

# Included Themes

| Folder | Source | Look |
| --- | --- | --- |
| `Default` | `themes/default/default-theme.less` | Mid grey, blue highlight. All other themes override it. |
| `Default-Green` | `themes/others/default-green-theme.less` | Default with a green highlight. |
| `Blue` | `themes/others/blue-theme.less` | Default on a blue-grey base. |
| `Dark` | `themes/others/dark-theme.less` | Darker grey with the default highlight. |
| `Darker` | `themes/others/darker-theme.less` | Near black with gradient titlebars (by Soda-Popz JP). |
| `Clay` | `themes/others/clay-theme.less` | Warm grey with a terracotta highlight. |
| `Neutral` | `themes/others/neutral-theme.less` | Flat mid grey, black text, classic blue menus. |
| `Light` | `themes/others/light-theme.less` | Light grey with black text. |
| `Charcoal` | `themes/others/charcoal-theme.less` | Charcoal panels on a darker frame, blue selection, rounded controls, regular weight labels, light exposed frames with dark text in the Xsheet. |
| `Slate` | `themes/others/slate-theme.less` | Cool charcoal, teal selection and tab accent, flat controls, light Xsheet cells coloured by layer type (drawings blue-grey, pegs green, camera yellow, effects rose, sound tan). |
| `Midnight` | `themes/others/midnight-theme.less` | Near-black frame with slightly lighter panels, lavender-blue selection, flat square controls, and an Xsheet styled like a sequence with white text on mid-saturated clip colours and a blue playhead. |
| `Synthwave` | `themes/others/synthwave-theme.less` | Navy panels, magenta selections, cyan workspace tabs, yellow active titles and checkboxes, and cyan/magenta timeline icons. |

The `Charcoal`, `Slate` and `Midnight` themes change colours only; the panel
layout is unchanged. Their flip marker and tab accent images live beside the
other shared assets in `Default/imgs/white`. A saved preference that names the
theme `Animate`, `ToonBoom` or `Premiere` selects `Charcoal`, `Slate` or
`Midnight` (`toonz/sources/include/toonz/themenames.h`).

# Creating New Themes
It's possible to create custom themes.

## How To
1. Make sure you have a LESS compiler setup and working before proceeding.
2. Navigate to `stuff/config/qss/Default/less/themes/others`.
3. You can either duplicate an existing theme and rename it (pay attention to the header section to rename the `out` path) or create a new empty `.less` theme file.
4. Compile it with `python3 ci-scripts/compile_qss.py <Theme-Name>`; the new folder under `stuff/config/qss` appears in *Preferences > Interface > Theme* on the next start.

If creating an empty file, make sure to include the required sections:

``` LESS
// out: "../../../../Theme-Name/Theme-Name.qss"

//! The above line is for EasyLESS (VSCode extension) compile output location

// -----------------------------------------------------------------------------
// THEME NAME
// -----------------------------------------------------------------------------

// Theme to inherit/override (this inherits colors/properties)
@import '../default/default-theme.less';

// Image path relative to where this *.qss is outpu
@img-url: '../Default/imgs/white';

//------------------------------------------------------------------------------
//! Now override variables necessary for this theme below!
// -----------------------------------------------------------------------------

// SETTINGS --------------------------------------------------------------------

@ui-contrast: 1.0; //? example

// COLORS ----------------------------------------------------------------------

@bg-color: green; //? example
```

> [!NOTE]
> You only need to override most base variables, like `@bg-color`, if another variable referenced it using a LESS color function the updated color is automatically propagated.

> [!TIP]
> A full list of possible color variables and properties can be found by viewing the default theme file at `themes/default/default-theme.less`.

# Development Guidelines
> [!IMPORTANT]
> - Always develop using the **Default** theme first as most layout changes will automatically propagate to other themes.<br>
> - Only adjust other themes if a variable override is needed.
> - Avoid hard-coded colors in layout files and always use variables so themes remain compatible.

## Folder Responsibilities

### Base
Reusable UI structures such as buttons, tabs, icon layouts, etc.

### Layouts
Window-level layout definitions for widgets, panels and containers.

### Themes
Color definitions that override base variables.
