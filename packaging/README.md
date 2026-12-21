# Building a standalone Shrimp Flatpak

The release script builds the current checkout for the host architecture.
It needs Bash and the Flatpak CLI. With the Flathub remote configured for
your user, run these commands from the repository root.

```sh
flatpak install --user flathub org.kde.Sdk//6.11 org.kde.Platform//6.11
./packaging/build-flatpak.sh
(cd build-flatpak && sha256sum -c SHA256SUMS)
```

The script compiles and installs Shrimp inside the SDK, validates the launcher
and AppStream data, then compresses a generated video under the Platform runtime.
The test requires libx264 and AAC. If these are unavailable, check the installed
runtime extensions with `flatpak list --runtime`. KDE 6.11 uses
`org.freedesktop.Platform.codecs-extra//25.08-extra` for additional codecs.

## GitHub Releases

Before tagging, check the project version in CMake and the release date and
notes in the [AppStream template](shrimp.metainfo.xml.in). Build from that
revision and attach these three files from `build-flatpak/` to the release.

- `Shrimp-<architecture>.flatpak` contains the app, launcher, metadata, icons and licenses.
- `shrimp-flatpak.desktop` is a separate, optional Dolphin service menu.
- `SHA256SUMS` covers both downloads.

The script does not sign or publish files. Verify the source archive corresponds
to the distributed binary. A direct bundle uses Flathub for runtime dependencies
and users install newer bundles manually. The [Flatpak distribution guide](https://docs.flatpak.org/en/latest/single-file-bundles.html)
explains the difference between a bundle and a repository.

## Acceptance checks

1. Install the bundle, launch Shrimp without arguments and select a video.
   Check preview, seeking, audio and export on Wayland and X11.
2. Use **Open With** on a file outside Videos. Check that the suggested output
   goes to Videos. Pick another directory and verify that a second export works.
3. On Plasma, install the [optional menu](../README.md#optional-dolphin-shortcuts).
   Check a size shortcut and cancel a running export from the notification.
4. Test on a desktop without Plasma. Opening and exporting a file should work
   without the service menu or a KDE session.

The app requests Wayland and fallback X11 display access, shared IPC for X11,
audio for preview, GPU access for playback and encoding, Videos for exports and
the Plasma job service for progress. It uses the file portal for other locations.
The package requests neither network access nor access to the entire home folder.
