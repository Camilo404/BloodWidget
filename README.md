# <img src="docs/icon.png" width="40" alt=""> BloodWidget

A small desktop widget for Windows: clock and sky, music, and live CPU, RAM, GPU and network meters. Leave it at a screen edge or on the taskbar and it folds into a gauge; point at it and it opens again. Written in [Blood](https://github.com/anomalyco/blood) with a thin layer of C.

![The open widget, the two pages of its settings, the gauges it folds into along the top or bottom edge, on the taskbar, in a corner, and at a side, and three other drawings of the music](docs/preview.png)

## Download

Get `BloodWidget-Setup.exe` from the [latest release](https://github.com/Camilo404/BloodWidget/releases/latest). It needs 64-bit Windows 10 or 11, and no administrator rights. It is not signed, so Windows may show a warning the first time.

To run it without installing, get `widget.exe` instead.

## Features

- **Docking:** drag or throw it to an edge or a corner. At the edges, the gauge shows the hour, the cover, the sound and the meters in numbers; in a corner, the hour, the date and the meters.
- **Taskbar:** drop it on the Windows taskbar and it stays in the free space between the icons, or just above while there is no room. It needs the taskbar of the main screen, at the bottom and always visible.
- **Clock and sky:** the sun and the moon cross the sky with the hour, with the real phase, lunar eclipses and meteor showers, all worked out offline. It does not know where you are: sunrise and sunset are always drawn at 6:00 and 18:00.
- **Music:** whatever plays through the Windows media controls, drawn as bars, waves, an oscilloscope or a printed cover.
- **Meters:** CPU, RAM, GPU and network use, with the busiest program. One shows its last minute as a graph and the others are bars; click a bar to open its graph instead. They turn red when use or GPU heat stays high; you choose the limits.
- **Cat:** it walks along the open graph, dances to the music and sleeps at night. It can be sent away.
- **Ambient mode:** after 2, 5 or 10 minutes without touching the PC, the clock, the sky and the cover fill the screen where the widget is, and the music is handled there as in the widget. The pointer hides when it stays still; Esc or the X brings everything back. The moon in the top bar starts it at once. It waits while a full-screen app is open there or a program keeps the display on, such as a video. It is off until you turn it on in the settings.
- **Settings:** one page to choose and reorder the parts, and another for the clock format, the ambient mode, the alarms, the language (English or Spanish), starting with Windows, and notices of new versions.
- **Out of the way:** keep it on top or on the desktop. On top, it hides behind full-screen apps. It follows the Windows setting for animations.

| On the music | What it does |
|---|---|
| Click the cover | Play or pause |
| Scroll over the cover | Change song; with Ctrl, the volume |
| Click the bar under the sound | Jump to that moment, if the player allows it |
| Click the drawing of the sound | Change the drawing |

GPU readings come from the NVIDIA driver, or from the Windows performance counters for other cards, where the temperature may be missing.

## Privacy

- The settings stay in `%LOCALAPPDATA%\BloodWidget`. Delete that folder to reset the widget.
- It listens to the speakers' output to draw the sound, never to a microphone, and stores no audio.
- It only uses the internet for new versions, and only if you turn that on: it asks GitHub once a day, and downloads nothing until you click the arrow in the top bar.

## Build

You need 64-bit Windows, Blood 0.0.21 and Clang 16 or later on `PATH`, the Visual Studio Build Tools with the C++ desktop workload, and a Windows 10 or 11 SDK. The installer also needs Inno Setup 6.

```powershell
blood pkg fetch                  # the first time
.\scripts\build.ps1              # test and build widget.exe
.\scripts\build.ps1 -SkipTests   # build only
.\scripts\build.ps1 -Installer   # also make BloodWidget-Setup.exe
```

Close the widget first: Windows cannot replace a program that is running.

## Project layout

| Path | What it holds |
|---|---|
| `src/app/` | The window, the state and the events |
| `src/features/` | One folder for each part: `ambient`, `board`, `clock`, `dock`, `meters`, `music`, `pet`, `settings` and `sky` |
| `src/platform/` | The `Windows` service, the only way from Blood to C |
| `src/shared/` | Motion, words, colors and fonts |
| `native/` | The C code: media, metrics, window, taskbar and updates |
| `installer/`, `scripts/` | The installer, the build and starting with Windows |

`*_view.blood` files draw and the others mostly hold the rules. Tests sit beside them in `*_tests.blood`, and in `native/tests.c` for the C code.

GitHub tests every change to `main`. To publish a version, change it in `package.blood` and `src/app/release.blood`, and push a tag such as `v0.6.0`. Keep the name `BloodWidget-Setup.exe`: installed widgets look for it to update.

## License

[MIT](LICENSE)
