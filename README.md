# Frame Tap U WUP

A standalone receiver application for the **Wii U GamePad (WUP-010)**, built with [WUP Homebrew Firmware](https://github.com/ravensclawx/wup-homebrew).

> **Development status: 0.3.1.** Connects to Switch Frame Tap over TCP port **9950**, plays the game audio and forwards the GamePad controls. The app itself does **not** show video; for video there is an optional, experimental [PC bridge](puente/LEEME.md).

**Switch setup** (manager app or overlay): set **Connection** to **Network** and restart the Switch; enable **Game audio** and **Controls from the viewer**. To save Wi-Fi bandwidth, set **Max resolution** to 720p and lower the quality. Close any PC viewer: the Switch takes one connection at a time.

**Controls:** the TV button is the Switch's HOME. Hold **+** and **-** for one second to disconnect. **HOME** leaves the app.

## Protocol

32-byte little-endian "SFTR" version 2 headers (flags: 2 video, 8 audio, 16 status, 128 controller accepted), audio as 48 kHz 16-bit stereo PCM, and 32-byte "SFTI" controller messages sent back. The `switch-stream/` folder of Switch Frame Tap (port 9899, "SWV1") is an old prototype and is not what the current sysmodule uses.

## Why there is no video

The Switch sends 720p or 1080p H.264. The GamePad's decoder only takes 854x480 pictures encoded in a special way (no slice headers, fixed slice QP, no planar prediction; see `libwupstream/x264-drh-mode.patch` in the SDK). Changing the container is not enough: the video has to be re-encoded, which the GamePad cannot do. Showing it needs a computer in between that connects to the Switch and sends the picture to the GamePad with libwupstream.

## Build

This project uses the [WUP Homebrew SDK](https://github.com/ravensclawx/wup-homebrew) and its `wupbuild.py` tooling. The GitHub Actions workflow builds the WUP package and publishes the App Store catalogue.

## Related projects

- [WUP Homebrew Firmware / SDK](https://github.com/ravensclawx/wup-homebrew)
- [Switch Frame Tap sender](https://github.com/TomasUribe/switch-frame-tap)
- [Original Frame Tap U for Wii U](https://github.com/youcannotadvance6378-debug/c--megia-)

The original Frame Tap U repository remains separate and is not modified by this project.

## WUP App Store catalogue

Add this repository address in the GamePad App Store:

```text
https://youcannotadvance6378-debug.github.io/frame-tap-u-wup/
```

Refresh the catalogue after the GitHub Actions build finishes to see the latest package version.

## License

GPL-3.0-or-later.
