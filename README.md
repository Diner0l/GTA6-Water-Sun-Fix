# GTA VI Water Sun Fix (PS5)

When the sun is behind clouds, GTA VI still draws a full-strength sun path on the water. This payload fixes that.

| Before | After |
|---|---|
| ![Before: bright sun path under an overcast sky](media/before.jpg) | ![After: only a soft sheen under the same sky](media/after.jpg) |

Both shots are from the same spot under the same overcast sky, a few seconds apart.

## The bug

- The bright sun path on the sea, lakes and rivers does not dim when clouds cover the sun.
- Land does darken under clouds, which makes the water look wrong.
- Under a clear sky the game is already correct, and this fix changes nothing there.

**To be clear: without clouds the patch changes nothing.** The sun glare on the water is exactly the same as without the patch. The patch only takes effect when clouds cover the sun. That is the one case where the game left the glare at full strength, and it is the only thing this patch fixes.

## Download

**[Latest release](../../releases/latest)**: `watersun.elf`.

## Requirements

- A jailbroken PS5 with an ELF loader or a payload manager. Tested on firmware 13.60.
- GTA VI (PPSA38500), version **01.002.001**.
  - The payload checks the exact bytes it patches.
  - On any other version it finds nothing and changes nothing.

## Install

1. Download `watersun.elf` from the release.
2. Start it with your ELF loader (port 9021) or from your payload manager. You can start it before or after the game.
   - It waits in the background.
   - About 20 seconds after the game starts, it fixes the water and shows a notification: **"Water sun fix: on"**.
3. Optional: add it to your payload manager's autoload so it starts with the console. After that it works every time you play.

A second copy started by mistake quits on its own.

## Turn it off and on

- **Off:** create an empty file `/data/watersun/disabled` (for example over FTP). Within about 10 seconds the water is back to the original.
- **On:** delete that file.

The log is at `/data/watersun/watersun.log`.

## How it works

**Where the bug is.** The water lighting shaders (`PS_ResolveDeferred_0..3`, the water resolve pass) get two values for every pixel:
- **.x**, the sun shadow. It switches the sun highlight on and scales its brightness. This is why a pier still cuts the sun path.
- **.y**, how much the clouds cover the sun. The game uses it only to make the highlight wider, never to make it dimmer.

**The fix.** In each of the 4 shaders, one 8-byte instruction is replaced by an equivalent 4-byte encoding. The freed 4 bytes hold a multiply: `shadow = shadow × cloud`.
- The size of each shader stays the same.
- Under a clear sky the cloud value is 1, so the patch can only ever dim the highlight.

**What the payload does.**
- Finds the 4 shaders in the game's GPU memory by 32-byte signatures.
- Checks the original bytes, then writes the patch in an order that never leaves a half-written instruction.
- Checks the patched bytes every 15 seconds.
- Applies the fix again after a game restart.

It touches only those 4 × 8 bytes, and leaves anything it does not recognise alone.

## Build

You need [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk).

```
cd src
make PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
```

## License

GPL-3.0-or-later. Built with ps5-payload-sdk by John Törnblom.
