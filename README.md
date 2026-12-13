# Phone Media Bridge

Phone apps made for DILIH's patched phone renderer, such as [Palmshift](https://github.com/piixell/palmshift), only draw their screen on that one port. This VISE plugin shows them on ports without that renderer, such as VODKA.

The app's screen appears over the phone in game. Keys and the controller go to it:

| Action | Keyboard | Controller |
|---|---|---|
| Move | Arrow keys | D-pad |
| Open / select | Enter | A |
| Back / close | Backspace or Esc | B |
| Garage (Palmshift) | X | X |

With [Keystone](https://github.com/dazacode/keystone), a port can draw these apps on the phone screen itself (its `phone-media` port feature: Keystone builds a patched VODKA). Then the bridge stays idle: it checks `KEYSTONE_PORT_FEATURES` and `PHONE_MEDIA_RENDERER` before starting the app. Use the bridge on ports without that feature.

## Install

Needs [VISE](https://github.com/letilav0/VISE) 0.5 or later and an app that uses the protocol below.

- **With [Keystone](https://github.com/dazacode/keystone):** unzip the release into `<game>\mods\`. It holds the folder `dazacode.phone-media-bridge`.
- **Without Keystone:** copy the release's `plugins\` folder into VISE's folder.

Use windowed or borderless mode. In exclusive fullscreen the screen does not show.

## How it works

The renderer protocol, as Palmshift 1.4 uses it: the app's own plugin puts the path of a helper program in the `MM_PHONE_MEDIA` environment variable. The helper is started as `<exe> pipe native-home`.

| Direction | Bytes | Meaning |
|---|---|---|
| helper to bridge | `1` + 512×1024×4 RGBA | a new frame of the app |
| helper to bridge | `3` | the phone tile was opened |
| helper to bridge | `2` | the app closed itself |
| bridge to helper | `1` open, `2`–`5` up/down/left/right, `6` select, `7` back, `8` X, `0` close | input |

The plugin, `phone-media-bridge.asi`, makes no window. Larp-family ports take a window made inside the game's process for the game's own, and the game then renders into it. The plugin starts `PhoneMediaBridgeHost.exe`, a separate program that runs the helper and shows its frames in a click-through window over the phone. The plugin passes it the game's keys. The host ends when the game ends, and the helper ends with the host.

## Limits

- The screen is a flat window over the phone. It does not follow the phone's angle or a moving camera. Painting it on the phone itself needs the renderer patch.
- The game still sees the keys while an app is open.
- One app at a time: `MM_PHONE_MEDIA` names a single helper.
- Taps in the first 5 seconds after the game starts are ignored. Palmshift reads the previous session's launch count when it starts, and that count looks like a new tap.

## Build

Run `build.cmd`. It needs Visual Studio 2022 Build Tools with the C++ workload, and writes `mod\plugins\phone-media-bridge.asi` and `mod\plugins\PhoneMediaBridge\PhoneMediaBridgeHost.exe`.

## License

MIT OR Apache-2.0. `src/vise.h` is VISE's own header (MIT, `LICENSE-VISE.txt`). This is an unofficial fan project with no game files.
