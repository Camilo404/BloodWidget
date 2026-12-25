#!/usr/bin/env bash
# Tests and builds the widget on Linux: scripts/build.sh [--skip-tests] [--install | --uninstall | --fetch]
# --install puts it in ~/.local, and --fetch only downloads the tools. scripts/package.sh makes packages.
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")/.."
root=$PWD
tests=1 install='' fetch=''
for option in "$@"; do
    case $option in
    --skip-tests) tests='' ;;
    --fetch) fetch=1 ;;
    --install) install=1 ;;
    --uninstall)
        ./scripts/install-files.sh --remove "$HOME/.local"
        rm -f "${XDG_CONFIG_HOME:-$HOME/.config}/autostart/blood-widget.desktop"
        echo "Removed. The settings stay in ${XDG_CONFIG_HOME:-$HOME/.config}/BloodWidget."
        exit ;;
    *) sed -n 2,3p "$0" >&2; exit 2 ;;
    esac
done

blood=0.0.21 commit=37743b769c9addf5c6ed0357caede6d6e8979992 wgpu=29.0.1.1
tools=${BLOOD_TOOLS:-${XDG_DATA_HOME:-$HOME/.local/share}/blood}
work=${XDG_CACHE_HOME:-$HOME/.cache}/blood-widget
needed=(curl git unzip)
[[ $fetch ]] || needed+=(clang patch pkg-config)
for tool in "${needed[@]}"; do
    command -v "$tool" >/dev/null || { echo "$tool is missing. See the requirements in README.md." >&2; exit 1; }
done
mkdir -p "$tools" "$work"
load=$(mktemp -d)
trap 'rm -rf "$load"' EXIT

download() {
    curl -fsSL --retry 3 -o "$load/$2" "$1/$2"
    (cd "$load" && grep "  $2\$" "$root/.github/blood.sha256" | sha256sum -c --quiet)
}

if [[ ! -x $tools/$blood/blood ]]; then
    echo "Downloading Blood $blood"
    download "https://github.com/anomalyco/blood/releases/download/v$blood" "blood-$blood-linux-x86_64.tar.gz"
    mkdir "$load/blood"
    tar -xzf "$load/blood-$blood-linux-x86_64.tar.gz" -C "$load/blood"
    mkdir -p "$tools/$blood"
    cp -r "$load/blood/." "$tools/$blood/"
fi
gpu=$tools/wgpu-native-$wgpu
if [[ ! -x $gpu/bin/clang ]]; then
    echo "Downloading wgpu-native $wgpu"
    download "https://github.com/gfx-rs/wgpu-native/releases/download/v$wgpu" wgpu-linux-x86_64-release.zip
    unzip -q "$load/wgpu-linux-x86_64-release.zip" -d "$load/wgpu"
    mkdir -p "$gpu/lib" "$gpu/bin"
    cp -r "$load/wgpu/include" "$gpu/"
    cp "$load/wgpu/lib/libwgpu_native.a" "$gpu/lib/"
    # Blood trusts the headers beside its compiler, so this stands beside the ones of wgpu.
    cat > "$gpu/bin/clang" <<'WRAPPER'
#!/bin/sh
prefix=$(dirname "$(dirname "$(readlink -f "$0")")")
exec "${WIDGET_CLANG:-/usr/bin/clang}" -DUI_LINUX_HAS_WGPU=1 -I"$prefix/include" -L"$prefix/lib" -Wno-unused-command-line-argument "$@"
WRAPPER
    chmod +x "$gpu/bin/clang"
fi
source=$tools/source-$blood
if [[ $(git -c safe.directory='*' -C "$source" rev-parse HEAD 2>/dev/null) != "$commit" ]]; then
    echo "Downloading the packages of Blood"
    git -c advice.detachedHead=false clone -q --depth 1 --branch "v$blood" --filter=blob:none --sparse https://github.com/anomalyco/blood.git "$load/source"
    git -C "$load/source" sparse-checkout set pkg/abi pkg/ui pkg/verify
    [[ $(git -C "$load/source" rev-parse HEAD) == "$commit" ]] || { echo "The tag v$blood is not the expected commit." >&2; exit 1; }
    rm -rf "$source"
    mv "$load/source" "$source"
fi

[[ $fetch ]] && exit

# On Linux the packages of the interface are built from source, with the patch that lets a panel have a place.
stamp=$(cat scripts/ui-linux.patch "$0" | sha256sum)
if [[ $(cat "$work/stamp" 2>/dev/null) != "$stamp" ]]; then
    rm -rf "$work/pkg"
    cp -r "$source/pkg" "$work/pkg"
    patch -s -d "$work" -p1 < scripts/ui-linux.patch
    cat > "$work/workspace.blood" <<'MEMBERS'
Workspace {
    members: ["app", "pkg/abi", "pkg/ui", "pkg/ui/app", "pkg/ui/authority", "pkg/ui/doc", "pkg/ui/handoff", "pkg/ui/render_plan", "pkg/ui/tokens", "pkg/verify"]
}
MEMBERS
    echo "$stamp" > "$work/stamp"
fi
mkdir -p "$work/app"
rm -rf "$work/app/src" "$work/app/native"
cp -rp src native "$work/app/"
# Each system keeps this header in another place, and Blood only takes the common ones.
mkdir -p "$work/app/native/linux/system"
cp -p "$(pkg-config --variable=libdir glib-2.0)/glib-2.0/include/glibconfig.h" "$work/app/native/linux/system/"
sed -E 's/^( *deps:).*/\1 [Dep { name: "ui", allow_ffi: true }, Dep { name: "ui.app", allow_ffi: true }]/' package.blood > "$work/app/package.blood"

export PATH=$tools/$blood:$PATH BLOOD_CC=$gpu/bin/clang
if [[ $tests ]]; then
    # shellcheck disable=SC2046
    clang -std=c23 -D_GNU_SOURCE -O1 -Wall -Wextra native/linux/tests.c native/linux/gpu.c $(pkg-config --cflags --libs gdk-pixbuf-2.0 libcurl) -lm -o "$load/tests"
    "$load/tests"
    (cd "$work/app" && blood test src)
fi
(cd "$work/app" && blood build testblood.main -o "$work/widget")
mv "$work/widget" widget
echo "Built $root/widget"

if [[ $install ]]; then
    ./scripts/install-files.sh "$HOME/.local"
    echo "Installed as ~/.local/bin/blood-widget"
fi
