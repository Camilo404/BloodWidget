# <img src="docs/icon.png" width="40" alt=""> BloodWidget

A small desktop widget for Windows and Linux: clock and sky, music, and live CPU, RAM, GPU, network and battery meters. Leave it at a screen edge or on the taskbar and it folds into a gauge; point at it and it opens again. Written in [Blood](https://github.com/anomalyco/blood) with a thin layer of C.

![The open widget, the two pages of its settings, the gauges it folds into along the top or bottom edge, on the taskbar, in a corner and at a side, the ambient mode, the tools that pick a color and copy text from the screen, and the light, night and pink themes](docs/preview.png)

## Download

Get `BloodWidget-Setup.exe` from the [latest release](https://github.com/Camilo404/BloodWidget/releases/latest). It needs 64-bit Windows 10 or 11, and no administrator rights. It is not signed, so Windows may show a warning the first time.

To run it without installing, get `widget.exe` instead.

### Linux

The release has a package for each system, all for 64-bit Intel and AMD:

```sh
sudo pacman -U ./blood-widget-*.pkg.tar.zst   # Arch and its relatives
sudo dnf install ./blood-widget-*.rpm         # Fedora
sudo apt install ./blood-widget_*.deb         # Debian
```

Then open BloodWidget from the app launcher. It needs a graphics driver with Vulkan. What it can do depends on the desktop:

| Desktop | What to expect |
|---|---|
| Hyprland | Everything here except docking on a taskbar |
| KDE Plasma, Sway and others with the layer shell | The same, but it covers the bars at the edges and does not hide behind full-screen apps |
| GNOME and X11 | It runs as an X11 window, through XWayland on GNOME. GNOME may keep it above when you send it to the desktop |

## Features

- **Docking:** drag or throw it to an edge or a corner. At the edges, the gauge shows the hour, the cover, the sound and the meters in numbers; in a corner, the hour, the date and the meters. Along the top, the bottom or the taskbar there is room for four meters: the first four in your order.
- **Size:** drag the dotted corner of the open widget to make it from 75% to 160% of its size, or click SIZE in the settings. On the taskbar it shrinks if it has to, and takes its size back when you drag it out.
- **Taskbar:** drop it on the Windows taskbar and it stays in the free space between the icons, or just above while there is no room. It needs the taskbar of the main screen, at the bottom and always visible. Only on Windows.
- **Clock and sky:** the sun and the moon cross the sky with the hour, with the real phase, lunar eclipses and meteor showers, all worked out offline. Click CITY in the settings to choose the nearest city in your time zone, and the sun rises and sets at its real time; point at the sun to read the hours. Until you choose one, they are 6:00 and 18:00.
- **Music:** whatever plays through the media controls of Windows, or through MPRIS on Linux, drawn as bars, waves, an oscilloscope or a printed cover. If a song plays but this PC makes no sound for five seconds, it says so: it may be muted, or playing on another device, as Spotify can do.
- **Meters:** CPU, RAM, GPU and network use, with the busiest program. One shows its last minute as a graph and the others are bars; click a bar to open its graph instead. They turn red when use or GPU heat stays high; you choose the limits.
- **Battery:** in a laptop, one more meter with the charge and the time left, or the time until it is full. It turns red at 20% if it is not plugged in.
- **Tools:** COLOR freezes the screen and shows it enlarged around the pointer; click, or move with the arrow keys and press Enter, and the color is copied as `#D4213D`. The last eight stay in the widget, and a click copies one again. TEXT copies the words inside the area you drag over, in any window or picture, read by Windows itself in the languages you have installed; it can mistake a letter, so check what matters. Esc leaves both. Only on Windows.
- **Cat:** it walks along the open graph, dances to the music and sleeps at night or when the battery is low. It runs after the pointer when you move it over the graph, watches the falling stars, and stays up the night a meteor shower is at its peak. It can be sent away.
- **Ambient mode:** after 2, 5 or 10 minutes without touching the PC, the clock, the sky and the cover fill the screen where the widget is, and the music is handled there as in the widget. The pointer hides when it stays still; Esc or the X brings everything back. The moon in the top bar starts it at once. It waits while a full-screen app is open there or a program keeps the display on, such as a video. It is off until you turn it on in the settings.
- **Themes:** dark, pink, light or night; click THEME in the settings. Choose auto to have the light one while the sun is up and the night one after sunset, at the hours of your city. The dark one takes its color from the cover of the song, and the others keep their own.
- **Settings:** one page to choose and reorder the parts, and another for the clock format, the ambient mode, the size, the theme, the city, the alarms, the language (English or Spanish), starting with the PC, and notices of new versions. Scroll, or drag the bar at the right, to see them all.
- **Finding it:** open it again and the widget that is already running unfolds and comes to the front for a few seconds.
- **Out of the way:** keep it on top or on the desktop. On top, it hides behind full-screen apps. It follows the setting of the system for animations.

| On the music | What it does |
|---|---|
| Click the cover | Play or pause |
| Scroll over the cover | Change song; with Ctrl, the volume |
| Scroll over the drawing of the sound | Change the volume |
| Click the bar under the sound | Jump to that moment, if the player allows it |
| Click the drawing of the sound | Change the drawing |

GPU readings come from the NVIDIA driver, or from the Windows performance counters for other cards, where the temperature may be missing. On Linux they come from the NVIDIA driver or from the kernel for AMD and Intel cards. For Intel, the use and the memory are what your own programs say they take, so what other users run is not counted; it needs Linux 5.19 or later, and the temperature is missing in most of them. In a laptop with two cards, the widget lets the NVIDIA one sleep and shows the other meanwhile.

## Privacy

- The settings stay in `%LOCALAPPDATA%\BloodWidget`, or in `~/.config/BloodWidget` on Linux. Delete that folder to reset the widget.
- It listens to the speakers' output to draw the sound, never to a microphone, and stores no audio.
- The color and text tools look at the screen only when you click them. The picture stays in memory, is read on this PC and is forgotten at once; only the last colors are saved.
- It uses the internet for new versions only if you turn that on: it asks GitHub once a day, and downloads nothing until you click the arrow in the top bar. On Linux it takes the package of your system, checks its SHA-256 and opens the new version: a widget in `~/.local` is replaced there, and one installed from a package asks for your password to install the new package. If it cannot, it opens the page of the release.
- On Linux, some players such as Spotify give the address of the cover and not the picture, so the widget downloads it from there.

## Build

### Windows

You need 64-bit Windows, Blood 0.0.25 and Clang 16 or later on `PATH`, the Visual Studio Build Tools with the C++ desktop workload, and a Windows 10 or 11 SDK. The installer also needs Inno Setup 6.

```powershell
blood pkg fetch                  # the first time
.\scripts\build.ps1              # test and build widget.exe
.\scripts\build.ps1 -SkipTests   # build only
.\scripts\build.ps1 -Installer   # also make BloodWidget-Setup.exe
```

Close the widget first: Windows cannot replace a program that is running.

### Linux

```sh
scripts/build.sh                  # test and build ./widget
scripts/build.sh --skip-tests     # build only
scripts/build.sh --install        # also put it in ~/.local, without a package
scripts/build.sh --uninstall      # take it away from ~/.local and keep the settings
scripts/build.sh --fetch          # only download the tools
scripts/package.sh arch fedora debian   # make the packages in dist/, with Docker or Podman
```

You need Clang 19 or later, `curl`, `git`, `patch`, `pkg-config`, `unzip` and the development files listed in `packaging/blood-widget.spec`. The first build downloads Blood, its interface packages and wgpu-native to `~/.local/share/blood`, and checks them. The interface is built from source with `scripts/ui-linux.patch`, which lets a panel have a place on the screen and show pictures.

## Project layout

| Path | What it holds |
|---|---|
| `src/app/` | The window, the state and the events |
| `src/features/` | One folder for each part: `ambient`, `board`, `clock`, `dock`, `meters`, `music`, `pet`, `settings`, `sky` and `tools` |
| `src/platform/` | The `Windows` service, the only way from Blood to C |
| `src/shared/` | Motion, words, colors and fonts |
| `native/` | The C code: `windows/` and `linux/` have the same functions for each system, and `shared/` what both use: the sound and color math, and in `widget.h` the data they hand to Blood, which must match `src/platform/windows.blood` |
| `installer/`, `packaging/`, `scripts/` | The installer for Windows, the packages for Linux and the builds |

`*_view.blood` files draw and the others mostly hold the rules. Tests sit beside them in `*_tests.blood`, and in `native/windows/tests.c` and `native/linux/tests.c` for the C code.

GitHub tests every change to `main`. To publish a version, change it in `package.blood` and `src/app/release.blood`, and push a tag with that number, such as `v1.2.3`. Keep the name `BloodWidget-Setup.exe`, and Linux packages that start with `blood-widget` and end in `.pkg.tar.zst`, `.rpm` and `.deb`: installed widgets look for them to update.

## License

[MIT](LICENSE)
