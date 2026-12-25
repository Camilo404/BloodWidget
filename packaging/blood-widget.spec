# scripts/package.sh fedora fills in the version and runs this inside Fedora.
%global debug_package %{nil}
Name: blood-widget
Version: @VERSION@
Release: 1%{?dist}
Summary: Desktop widget with a clock, music and system meters
License: MIT AND OFL-1.1
URL: https://github.com/Camilo404/BloodWidget
ExclusiveArch: x86_64
BuildRequires: clang curl git patch unzip pkgconf-pkg-config
BuildRequires: dbus-devel fontconfig-devel freetype-devel gdk-pixbuf2-devel glib2-devel harfbuzz-devel libcurl-devel
BuildRequires: libxcb-devel libxkbcommon-devel pulseaudio-libs-devel systemd-devel wayland-devel
Requires: vulkan-loader hicolor-icon-theme
Recommends: mesa-vulkan-drivers xdg-utils

%description
A small desktop widget: clock and sky, music, and live CPU, RAM, GPU and network
meters. Leave it at a screen edge and it folds into a gauge.

%build
cd "$WIDGET_SOURCE"
./scripts/build.sh $WIDGET_BUILD_OPTIONS

%install
cd "$WIDGET_SOURCE"
./scripts/install-files.sh %{buildroot}/usr /usr

%files
/usr/bin/blood-widget
/usr/share/applications/blood-widget.desktop
/usr/share/icons/hicolor/128x128/apps/blood-widget.png
%license /usr/share/licenses/blood-widget
