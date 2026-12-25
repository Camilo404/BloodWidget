#!/usr/bin/env bash
# Makes the packages in dist/: scripts/package.sh arch|fedora|debian... [--skip-tests]
# Each one is built inside its own system, in a container of Docker or Podman.
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")/.."
root=$PWD
version=$(sed -nE 's/^ *version: "([0-9.]+)".*/\1/p' package.blood)

inside() {
    export BLOOD_TOOLS=/tools XDG_CACHE_HOME=/tmp/cache HOME=/tmp/home WIDGET_SOURCE=/tmp/widget
    case $1 in
    arch)
        pacman -Syu --noconfirm --needed base-devel clang git patch unzip curl dbus fontconfig freetype2 gdk-pixbuf2 glib2 harfbuzz \
            libpulse libxcb libxkbcommon vulkan-icd-loader wayland >/tmp/setup.log 2>&1 || { tail -20 /tmp/setup.log; exit 1; } ;;
    fedora)
        # shellcheck disable=SC2046
        dnf install -y rpm-build $(sed -n 's/^BuildRequires: //p' packaging/blood-widget.spec) >/tmp/setup.log 2>&1 || { tail -20 /tmp/setup.log; exit 1; } ;;
    debian)
        export DEBIAN_FRONTEND=noninteractive
        { apt-get update && apt-get install -y --no-install-recommends ca-certificates clang curl dpkg-dev git patch pkg-config unzip libdbus-1-dev \
            libfontconfig-dev libfreetype-dev libgdk-pixbuf-2.0-dev libglib2.0-dev libharfbuzz-dev libcurl4-openssl-dev libxcb1-dev libxcb-randr0-dev \
            libxcb-shape0-dev libxkbcommon-dev libpulse-dev libsystemd-dev libwayland-dev; } >/tmp/setup.log 2>&1 || { tail -20 /tmp/setup.log; exit 1; } ;;
    esac
    mkdir -p "$HOME"
    cp -r /source "$WIDGET_SOURCE"
    cd "$WIDGET_SOURCE"
    case $1 in
    arch)
        mkdir /tmp/make
        sed "s/@VERSION@/$version/" packaging/PKGBUILD > /tmp/make/PKGBUILD
        chown -R nobody /tmp/make /tmp/widget /tmp/home
        cd /tmp/make
        setpriv --reuid=nobody --regid=nobody --clear-groups env PKGEXT=.pkg.tar.zst makepkg --nodeps
        cp ./*.pkg.tar.zst /out/ ;;
    fedora)
        sed "s/@VERSION@/$version/" packaging/blood-widget.spec > /tmp/blood-widget.spec
        rpmbuild -bb --define '_topdir /tmp/rpm' /tmp/blood-widget.spec
        cp /tmp/rpm/RPMS/x86_64/*.rpm /out/ ;;
    debian)
        # shellcheck disable=SC2086
        ./scripts/build.sh ${WIDGET_BUILD_OPTIONS:-}
        ./scripts/install-files.sh /tmp/deb/usr /usr
        mkdir -p /tmp/deb/DEBIAN /tmp/deb/usr/share/doc/blood-widget /tmp/shlibs/debian
        cat /tmp/deb/usr/share/licenses/blood-widget/* > /tmp/deb/usr/share/doc/blood-widget/copyright
        rm -r /tmp/deb/usr/share/licenses
        touch /tmp/shlibs/debian/control
        depends=$(cd /tmp/shlibs && dpkg-shlibdeps -O /tmp/deb/usr/bin/blood-widget | sed 's/^shlibs:Depends=//')
        sed "s/@VERSION@/$version/; s/@DEPENDS@/$depends/" packaging/control > /tmp/deb/DEBIAN/control
        dpkg-deb --root-owner-group --build /tmp/deb "/out/blood-widget_$version-1_amd64.deb" ;;
    esac
    chown "$OWNER" /out/*
}

if [[ ${1:-} == --inside ]]; then inside "$2"; exit; fi

options='' systems=()
for option in "$@"; do
    case $option in
    --skip-tests) options=--skip-tests ;;
    arch) systems+=("arch archlinux:latest") ;;
    fedora) systems+=("fedora fedora:latest") ;;
    debian) systems+=("debian debian:stable") ;;
    *) sed -n 2p "$0" >&2; exit 2 ;;
    esac
done
[[ ${#systems[@]} -gt 0 ]] || { sed -n 2p "$0" >&2; exit 2; }
engine=$(command -v docker || command -v podman) || { echo 'Docker or Podman is missing.' >&2; exit 1; }
tools=${BLOOD_TOOLS:-${XDG_DATA_HOME:-$HOME/.local/share}/blood}
./scripts/build.sh --fetch
mkdir -p dist
for system in "${systems[@]}"; do
    read -r name image <<<"$system"
    echo "== $name"
    "$engine" run --rm --security-opt label=disable -v "$root:/source:ro" -v "$tools:/tools:ro" -v "$root/dist:/out" \
        -e OWNER="$(id -u):$(id -g)" -e WIDGET_BUILD_OPTIONS="$options" -w /source "docker.io/library/$image" ./scripts/package.sh --inside "$name"
done
ls -1 dist
