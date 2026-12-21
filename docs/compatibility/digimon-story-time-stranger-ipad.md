# Digimon Story Time Stranger — iPad compatibility report

**Status: playable.** Steady **30 FPS** in the field and in battles, a
**2.5-hour session without a crash**, Steam sign-in and Steam Cloud saves work.

| | |
|---|---|
| Game | Digimon Story Time Stranger, Steam (app 1984270) |
| Device | iPad Air 11" (M3, 8 GB RAM), iPadOS 27.2.1 |
| Madeira | [0.2.209 Upgrade](https://github.com/emrah1818/Madeira/releases/tag/v0.2.209-upgrade) (Nightly 0.2.209 base + Wine 12 fixes) |
| JIT | WireGuard Loopback profile, JIT turns on by itself |
| Tested | December 2026, DualShock 4 controller |

![Battle: 30 FPS, GPU 58 %, 6834 MB](../assets/screenshots/dsts-battle.jpg)

| ![Field](../assets/screenshots/dsts-field.jpg) | ![Digimon menu](../assets/screenshots/dsts-digimon-menu.jpg) |
|---|---|
| ![Graphics settings 1](../assets/screenshots/dsts-graphics-1.jpg) | ![Graphics settings 2](../assets/screenshots/dsts-graphics-2.jpg) |

## Results

| | |
|---|---|
| Start | about 9 s from *Play* to the game, Steam sign-in 1–2 s |
| FPS | median **30** over 2.5 hours (slowest 5 % of seconds: 23); menus 30–60 |
| GPU | battle 58 % (19.4 ms of 33 ms), menus about 45 %; up to 100 % in heavy areas once the iPad is hot |
| Memory | peak 7.3–7.8 GB with textures *High* (iOS limit about 8.2 GB) |
| Heat | *Serious* after 20–40 minutes; the FPS then dip to 26–28 in heavy areas |
| Crashes | none in the long session |

Uncapped for comparison: about 35 FPS on *High*, about 42 on *Very low*.

## What was changed

**Madeira build (0.2.209 Upgrade, based on Madeira Nightly 0.2.209):**
- **Wine 11.22 with 16 fixes from Wine 12.0-rc2** (Media Foundation,
  winegstreamer, winhttp), Windows (PE) side only. Faster Steam sign-in and
  smoother play than plain 11.22 in our tests.
- **Built-in WireGuard JIT:** Madeira answers the WireGuard Loopback profile
  itself and turns JIT on when it opens or a game starts. No LocalDevVPN, no PC.
- **Reported memory:** `totalphys` can raise the RAM a game sees, `avail-phys-floor-mb` sets a minimum.
- **FPS overlay** shows the real iOS memory limit.

**Game kit** ([`dinput8.dll` with source](../../games/digimon-story-time-stranger/README.md)):
- reports 16 GB RAM, so the game no longer stops with *"Insufficient memory or disk space"*;
- aspect fix: in-game *1280 x 800* renders at **1152 × 800** (iPad Air 11"), no bars, no stretching, HUD in place;
- applied in memory, the game's EXE is not changed.

**Per-game config in Madeira:**
```
totalphys = 16384
pool-split = 1
dxmt = d3d11.mipClampBC=1
metalfx-upscale = 2.0
env.MADEIRA_EC_HOOK_TRACE = 0
```
Plus *Large memory reservations* on. `mipClampBC=1` is required: without it the
game goes past the 8 GB limit while loading new areas and iOS closes it.

**In-game graphics:** frame rate **30**, 1280 x 800, borderless, VSync on, FXAA
on, MSAA 0x, TAA off, depth of field, bloom and ambient occlusion on, volumetric
fog and SSR off, textures *High*, anisotropic 16x.

## Known issues

- Memory is tight on 8 GB: if iOS closes the app when loading an area, set textures to *Medium*.
- The iPad gets hot on long sessions; turn ambient occlusion off if the FPS drop below 30.
- `env.FEX_VECTORTSOENABLED = 0` makes the game hang at a white screen at start: do not use it.

Screenshots are from the tester's iPad; JPEG metadata was removed. Game visuals
remain the property of their rights holders. No game files, saves or account data are included.
