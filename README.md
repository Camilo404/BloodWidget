# <img src="docs/icon.png" width="40" alt=""> BloodWidget

A small desktop widget for Windows, written in [Blood](https://github.com/anomalyco/blood) with a thin layer of C.

It shows the clock and the moon, what is playing, and live graphs of CPU, RAM, GPU and network use. Leave it at a screen edge or corner and it folds into a small gauge; point at it and it opens again.

![The open widget, its settings, the gauges it folds into along the top or bottom edge, on the taskbar, in a corner, and at a side, and three other drawings of the music](docs/preview.png)

## Features

- **Clock and sky:** 12-hour or 24-hour clock and date, under a sky that follows the hour. The sun crosses it by day and the moon by night, in its current phase; point at it to read the phase and the days left until it is full. Eclipses of the moon darken it minute by minute, and turn it red while they are total. Shooting stars fall now and then at night, and more often during the main meteor showers; point at the sky on those days to read which one it is. All of it is worked out without the internet. Sunrise and sunset are always drawn at 6:00 and 18:00, and an eclipse is announced if it falls in those hours of the night: the widget does not know where you are.
- **Music:** cover, title, progress and sound bars for whatever is playing through the Windows media controls. Click the cover to play or pause, and scroll over it to change song, or hold Ctrl while scrolling to change the volume. Click the bar under the sound to jump to another moment, if the player allows it. Click the drawing of the sound to change it: bars, waves that travel with the sound, an oscilloscope, or the cover printed in dots, with a ring on every beat. The accent color comes from the cover.
- **Meters:** the last minute of CPU, RAM and GPU use, and of the download speed, with the upload speed beside it. The network graph adjusts its scale to the busiest second it shows. Point at a graph to read a past value, or at the title of CPU or RAM to see which program uses the most; a red meter shows it while the pointer is on the widget. A meter turns red when its use stays at 90% or more, or when the GPU stays at 85 °C or more, for five seconds. Those limits can be changed.
- **Cat:** a small cat walks along the CPU graph. It sweats when the GPU is close to its heat limit, dances to the music and sleeps from 23:00 to 6:00. Sitting, it looks at the pointer; hold the pointer over it to stroke it. A hit on the widget scares it. The settings can send it away.
- **Docking:** drag or throw it to an edge or corner, and it folds into a gauge there. Thrown, it bounces off the edges of the screen, and each hit shakes the bars.
- **On the taskbar:** drag it down onto the Windows taskbar and let go, and it stays there, in the free space between the icons, with the meters and the cover and sound bars of the song; point at them and the widget opens upwards. If there is no room, it waits just above the taskbar until there is. This needs the taskbar of the main screen, at the bottom and always visible.
- **Modules:** reorder or hide each part from the list in the top bar.
- **Settings:** the same list changes the clock format, the alarm limits, the language, whether the widget starts with Windows, and whether it tells you about new versions.
- **Out of the way:** keep it above other windows or on the desktop. While on top, it hides when a full-screen app covers its monitor. It also follows the Windows setting for turning animations off.

The interface is in Spanish or English, following Windows; the settings can change it. GPU readings come from the NVIDIA driver when there is one, and from the Windows performance counters for any other card; the temperature then depends on the card's driver. With several cards, the counters follow the one with the most memory of its own. Without a GPU, its meter is left out.

## Download

Get `BloodWidget-Setup.exe` from the [latest release](https://github.com/Camilo404/BloodWidget/releases/latest) and run it. It installs the widget for your user, without administrator rights, and adds it to the Start menu and to the installed apps of Windows. It needs 64-bit Windows 10 or 11. It is not signed, so Windows may show a warning the first time.

When there is a new version, an arrow appears in the top bar: click it and the widget downloads it, installs it and opens again.

To use it without installing, get `widget.exe` instead. There the arrow opens the download page.

## Requirements to build

- Windows, 64-bit
- Blood 0.0.21 and Clang 16 or later, both on `PATH`
- Visual Studio Build Tools with the C++ desktop workload
- A Windows 10 or 11 SDK. `scripts/build.ps1` uses the newest one installed, unless there is one unpacked in `%LOCALAPPDATA%\Programs\WindowsSdk-10.0.26100` with `Include` and `Lib` folders, from the NuGet packages `Microsoft.Windows.SDK.CPP` and `Microsoft.Windows.SDK.CPP.x64`.

## Build and run

```powershell
blood pkg fetch          # the first time: download the packages
.\scripts\build.ps1              # run the tests and build widget.exe
.\scripts\build.ps1 -SkipTests   # build only
.\scripts\build.ps1 -Installer   # also make BloodWidget-Setup.exe; needs Inno Setup 6
.\widget.exe
```

Close the widget before building again: Windows cannot replace a program that is running.

To start it with Windows, use the list in the top bar, or run:

```powershell
.\scripts\autostart.ps1
.\scripts\autostart.ps1 -Remove
```

## Releases

GitHub builds and tests every change to `main`. To publish a version, change it in `package.blood` and `src/app/release.blood`, and push a tag with the same number, such as `v0.2.0`: the release is created with its installer and its `widget.exe`. Keep the name `BloodWidget-Setup.exe`: installed widgets look for it to update.

## Project layout

| Path | What it holds |
|---|---|
| `src/app/` | The program itself: the window and event loop (`main`), everything the widget knows and the events it handles (`state`), what each event does (`update`), the images sent to the window (`uploads`), the card with its top bar, and the version |
| `src/features/` | One folder for each part of the widget, with its rules, its drawing and its tests |
| `src/platform/` | The `Windows` service, the only way from Blood to the C code |
| `src/shared/` | What every part uses: motion, words in both languages, colors, fonts and the dots of the pictures |
| `native/` | The C code: `media/` for music and sound, `metrics/` for the meters, `system/` for the window, starting with Windows and updates |
| `installer/` | The Inno Setup installer and the icon |
| `scripts/` | Building the widget, and starting it with Windows |

The parts in `src/features/`:

| Folder | What it covers |
|---|---|
| `board/` | The modules, their order and the list that changes them |
| `clock/` | Time and date |
| `dock/` | Docking, throwing, folding into a gauge and waking up |
| `meters/` | Readings, alarms and graphs |
| `music/` | The player and the drawings of the sound |
| `pet/` | The cat |
| `settings/` | The settings, and saving everything to disk |
| `sky/` | Sun, moon, eclipses and meteors |

In each folder, `*_view.blood` draws and the other files hold the rules, except `graph.blood` and `fur.blood`, which help to draw. All of it is one Blood namespace, `testblood`: the folders are for people, so moving a file needs no other change in the Blood code.

Tests sit next to the code they cover, in `*_tests.blood`, and in `native/tests.c` for the C code. They replace the `Windows` service with a pretend one where they need to control the time or the pointer.

## Data

The position, the module list and the settings are saved in `%LOCALAPPDATA%\BloodWidget`. Deleting that folder resets the widget.

The widget only uses the internet for new versions. The installer offers that notice, and the settings can turn it on or off; without the installer it is off at first. While it is on, the widget asks GitHub once a day for the number of the latest release. It downloads the new version only when you click the arrow.

The sound bars listen to the speakers' output, never to a microphone, and no audio is stored.

## License

[MIT](LICENSE)
