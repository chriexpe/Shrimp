#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build a standalone download for GitHub Releases with the Flatpak CLI.
set -euo pipefail
cd "$(dirname "$0")/.."
id=io.github.chriexpe.Shrimp
branch=6.11
arch=$(flatpak --default-arch)
out="$PWD/build-flatpak"
mkdir -p "$out"
work=$(mktemp -d "$out/work.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
app="$work/app"
mkdir "$work/source" "$work/build"
cp -R CMakeLists.txt LICENSE LICENSE-deepshrink-MIT.txt assets kde packaging src "$work/source/"

flatpak build-init "$app" "$id" org.kde.Sdk org.kde.Platform "$branch"
flatpak build --bind-mount="/run/source=$work/source" --bind-mount="/run/build=$work/build" \
    --build-dir=/run/build "$app" sh -eu -c '
    cmake -G Ninja -S /run/source -B . -DCMAKE_INSTALL_PREFIX=/app \
        -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DSHRIMP_FLATPAK=ON
    cmake --build . --parallel 4
    cmake --install . --strip
    desktop-file-validate /app/share/applications/*.desktop
    appstreamcli validate --no-net /app/share/metainfo/*.xml
    appstreamcli compose --no-net --prefix=/ --origin="$1" \
        --data-dir=/app/share/app-info/xmls --icons-dir=/app/share/app-info/icons/flatpak \
        --result-root=/app /app
    test -s "/app/share/app-info/xmls/$1.xml.gz"
' sh "$id"
flatpak build-finish --command=shrimp --share=ipc --socket=wayland --socket=fallback-x11 \
    --socket=pulseaudio --device=dri --filesystem=xdg-videos:create \
    --talk-name=org.kde.JobViewServer "$app"

# Exercise the installed executable and actual media tools on the Platform, outside the SDK.
flatpak build --runtime --readonly --env=QT_QPA_PLATFORM=offscreen "$app" sh -eu -c '
    cd /tmp
    ffmpeg -v error -f lavfi -i testsrc2=size=1280x720:rate=60 -f lavfi -i sine \
        -t 4 -c:v libx264 -preset ultrafast -crf 5 -c:a aac sample.mp4
    test "$(stat -c %s sample.mp4)" -gt 8000000
    timeout 90 shrimp --compress 8 /tmp/sample.mp4
    test -s sample-8MB.mp4
    test "$(stat -c %s sample-8MB.mp4)" -le 8000000
    streams=$(ffprobe -v error -show_entries stream=codec_type -of csv=p=0 sample-8MB.mp4)
    echo "$streams" | grep -qx video
    echo "$streams" | grep -qx audio
'
flatpak build-export "$work/repo" "$app" stable
bundle="Shrimp-$arch.flatpak"
flatpak build-bundle --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo \
    "$work/repo" "$work/$bundle" "$id" stable
install -m644 "$work/$bundle" "$out/$bundle"
install -m755 "$work/build/shrimp-flatpak.desktop" "$out/shrimp-flatpak.desktop"
cd "$out"
sha256sum "$bundle" shrimp-flatpak.desktop > SHA256SUMS
echo "Packages in $out"
