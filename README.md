<img src="assets/shrimp.svg" align="right" width="96" alt="">

# Shrimp

Shrink a video to fit an upload limit, trim a clip or convert it to MP4, WebM
or MKV. Shrimp is a standalone Linux app. It processes files locally with Qt 6
and FFmpeg and always saves a new copy.

Launch **Shrimp** from your applications menu and choose a video, or use
**Open With → Shrimp** in your file manager. Choose a size and click **Export video**.
You can also [trim and crop](#editor) or [remove metadata](#random-filenames-and-metadata).

## Flatpak

With Flatpak installed, open the bundle in your software center or run the
following commands from the folder containing the download on x86-64.

```sh
flatpak install --user ./Shrimp-x86_64.flatpak
flatpak run io.github.chriexpe.Shrimp
```

The KDE runtime supplies Qt, FFmpeg and ffprobe on any supported Linux desktop.
You do not need Plasma or Dolphin. Available codecs depend on the runtime's
codec extensions and your GPU. The first install may download shared runtimes.
For direct downloads, install a newer bundle to update the app.

Shrimp can write to your **Videos** folder. When you open a file from elsewhere
through the desktop file picker, exports default to Videos. To save somewhere
else, click the folder icon to grant access to a destination directory.
Click the filename to edit it. Flatpak settings are separate from native settings.

See [building the Flatpak](packaging/README.md) to create a local bundle.

## Optional Dolphin shortcuts

The native KDE build installs a service menu by default. For Flatpak, you can
install the separate `shrimp-flatpak.desktop` file alongside the app with

```sh
install -Dm755 shrimp-flatpak.desktop "${XDG_DATA_HOME:-$HOME/.local/share}/kio/servicemenus/shrimp-flatpak.desktop"
```

Use one service menu at a time. Remove that file to uninstall the Flatpak
shortcuts. Right-click one local video in KDE Dolphin and open **Shrimp**.

- **Compress or Edit Video…** opens the full editor.
- **Export with Last Settings** runs the last successful editor preset on the full clip.
  If there is no saved preset, the editor opens. A missing GPU can fall back to
  the same codec on the CPU. If the codec is unavailable, Shrimp asks you to use the editor.
- **Convert…** opens a small picker using the same encoder cache as the editor.
  Select MP4, WebM or MKV, then click a CPU or GPU codec to save a copy with
  the original frame rate, resolution and audio enabled, without a size limit.
- **Anonymize Video** saves a randomly named copy with identifying metadata removed.
  It copies the video and audio streams without re-encoding or looking for encoders.
- **Compress (No Size Limit)** defaults to a constant-quality MP4 with the original
  frame rate and display dimensions (rounded to even pixels when necessary).
  It prefers AV1, then HEVC, using hardware when available. It copies compatible
  AAC or Opus audio. Video compression is lossy. Shrimp saves a new
  `clip-compressed.mp4` only if the result is smaller than the input.
- **Compress to 8 MB**, **16 MB** and **25 MB** default to Auto codec, size and frame rate
  with MP4 and audio enabled. These shortcuts prefer hardware H.264 when available.
  If a GPU encode exceeds the limit, Auto can retry on the CPU.

Quick exports leave the editor preset alone. They save beside the original
when the folder is accessible, or in Videos for Flatpak portal files. For example,
a 16 MB export of `clip.mov` becomes `clip-16MB.mp4`, then `clip-16MB-2.mp4` if needed.
Plasma shows the export stage, progress and a cancel action. A size shortcut uses one
background job from encoder discovery through export. If the Plasma job service is
unavailable, quick exports lasting over 400 ms open one minimized progress window.
Successful quick exports finish without a confirmation dialog.

## Random filenames and metadata

Click **Shuffle** beside the filename to generate a new 15-character name in the
selected folder. Each click keeps the extension and leaves all export settings
alone. You can edit the generated name.

The separate **Anonymize** switch beside **Mute** generates a fresh random name,
strips container and track tags and checks the result with ffprobe before saving.
While it is on, use Shuffle to generate another name or the folder icon to pick a
directory. Turning it off restores the previous name. Each successful anonymized
export gets a new name. If verification fails, Shrimp discards the temporary copy.

The standalone Dolphin action (`shrimp --anonymize FILE`) keeps all regular video
and audio tracks. It drops cover art, subtitles, chapters, attachments and data
tracks. MP4, MKV and WebM keep their format. MOV uses MP4 and other inputs use MKV
when the streams are compatible. The action fails if the streams cannot be copied.

These checks cover tags visible to ffprobe. Technical fields such as format brands,
track durations and generic muxer labels can remain. Faces, voices, text on screen
and data embedded in the encoded streams can still identify someone.

## Dolphin compression preferences

Click the gear beside the output filename in the editor or press **Ctrl+,**.
These defaults apply to all four **Compress** shortcuts. **Convert…**, the editor
and **Export with Last Settings** stay independent. Choose **Defaults** and then
**Save** to reset only these preferences.

| Video codec | How Shrimp chooses |
| --- | --- |
| Auto (default) | Uses the size limit and available encoders as described above. |
| Legacy | Locks the format to MP4 and uses H.264 with AAC when audio is enabled. |
| Best Quality | Picks the first supported codec for the format in the order H.266, AV1, H.265, VP9, H.264. The dialog shows the local choice. |
| A specific codec | Keeps that codec even if a different CPU or GPU encoder is needed. |

Best Quality uses a preference order. Actual quality depends on the clip, bitrate
and encoder. Newer codecs can take longer and may need newer players.

- **Output format** selects MP4, WebM or MKV. **Encoder** lets you prefer CPU or
  GPU within the chosen codec. Auto prefers GPU unless Priority is Quality.
- **Priority** defaults to Balanced. Speed skips trial encodes and favors fast
  presets. Quality favors slower presets and higher quality for constant-quality
  encoding. The size limit still applies.
- **Frame rate** can stay on Auto, keep the original cadence or cap it at 30 fps.
- **Audio** can stay on Auto, preserve compatible audio or remove it.
  Preserve reserves the original audio bitrate when known, leaving fewer bits
  for video. Incompatible audio is converted to AAC or Opus.
- **Anonymize output** enables random filenames and metadata verification for
  all four compression shortcuts. It defaults to off.

Shrimp stores these preferences in `$XDG_CONFIG_HOME/shrimp/preferences.ini`
(normally `~/.config/shrimp/preferences.ini`).

## Editor

The editor starts with a 10 MB ceiling. Pick a preset or enter a custom limit
(1 MB = 1,000,000 bytes), then click **Export video** or press Ctrl+S.
The suggested output is a new file. Click the filename to edit
the full path or use the folder icon to choose a destination. Existing files are never replaced.

- **Size** offers 8, 10, 16, 25 and 50 MB shortcuts and an editable limit. Turn off
  its switch and select **Auto** for the codec, size and frame rate to compress
  without a target. Unlike the quick shortcut, an editor export saves the
  requested result even if it grows.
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
- With a size limit, **Auto** in the codec menu starts with H.264 for MP4 and MKV or VP9 for WebM
  when available. For a tight limit, Shrimp can switch from H.264 to software
  H.265 if the trials predict better detail. Select H.264 explicitly for players
  that require it. You can also select AV1 or another available encoder directly.
- **Auto size** chooses a resolution for the limit. The ≈ symbol marks an estimate
  until sampling finishes. **Keep size** retains the selected dimensions, rounded
  down to even pixels where needed for encoding.
- **Auto fps** reduces high frame rates first when there are too few bits for
  720p at the source frame rate (or for the dimensions you specified). For example,
  60 fps becomes 30, 59.94 becomes 29.97 and 50 becomes 25. Shrimp preserves
  ordinary 24–30 fps footage and detected variable frame rates. Choose **Original fps**
  to prioritize smooth motion at any size. Manual codec, resolution and frame rate
  settings take precedence over Auto choices.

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
preference, resolution cap, frame rate, mute and anonymize choices locally in
`$XDG_CONFIG_HOME/shrimp/presets.ini` (normally `~/.config/shrimp/presets.ini`).
Silent clips leave the mute preference alone. Crop, trim and file paths stay
specific to the clip. If the selected encoder disappears, Shrimp prefers the
same codec on another backend, then a compatible default. To reset the defaults,
remove the settings file with the editor closed.

## Build and install on Linux

Use CMake 3.22+, a C++20 compiler, Qt 6.8+ Widgets, Concurrent, D-Bus, SVG image plugin, Multimedia with its FFmpeg backend,
KDE Frameworks 6 JobWidgets for optional Plasma progress reporting,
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

To build without KDE dependencies or shortcuts, add
`-DSHRIMP_PLASMA=OFF -DSHRIMP_DOLPHIN=OFF` to the CMake configuration command.
Set the install prefix at configure time. The generated service menu uses the absolute
executable path so Dolphin need not have the install directory on its PATH.
If an existing Dolphin window has cached its menus, reopen it. The executable also
accepts one local path or opens a file chooser when run without arguments.
The shortcuts call `shrimp --last FILE`, `shrimp --convert FILE`,
`shrimp --compress auto FILE` or `shrimp --compress 16 FILE` (also 8 or 25, with 10 still accepted from the command line).

To uninstall this per-user installation, remove the files listed in
`build/install_manifest.txt` after checking the paths.

## Export behavior

For size-limited exports and explicit conversions, FFmpeg copies compatible streams
when no re-encoding is needed and the input fits. Unlimited Auto always encodes video.
For generous limits Shrimp can try a constant-quality encode. Under tighter limits
it estimates container overhead from duration and packet counts, reserves an audio
budget, then allocates the remaining bits to video.

Auto can sample two one-second windows inside the trim, or the whole selection
for clips up to 3.5 seconds. It applies the crop, counts near-duplicate frames with
FFmpeg’s mpdecimate and compares short x264 trials using SSIM at 10 fps. These trials
estimate the quality of nearby resolutions and frame rates. If sampling fails,
Shrimp uses its bitrate-based estimate. Sampling runs in the background and can
be cancelled. The export stage shows the selected settings after sampling.

Size-controlled encoding uses two passes with libx264, libx265 and libvpx-vp9.
SVT-AV1 uses constrained quality with a maximum bitrate. Shrimp checks the actual
muxed file size before publishing. An overshoot triggers a check of video packet
bytes so the retry accounts for actual audio and overhead. Shrimp can retry twice
and reuse compatible first-pass statistics. If the clip still cannot fit, no
result is published. Output, samples and pass logs live in a private temporary
directory in the destination folder until a successful atomic rename.

Editor, conversion and compression exports select the first video stream and,
unless muted, the first audio track. Encoded audio
keeps mono sources mono and uses at most two channels. Tight budgets can downmix
stereo to mono. Extra tracks, subtitles, chapters and source metadata are omitted.
Encoding uses 4:2:0 SDR, with 10-bit input for libx265, libsvtav1 and libvvenc and
8-bit input otherwise. PQ and HLG sources that need re-encoding are rejected to avoid
silently losing their HDR appearance. Preview support depends on Qt Multimedia.

The editor uses Qt Widgets. Video planning and the FFmpeg runner live separately
in the Qt Core library target `video`. KDE integration is a KIO service menu.
Shrimp’s Auto planner replaces the previous Papo-derived bitrate budget,
resolution ladder and retry calculation.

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

Earlier versions used planning code adapted through Papo from
[DeepShrink](https://github.com/deeplabua/deepshrink) by Alexander Pervushen.
The [original MIT notice](LICENSE-deepshrink-MIT.txt) is retained for that history.
