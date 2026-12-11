# Frame Tap U WUP

A standalone receiver application for the **Wii U GamePad (WUP-010)**, built with [WUP Homebrew Firmware](https://github.com/ravensclawx/wup-homebrew).

> **Development status: 0.2.2 — TCP port and disconnect handling correction.** The app can take over the Homebrew Menu's Wi-Fi connection, accept a Switch IPv4 address on the GamePad touchscreen, connect to Switch Frame Tap over TCP port **9899**, and parse the stream's SWV1 packet headers and HELLO metadata. Video playback, audio playback, and input forwarding are not implemented yet.

**Switch setup:** In the Switch Frame Tap manager app (or its overlay), set **Connection** to **Network**, then restart the Switch. The connection mode is selected at boot. The Wii U GamePad and Switch must be on the same local network. The Switch Frame Tap sysmodule's `switch-stream` TCP transport listens on port **9899** by default (or the custom port configured in its `mode.txt`).

## Project goal

Frame Tap U WUP is intended to let the Wii U GamePad act as a self-contained receiver for a Nintendo Switch stream over a local network.

```text
Nintendo Switch
  └─ Switch Frame Tap sysmodule
       └─ TCP / local Wi-Fi or LAN (port 9899)
            └─ Wii U GamePad (WUP-010)
                 └─ Frame Tap U WUP
```

Unlike the original Frame Tap U project for Wii U homebrew, this edition runs directly on the GamePad using WUP Homebrew Firmware. A Wii U console running Aroma is not part of the receiver runtime.

## Implemented in 0.2.2

- Uses the Wi-Fi connection handed off by the Homebrew Menu.
- Provides a touchscreen numeric keypad for entering the Switch IPv4 address.
- Connects to Switch Frame Tap's TCP server on port **9899**.
- Parses the 20-byte SWV1 packet header.
- Reads the HELLO metadata (resolution, frame rate, audio sample rate and channels).
- Handles readable TCP data before processing a peer hangup, and allows reconnecting.
- Uses the sender's documented SWV1 protocol and default TCP port 9899.

## Still to implement

- Convert the incoming H.264 Annex-B video into the GamePad decoder's required input format and display it.
- Queue incoming 48 kHz stereo PCM audio through the GamePad speakers.
- Add stream diagnostics and connection controls.
- Investigate and implement controller forwarding separately.

**Input limitation:** the current Switch Frame Tap protocol documents video and audio packets, but no controller-input packet. GamePad controls therefore cannot be forwarded to the Switch without extending the Switch sysmodule and its protocol.

## Video-decoder compatibility

Switch Frame Tap sends H.264 Annex-B access units. The WUP SDK's GamePad hardware decoder expects a GamePad-specific raw CABAC slice representation rather than a normal Annex-B stream. The receiver must parse and adapt the bitstream before calling the WUP video API. Passing the Switch packets directly to the decoder would be incorrect.

The GamePad has a constrained application memory budget and an 854×480 display. Buffering, packet parsing and conversion must be designed for that target. No frame rate, latency, or playback performance is promised until end-to-end testing is complete.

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
