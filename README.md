# Frame Tap U WUP

A standalone Nintendo Switch streaming receiver for the **Wii U GamePad (WUP-010)**, built with [WUP Homebrew Firmware](https://github.com/ravensclawx/wup-homebrew).

> **Development status:** Initial application scaffold. Network streaming, video/audio decoding, and controller forwarding are not implemented yet. This repository does not contain a tested or installable release.

## Project goal

Frame Tap U WUP is intended to let the Wii U GamePad act as a self-contained receiver for a Nintendo Switch stream over a local network.

The planned data path is:

```text
Nintendo Switch
  └─ Switch Frame Tap sender
       └─ Local Wi-Fi / LAN
            └─ Wii U GamePad (WUP-010)
                 └─ Frame Tap U WUP receiver
```

Unlike the original Frame Tap U project for Wii U homebrew, this edition is intended to run directly on the GamePad using WUP Homebrew Firmware. A Wii U console running Aroma is not intended to be part of the receiver runtime.

## Related projects

- [WUP Homebrew Firmware / SDK](https://github.com/ravensclawx/wup-homebrew)
- [Switch Frame Tap](https://github.com/TomasUribe/switch-frame-tap)
- [Original Frame Tap U for Wii U](https://github.com/youcannotadvance6378-debug/c--megia-)

## Planned features

- Receive the Nintendo Switch video stream over the local network.
- Play received stereo audio through the GamePad.
- Forward GamePad buttons and stick input to the Switch.
- Provide connection status and basic stream diagnostics.

These are project goals, not implemented features in the current scaffold.

## Important technical constraints

The WUP-010 GamePad is a constrained embedded target. The WUP SDK documentation describes a small application memory budget (approximately 1.8 MB available to an app) and a 854×480 display. Video transport, buffering, and decoding therefore need to be designed carefully.

Hardware video-decoding support has not been established for this project. No particular codec, frame rate, latency, or performance level is promised.

## Build

This project uses the `libwup` SDK and its `wupbuild.py` build tooling. Set up the SDK and its documented build dependencies first, then build this application using the instructions provided by the SDK repository.

The resulting `.wup` application package is distinct from the WUP Homebrew Firmware installation itself. Do not treat this initial source scaffold as a firmware image or a ready-to-install release.

## Repository contents

- `app.cfg` — WUP application metadata and network capability declaration.
- `main.c` — minimal application entry point and placeholder screen.
- `.gitignore` — ignores local build artifacts.

## License

No project license has been selected yet. Until a license is added, all rights are reserved by the copyright holder.


## WUP App Store catalogue

The repository includes a GitHub Pages deployment workflow for the WUP Homebrew App Store catalogue. The catalogue source is in `catalog/` and follows the `repo.json`, `zips/`, and `packages/` layout expected by the WUP Homebrew Menu.

After the first successful Pages deployment, add this repository address in the GamePad App Store:

```
https://youcannotadvance6378-debug.github.io/frame-tap-u-wup/
```

**Current catalogue status:** empty. The application has not yet been successfully built into a `.wup` package, so there is no installable package in the catalogue yet. A package entry will be added only after a real build and ZIP archive are available.
