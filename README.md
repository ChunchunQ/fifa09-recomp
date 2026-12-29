# FIFA 09 for PC

FIFA 09, the Xbox 360 game, running natively on Windows. The game's own code is statically recompiled with
[ReXGlue](https://github.com/rexglue/rexglue-sdk) and drawn by [ReGPU](third_party/ReGPU) on Direct3D 12.

![FIFA 09 on PC in 4K](docs/img/match.jpg)

## Play it

**[Download the ready build and see how to play](https://nobkonline.com/fifa09/how-to-play/)** (Windows 10 / 11).

**You need your own FIFA 09 disc for Xbox 360** and a copy made from it, as an `.iso` or a folder. The European editions and the Russian one
are tested; the US one should run too, but nobody has tried it with this version yet. This project contains no game files. Please do not ask
for them here.

There is no launcher any more: unpack the zip, start `fifa09.exe`, show it your game. If you still have the launcher version (1.4.x), it offers
the new one by itself and your saves, achievements and sign-in are taken over.

The ready build also has online play through [NOBK Online](https://nobkonline.com/fifa09/), the settings panel (F1) and automatic updates.
**This repository is the port without those parts**, so what you build from it runs offline.

## What it does

- Up to 4K and 240 FPS. Game speed stays the same at every frame rate; cutscenes and replays are no longer held at 30 / 40 FPS.
- 21:9 and 32:9 screens: a wider view of the match, with menus, score and radar unstretched.
- NVIDIA DLSS, DLAA and DLSS 5 neural rendering, AMD FSR, MSAA and anisotropic filtering.
- PlayStation buttons or your keyboard keys in the game's own menus.
- The first start prepares everything for your graphics card behind a progress screen, so the matches do not stop for it.
- Fixes for crashes in long sessions: the game's own heaps and its sound queue were sized for a console.

| | |
|---|---|
| ![In a match](docs/img/play_1.jpg) | ![In a match](docs/img/play_2.jpg) |
| ![In a match](docs/img/play_3.jpg) | ![The main menu of the ready build](docs/img/menu.jpg) |

720p and 4K, the same frame:

![720p and 4K](docs/img/res.jpg)

On a 21:9 screen:

![A match at 21:9](docs/img/wide.jpg)

DLSS 5 off and on, the same frame:

![DLSS 5 off and on](docs/img/dlss5_1.jpg)
![DLSS 5 off and on](docs/img/dlss5_2.jpg)

## Build it

See [BUILDING.md](BUILDING.md).

| Path | What |
|---|---|
| `src/` | the app and the game fixes (frame rate, memory, sound, shirt names); `src/offline/` paths and settings |
| `config/`, `fifa09_manifest.toml` | ReXGlue codegen configuration |
| `regpu/` | the renderer plugin for this game: boot screen, shader finder, shader fixes, button icons |
| `third_party/ReGPU/` | ReGPU (Direct3D 12) with the changes the port needs |
| `tools/` | build scripts and small helpers for the game's file formats |

Settings are in `fifa09.toml` beside `fifa09.exe`, for example:

```toml
fifa09_render = "auto"           # auto, 720p, 1080p, 1440p, 4k
fifa09_wide = "full"             # on screens wider than 16:9: full, 16:9 (between bars)
fifa09_frame_rate = 60           # 30, 60, 120, 144, 165, 180, 240
fifa09_vsync = true
fifa09_button_icons = "auto"     # auto (your keys), xbox, ps, kb
fifa09_msaa = 1                  # 1, 2, 4, 8
fifa09_upscaler = "off"          # off, dlaa, dlss_quality, dlss_balanced, dlss_performance, fsr_native, fsr_quality, ...
fifa09_neural = "off"            # DLSS 5: off, on (fast), full; needs NVIDIA's nvngx_dlssnr.dll beside the exe and an RTX card
```

The first version of this port, with the launcher, is under the tag [`v1.4.0`](https://github.com/ChunchunQ/fifa09-recomp/tree/v1.4.0).

## Credits and licences

- This port: MIT ([LICENSE](LICENSE)).
- Parts of `src/` (sound, the Xenos renderer's defaults) come from [road07/fifa07-recomp](https://github.com/road07/fifa07-recomp), MIT.
  The XMA decoder in `src/xma_fix` is Xenia's and ReXGlue's, BSD.
- [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk), BSD. ReGPU, MIT. The glue in `regpu/` builds on Glue2GPU, MIT.
- The game links FFmpeg from the ReXGlue SDK, LGPL 2.1. Licence texts: [docs/licenses](docs/licenses).

FIFA 09 is a trademark and copyright of Electronic Arts and its licensors. This project is not affiliated with or endorsed by them.
