# Shrimp

Compress, crop, trim and convert videos directly from KDE Dolphin. Shrimp uses Qt 6 and FFmpeg to process files locally.

Right-click one local video in KDE Dolphin and open **Shrimp**.

- **Compress or Edit Video…** opens the full editor.
- **Export with Last Settings** runs the last successful editor preset on the full clip.
  If there is no saved preset, the editor opens. A missing GPU can fall back to
  the same codec on the CPU. If the codec is unavailable, Shrimp asks you to use the editor.
- **Convert…** opens a small picker using the same encoder cache as the editor.
  Select MP4, WebM or MKV, then click a CPU or GPU codec to save a copy with
  the original frame rate, resolution and audio enabled, without a size limit.
- **Compress to 8 MB**, **16 MB** and **25 MB** export H.264 MP4 with audio
  enabled and automatic sizing. These shortcuts prefer a working GPU encoder
  and use the CPU when no H.264 GPU encoder was detected.

Quick exports save beside the original and leave the editor preset alone. For example,
a 16 MB export of `clip.mov` becomes `clip-16MB.mp4`, then `clip-16MB-2.mp4` if needed.
Plasma shows the export stage, progress and a cancel action for quick exports and editor
exports. When the Plasma job service is unavailable, quick exports use a progress dialog.

## Editor

The editor starts with a 10 MB ceiling. Pick a preset or enter a custom limit
(1 MB = 1,000,000 bytes), then click **Export video** or press Ctrl+S.
The suggested output is a new file beside the original. Click the filename to edit
the full path or use the folder icon to choose a destination. Existing files are never replaced.

- **Size** offers 8, 10, 16, 25 and 50 MB shortcuts and an editable limit. Turn off
  its switch for constant-quality encoding when edits need a new encode.
- Drag the white handles on the thumbnail strip to trim. Click between them to seek.
  You can also click **Start** or **End** to set a cut at the playhead, or type seconds
  directly. Space plays or pauses. **Reset** restores the full clip.
- **Free** starts with the entire video. Drag to draw a crop or drag any corner to
  change its width and height independently. Drag outside the box to draw a new one.
- **Classic** starts with a centered box or keeps the crop you already drew.
  Drag the box to position it. Its corners resize it with the aspect ratio locked.
- In either mode, drag inside to move the crop, choose an aspect button to center
  a new crop, or right-click the preview or choose **Original** to reset.
- **Convert to** selects the container and video encoder. The extension follows
  the container. MP4, WebM and MKV are also inputs, along with MOV and AVI.
  Select **Mute** to remove audio.
- **Auto size** may lower resolution for a tight limit. Check the output dimensions
  before exporting. **Keep size** retains the selected dimensions, rounded down
  to even pixels where needed for encoding.

## Encoders and remembered settings

The first launch tests encoders with small synthetic clips in the background.
Shrimp reuses the results for up to seven days in
`$XDG_CACHE_HOME/shrimp/encoders.json` (normally `~/.cache/shrimp/encoders.json`).
It checks local file and device metadata at startup and rescans when FFmpeg, tracked
libraries, the kernel or available GPU devices change. Press **Ctrl+R** in the
editor to rescan immediately. Opening a video still reads its metadata and builds
its thumbnail strip.

The codec menu shows CPU and GPU choices for the selected container. Hover over
an entry for its FFmpeg encoder name and, for VA-API, the selected render device.

| Container | Video choices when available | Audio |
| --- | --- | --- |
| MP4 | H.264, H.265 (HEVC), AV1, H.266 (VVC) | AAC |
| WebM | VP9, AV1 | Opus |
| MKV | H.264, H.265, AV1, VP9, H.266 | AAC |

The detector checks libx264, libx265, libvpx-vp9, SVT-AV1 (with libaom and rav1e
as alternatives), and libvvenc. Hardware paths include NVENC, VA-API and Quick
Sync. It offers one working implementation of each kind per codec. Individual
GPUs can still impose limits on frame dimensions. If an export fails, try the
CPU option. GPU selection applies to encoding. A compatible stream copy skips
the encoder entirely.

Successful editor exports save the size limit and switch, container, codec, CPU/GPU
preference, resolution cap, frame rate and mute choice locally in
`$XDG_CONFIG_HOME/shrimp/presets.ini` (normally `~/.config/shrimp/presets.ini`).
Silent clips leave the mute preference alone. Crop, trim and file paths stay
specific to the clip. If the selected encoder disappears, Shrimp prefers the
same codec on another backend, then a compatible default. To reset the defaults,
remove the settings file with the editor closed.

## Build and install on Linux

Use CMake 3.22+, a C++20 compiler, Qt 6.8+ Widgets, Concurrent, D-Bus, SVG image plugin, Multimedia with its FFmpeg backend,
KDE Frameworks 6 JobWidgets,
and FFmpeg with ffprobe, libx264, AAC, libvpx-vp9 and libopus. Tests use Qt Test,
FFmpeg 7+ and optionally KF6 KIO for Dolphin service-menu checks. With `dbus-run-session`
installed, an isolated test checks progress, completion and cancellation over D-Bus.

On Arch or CachyOS the relevant packages include `base-devel`, `cmake`, `qt6-base`,
`qt6-svg`, `qt6-multimedia`, `qt6-multimedia-ffmpeg`, `ffmpeg`, `kjobwidgets`, `kio` and `dolphin`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build -j4
ctest --test-dir build --output-on-failure
cmake --install build
```

Set the install prefix at configure time. The generated service menu uses the absolute
executable path so Dolphin need not have the install directory on its PATH.
If an existing Dolphin window has cached its menus, reopen it. The executable also
accepts one local path or opens a file chooser when run without arguments.
The shortcuts call `shrimp --last FILE`, `shrimp --convert FILE` or
`shrimp --compress 16 FILE` (also 8 or 25, with 10 still accepted from the command line). The hidden application entry in
`share/applications` gives Plasma a name and icon for export jobs.

To uninstall this per-user installation, remove the files listed in
`build/install_manifest.txt` after checking the paths.

## Export behavior

FFmpeg copies compatible streams when no re-encoding is needed and the input fits.
For generous limits it can try a quality pass. Tighter limits use two passes
with libx264 and libvpx-vp9, or one bitrate-controlled pass with other encoders.
Shrimp checks the actual byte count and can retry at a lower bitrate.
If the clip still cannot fit, no result is published. Output and pass logs live in a
private temporary directory in the destination folder until a successful atomic rename.

The first video stream and, unless muted, first audio track are selected. Encoded audio
is stereo. Extra tracks, subtitles, chapters and source metadata are omitted. Encoding
uses 4:2:0 SDR, with 10-bit input for libvvenc and 8-bit input otherwise. PQ and HLG sources that need re-encoding are rejected to avoid
silently losing their HDR appearance. Preview support depends on Qt Multimedia.

The editor uses Qt Widgets. Video planning and the FFmpeg runner live separately
in the Qt Core library target `video`. KDE integration is a KIO service menu.
The size policy follows Papo’s video planner, including the budget, resolution
ladder and retry calculations derived from [DeepShrink](https://github.com/deeplabua/deepshrink)
by Alexander Pervushen. See [the MIT notice](LICENSE-deepshrink-MIT.txt).

The editor and conversion picker use Papo’s Graphite and Light palettes according
to the desktop theme. [Shared design tokens](src/tokens.h) use the sRGB values from
Papo’s offline design reference (`assets/tokens.css`). The control groups follow
`Papo-D7-mock.html`, and the editor layout and timeline follow `Papo-D7d-mock.html`.
The stage stays dark in both themes. Shrimp uses the desktop’s interface font
and its fixed-width font for timecodes, numeric fields and export details.

## License

Shrimp is free software. You may redistribute it and modify it under the terms
of the [GNU General Public License](LICENSE) as published by the Free Software
Foundation, either version 3 or, at your option, any later version
(`GPL-3.0-or-later`). Shrimp comes without any warranty.

The portions adapted from DeepShrink retain their [MIT license and copyright notice](LICENSE-deepshrink-MIT.txt).
