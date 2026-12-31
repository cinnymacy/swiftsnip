# SwiftSnip

Screen snips with preset regions, as a rustyfiles add-on. Windows x64. Experimental.

## Use
- **Win+Shift+S, then your preset key** (such as X): Windows opens its own snip screen as usual. Press the key and SwiftSnip closes it and snips that preset, using a picture taken the instant the shortcut was pressed. Drag, press Esc or wait a few seconds and the key types normally again.
- A plain letter works only after Win+Shift+S. A combination such as Ctrl+Alt+1 also works on its own.
- **Ctrl+Shift+S** opens snip mode. Drag a rectangle, then **Enter** to snip, or **P** (Save as preset) and press the hotkey you want.
- A preset hotkey snips that exact spot at once.
- In settings, edit a preset's **corner 1** and **corner 2**. An outline on screen shows the region as you type.
- Snips are saved as PNG in the Screenshots folder and copied to the clipboard.
- Untick **Show blue outline after a snip** to stop the flash. The outline while editing corners stays.
- Coordinates are screen pixels from the top left of the main monitor. Monitors to the left or above have negative values.
- Turn on **Start with Windows** to keep hotkeys working after a restart.
- **Keep running in the tray when closed** (on by default) keeps hotkeys working with a tray icon. Untick it and closing the window quits SwiftSnip, and Start with Windows is turned off.

## Privacy and system changes
- No network connections. Everything stays on the PC.
- Settings: `%APPDATA%\swiftsnip\settings.ini`. Kept after removal, as are your screenshots.
- `last-snip.txt` in the same folder holds the timings of the last shortcut snip and the window class of the snip screen. No keys or pictures.
- **Start with Windows** (off by default) adds `HKCU\...\Run\SwiftSnip`. `--uninstall` removes it and closes the running copy.
- **Preset keys work after Win+Shift+S** (on by default) installs a low-level keyboard hook. It watches for that shortcut, then for a preset key while the snip screen is up. Keys are not stored. At the shortcut, a picture of the screen is held in memory until the snip screen closes.

## Appearance
Follows rustyfiles' `look.json` colours, font and text size. Window materials (Mica, Acrylic, glass) are not implemented.

## Build
`sh build.sh` on Linux with mingw-w64. Pushing a `vX.Y.Z` tag builds and publishes a release.

## Tested
Under Wine on Linux (no Windows Snipping Tool there): Win+Shift+S then a preset key, and that the key types normally otherwise; settings, live outline, preset and snip-mode hotkeys, saving a preset, saved image sizes, `--uninstall`.
Not yet tested on real Windows: closing the Snipping Tool screen, display scaling, several monitors, clipboard paste, Start with Windows, install/update/remove through rustyfiles.
