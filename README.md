<p align="center">
  <img src="docs/assets/banner.png" alt="Madeira — Bringing PC gaming to your iPhone." width="100%">
</p>

<p align="center">
  <a href="https://github.com/emrah1818/Madeira/releases/tag/v0.2.002"><img src="https://img.shields.io/badge/Version-0.2.002-brightgreen?style=for-the-badge" alt="Version 0.2.002"></a>
  &nbsp;
  <a href="#this-version-madeira-0-2-002"><img src="https://img.shields.io/badge/Device-iPad%20Air%2011%E2%80%B3%20M3-blue?style=for-the-badge&logo=apple" alt="iPad Air 11-inch M3"></a>
  &nbsp;
  <a href="games/digimon-story-time-stranger/README.md"><img src="https://img.shields.io/badge/Game-Digimon%20Story%20Time%20Stranger-orange?style=for-the-badge" alt="Digimon Story Time Stranger"></a>
</p>
<p align="center">
  <a href="https://github.com/emrah1818/Madeira/releases/download/latest/Madeira.ipa"><img src="https://img.shields.io/badge/Download-Madeira.ipa-brightgreen?style=for-the-badge&logo=github" alt="Download Madeira.ipa"></a>
  &nbsp;
  <a href="https://github.com/willfaust/Madeira"><img src="https://img.shields.io/badge/Upstream-willfaust%2FMadeira-lightgrey?style=for-the-badge&logo=github" alt="Upstream: willfaust/Madeira"></a>
  &nbsp;
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPL--3.0--or--later-yellow?style=for-the-badge" alt="License: GPL-3.0-or-later"></a>
</p>

<p align="center"><b>English</b> · <a href="#deutsch">Deutsch</a></p>

**Madeira 0.2.002** is a build of [Madeira](https://github.com/willfaust/Madeira)
for the **iPad Air 11" (M3)**. It has JIT built in (no LocalDevVPN, no second
window), and it runs **Digimon Story Time Stranger** full screen in the iPad's
own aspect ratio. Everything was set up on the iPad alone, without a PC or Mac.

Madeira runs Windows PC games on iPhone and iPad, with no jailbreak. Games run as they
are, unmodified, inside a single iOS app.

> [!NOTE]
> Madeira is an active research project. Many games start and some play well,
> but performance and compatibility vary from game to game, and things change
> quickly. Expect rough edges.

<a id="this-version-madeira-0-2-002"></a>
## This version: Madeira 0.2.002

| | |
|---|---|
| **Version** | 0.2.002 ([release](https://github.com/emrah1818/Madeira/releases/tag/v0.2.002)) |
| **Tested on** | iPad Air 11" (M3, 8 GB RAM), iPadOS 27.2.1 |
| **Game** | Digimon Story Time Stranger (Steam 1984270) |
| **Downloads** | [`Madeira.ipa`](https://github.com/emrah1818/Madeira/releases/download/latest/Madeira.ipa), `Digimon-Story-Time-Stranger-iPad.zip` (in the [release](https://github.com/emrah1818/Madeira/releases/tag/v0.2.002)) |

### What this version can do

- **Built-in JIT over WireGuard.** Madeira itself answers the WireGuard
  "Loopback" profile (client `10.7.0.10`, endpoint `127.0.0.1:51820`), so no
  LocalDevVPN and no second app window are needed: turn on WireGuard, open
  Madeira, and JIT comes on by itself (new in 0.2.002, see below). While the debugger attaches (which pauses
  Madeira), the JIT helper extension takes over the tunnel and hands it back
  afterwards, so the app no longer freezes. Code: `build/rppairing-ios/src/loopback.rs`.
  To turn it off: `env.MADEIRA_WG_LOOPBACK = 0`.
- **JIT turns on when Madeira opens** *(new in 0.2.002)*. With WireGuard on,
  Madeira enables JIT by itself about 2–3 seconds after it opens or returns to
  the foreground: no tap on **Enable JIT** needed. If WireGuard is off, nothing
  happens (no alert). Switch: **Settings › JIT › Enable JIT when Madeira opens**
  (on by default).
- **Reported memory.** `totalphys` in a game's config can now *raise* the RAM
  Windows games see (before, it could only lower it), and `avail-phys-floor-mb`
  sets a minimum for the free memory they see.
- **Digimon Story Time Stranger kit** (`dinput8.dll` with source):
  - fixes *"Insufficient memory or disk space"* at start by reporting 16 GB RAM to the game;
  - **aspect ratio fix:** the in-game **1280 x 800** option renders at **1152 × 800**,
    the iPad Air 11" format (59:41). No black bars, no stretching (Vert+),
    HUD placed correctly, no cinema bars in cutscenes. Based on *DSTS-ResPatcher 1.3*,
    applied in memory; the game's EXE is not changed.

  Setup: [games/digimon-story-time-stranger](games/digimon-story-time-stranger/README.md).

### Screenshots and performance

Measured with **Madeira 0.2.002** on the iPad Air 11" (M3) with Madeira's performance overlay
(no measurements for the 0.2.209-based build yet). Render
resolution 1152 × 800 (in-game "1280 x 800"), Madeira display *native, Fit*.

| | |
|---|---|
| ![Field: underwater ruins](docs/assets/screenshots/dsts-field.jpg) **Field** (heavy area): **15 FPS**, 65.5 ms, CPU 19 %, GPU 98 %, **5838 MB** | ![Battle](docs/assets/screenshots/dsts-battle.jpg) **Battle:** **29 FPS**, 34.6 ms, CPU 30 %, GPU 83 %, **6517 MB** |
| ![Digimon status menu](docs/assets/screenshots/dsts-digimon-menu.jpg) **Digimon menu:** **60 FPS**, 16.7 ms, CPU 18 %, GPU 89 %, **5824 MB** | ![System menu](docs/assets/screenshots/dsts-system-menu.jpg) **System menu:** **60 FPS**, 16.7 ms, CPU 16 %, GPU 73 %, **5817 MB** |

- **Menus:** 60 FPS. **Battles and most of the field:** about 30 FPS. Heavy
  areas drop to about 15 FPS; there the GPU is the limit (98 %), not the CPU.
- **Memory:** Madeira uses about **5.8 to 6.5 GB** of the iPad's 8 GB.
- **Heat:** the iPad runs *Hot* during play. Playing while charging works; if
  memory runs short, turn off MSAA and TAA first (`mipClampBC=1` in the game's config keeps it under the limit).

### Quick start (iPad, no computer)

1. Install [WireGuard](https://apps.apple.com/app/wireguard/id1441195209) with the
   Loopback profile, and sideload [`Madeira.ipa`](https://github.com/emrah1818/Madeira/releases/download/latest/Madeira.ipa)
   with SideStore (free Apple IDs: re-sign every 7 days; games and saves are kept).
2. Turn WireGuard on and open Madeira: JIT turns on by itself after 2–3 seconds
   (the ⚡ next to "Madeira" turns blue).
3. For Digimon: copy `dinput8.dll` into the game folder and use the settings in
   the [game's guide](games/digimon-story-time-stranger/README.md)
   (large memory reservations on, `totalphys = 16384`, `pool-split = 1`,
   `dxmt = d3d11.mipClampBC=1`, in-game 1280 x 800). The `mipClampBC` line
   matters: without it the game can exceed the iPad's 8 GB limit while loading
   new areas and is closed by iOS.

The rest of this README describes Madeira in general (upstream).

## How it works

| Layer | What it does |
|---|---|
| **[FEX-Emu](https://github.com/FEX-Emu/FEX)** | Translates the game's x86 and x86-64 code to ARM64 as it runs. |
| **[Wine](https://www.winehq.org/)** 11.4 | Provides Windows. It is built for ARM64EC, so Wine itself runs natively and only the game's own code is translated. 32-bit games run through WoW64. |
| **[DXMT](https://github.com/3Shain/DXMT)** | Draws Direct3D 9, 10 and 11 with Metal. |
| **[madeira-d3d12](madeira-d3d12)** | Madeira's own Direct3D 12 implementation on Metal, converting DXIL shaders at run time with Apple's Metal Shader Converter. |

iOS apps cannot start other programs, so everything runs in one process: even
Wine's server runs as a thread instead of a separate program.

## Features

- **Game library** with artwork, search and a Windows desktop session.
- **Steam**: sign in, browse the games you own, install and update them, and
  start them through Valve's own Windows Steam client (Madeira Dock).
- **Steam Cloud saves**: saves sync with Steam Cloud when Madeira starts and
  before a game starts, and **Upload saves and close Madeira** in the game
  menu sends them when you stop playing. Saves that
  changed on both sides are never overwritten without asking, and anything a
  sync replaces is backed up.
- **Controllers**: Bluetooth controllers through XInput, plus customisable
  on-screen touch controls.
- **Keyboard, mouse and trackpad** passed through to games as real input.
- **Video and audio** for cutscenes and music, through FFmpeg, VideoToolbox and AudioToolbox.
- **Japanese locale** per game, for Japanese games and visual novels whose text
  shows as squares or gibberish or that do not start: Shift-JIS (code page 932)
  and a bundled Japanese font ([details](docs/JAPANESE.md)).

## Requirements

- An iPhone on **iOS 26 or later**, the only version Madeira currently runs
  on reliably. Development happens on recent Pro iPhones.
- **JIT**, which iOS only allows while a debugger is attached. Madeira can use
  [StikDebug](https://github.com/StikDebug/StikDebug) or its built-in StikJIT
  helper. On iOS 27 the built-in helper can pair the iPhone itself, without a
  computer.
- An **Apple ID** to sideload the app. A free account works; its signing
  expires after 7 days, so the app needs refreshing weekly with the installer
  that signed it. Madeira's own refresh is off by default
  ([details](docs/JIT.md#refreshing-the-signing)).
  Your games and saves are kept across reinstalls.

Because JIT needs a debugger, Madeira cannot be offered on the App Store.

## Installing

1. Download the IPA from the [latest release](https://github.com/willfaust/Madeira/releases).
2. Sideload it with your own Apple ID using SideStore, AltStore, Sideloadly,
   Plume or a similar tool.
3. Open Madeira and enable JIT. Automatic mode uses StikDebug when installed,
   otherwise it guides you through the built-in setup; see
   [JIT setup](docs/JIT.md).
4. In **Settings**, check that **JIT** and **Memory+** both show a green check:
   Madeira then says **Ready to play**.
5. Add a game. Steam games come from **Sign in to Steam** in the library. For
   a Windows game you already have, copy its whole folder into
   **Madeira › wine › drive_c** with the Files app, then tap **+** in the
   library and choose its `.exe`, `.bat` or `.cmd`; see
   [Adding games](docs/LIBRARY.md#adding-games).

Some 64-bit games need Microsoft's Visual C++ runtime, which is not included
(see [Licensing](#licensing)).

## Building from source

```sh
git clone --recurse-submodules https://github.com/willfaust/Madeira.git
```

`FEX`, `wine`, `dxmt` and `madeira-dock` are submodules that point at Madeira's
own forks; upstream checkouts will not build here. The build has several parts
(the Wine unix libraries, the ARM64EC Windows modules, FEX, DXMT and the app)
and some inputs that are not in the repository, such as the toolchains.
[`docs/BUILDING.md`](docs/BUILDING.md) walks through all of it.
git clone --recurse-submodules <this repo>
cd Madeira
./tools/build-ipa.sh   # produces dist/Madeira.ipa

See [`BUILDING.md`](BUILDING.md) for prerequisites, timing, and re-run notes.

Note that `FEX`, `wine` and `research/dxmt` are submodules pointing at forks
containing the iOS work; upstream clones will not build here.

### Repository layout

| Path | Contents |
|---|---|
| [`app/`](app) | The iOS app: SwiftUI front end, Wine bridge and bundled resources |
| [`wine/`](https://github.com/willfaust/wine), [`FEX/`](https://github.com/willfaust/FEX), [`dxmt/`](https://github.com/willfaust/dxmt), [`madeira-dock/`](https://github.com/willfaust/madeira-dock) | Madeira's forks and the Steam client launcher (submodules) |
| [`madeira-d3d12/`](madeira-d3d12) | The native Direct3D 12 runtime |
| [`build/`](build) | Build scripts and iOS-side sources, one folder per component |
| [`tests/`](tests) | Host checks and x86, x86-64 and DXMT test programs |
| [`tools/`](tools) | Helper scripts |
| [`docs/`](docs) | Documentation |
| [`research/`](research) | Experiments that are not part of the app |

## Documentation

| Topic | Document |
|---|---|
| Building from a clean checkout | [`docs/BUILDING.md`](docs/BUILDING.md) |
| StikDebug and built-in JIT setup | [`docs/JIT.md`](docs/JIT.md) |
| The game library | [`docs/LIBRARY.md`](docs/LIBRARY.md) |
| Steam sign-in, library and downloads | [`docs/STEAM_SIGNIN.md`](docs/STEAM_SIGNIN.md), [`docs/STEAM_LIBRARY.md`](docs/STEAM_LIBRARY.md) |
| Steam Cloud saves | [`docs/STEAM_CLOUD.md`](docs/STEAM_CLOUD.md) |
| Madeira Dock (the Steam client) | [`docs/MADEIRA_DOCK.md`](docs/MADEIRA_DOCK.md) |
| 32-bit games (WoW64) | [`docs/WOW64.md`](docs/WOW64.md) |
| Controllers and touch controls | [`docs/CONTROLLERS.md`](docs/CONTROLLERS.md) |
| Keyboard, mouse and trackpad | [`docs/KEYBOARD_MOUSE.md`](docs/KEYBOARD_MOUSE.md) |
| Audio and video | [`docs/MEDIA.md`](docs/MEDIA.md) |
| Licensing in detail | [`docs/LICENSING.md`](docs/LICENSING.md) |

## Licensing

Madeira is licensed under **GPL-3.0-or-later** ([`LICENSE`](LICENSE)) with
the **Madeira Converter Exception** ([`LICENSE-EXCEPTION.md`](LICENSE-EXCEPTION.md)),
an additional permission that allows it to work with Apple's Metal Shader
Converter.

The projects it builds on keep their own licenses upstream, but Madeira's forks
are not all licensed the same way as their upstreams:

| Component | License |
|---|---|
| [Wine fork](https://github.com/willfaust/wine) | LGPL-2.1-or-later, like upstream Wine |
| [FEX-Emu fork](https://github.com/willfaust/FEX), [DXMT fork](https://github.com/willfaust/dxmt) | Upstream code stays MIT; Madeira's changes are GPL-3.0-or-later with the exception |
| [rpmalloc fork](https://github.com/willfaust/rpmalloc) | Upstream code stays 0BSD; Madeira's changes are GPL-3.0-or-later with the exception |
| [Madeira Dock](https://github.com/willfaust/madeira-dock) | GPL-3.0-or-later with the exception |

Anything obtained earlier under a permissive license stays available under it.
Per-component details, including GnuTLS, Nettle, GMP, FFmpeg and LLVM, are in
[`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md); the license texts are in
[`LICENSES/`](LICENSES).

Microsoft's Visual C++ runtime DLLs are **not** distributed with Madeira. To
build with them, supply them yourself as described in
[`tools/fetch-vcruntime.md`](tools/fetch-vcruntime.md).

## Contributing

Contributions are welcome under GPL-3.0-or-later; see
[`CONTRIBUTING.md`](CONTRIBUTING.md).

Madeira's forks contain a lot of AI-assisted work. FEX-Emu does not accept
AI-generated code, so please **do not send changes from these forks upstream**
to FEX-Emu, and check each upstream project's contribution policy before
proposing anything to it.

## Credits

- **Will Faust** ([@willfaust](https://github.com/willfaust)): created Madeira
- **Nick** ([@125hz](https://github.com/125hz)): 32-bit game support, the game library and Madeira Dock
- **Jfishin** ([@Jfishin](https://github.com/Jfishin)): the original native Steam sign-in, library and downloads
- **Jesse** ([@JesseLovelace](https://github.com/JesseLovelace)): Steam Cloud saves, faster game launches, and fixes that let more games run
- **Dan Perks** ([@danperks](https://github.com/danperks)): in-app JIT without StikDebug, and pairing without a computer
- **bahacan16** ([@bahacan16](https://github.com/bahacan16)): Direct3D 12 and DXMT fixes, game launcher windows, per-game settings, PlayStation controllers, and save backups
- **thebcd69 / BCD** ([@thebcd69](https://github.com/thebcd69), also bahacan16 above): engine memory, exception, WoW64, win32u and D3D12 fixes, the memory-host extension experiment, host tests and tested game lists, taken from his [bcd-games](https://github.com/thebcd69/bcd-games) fork and from his pull requests #337 to #346 (credited late; see `THIRD-PARTY-NOTICES.md`)
- **spitefulowl** ([@spitefulowl](https://github.com/spitefulowl)): Wine and FEX runtime fixes, DXMT texture and memory fixes, audio, the swap tier, and library launch options
- **meshoklv** ([@meshoklv](https://github.com/meshoklv)): controller fixes for games that ship their own XInput or need focus, touch taps that stay off the mouse, and a crash-guard fix
- **TheHadesc** ([@TheHadesc](https://github.com/TheHadesc)): Madeira Dock starts for games whose Steam launch entries do not start at zero, and a touch gamepad that survives the in-game keyboard

Madeira is built on [Wine](https://www.winehq.org/), [FEX-Emu](https://github.com/FEX-Emu/FEX),
[DXMT](https://github.com/3Shain/DXMT) by Feifan He (3Shain) with the Direct3D 9
frontend by David Acevedo (dacevedo12), [rpmalloc](https://github.com/mjansson/rpmalloc)
by Mattias Jansson, [StikDebug](https://github.com/StikDebug/StikDebug),
[StikJIT](https://github.com/StikDebug/StikJIT) and
[idevice](https://github.com/jkcoxson/idevice) for enabling JIT. Thank you to everyone who contributes to them.

<p align="center">
  <a href="https://discord.gg/4t5mNjwCn7"><b>Join the community on Discord</b></a>
</p>

---

<a id="deutsch"></a>
## Deutsch

<p align="center"><a href="#this-version-madeira-0-2-002">English</a> · <b>Deutsch</b></p>

**Madeira 0.2.002** ist eine Version von [Madeira](https://github.com/willfaust/Madeira)
für das **iPad Air 11" (M3)**. JIT ist eingebaut (ohne LocalDevVPN, ohne zweites
Fenster), und **Digimon Story Time Stranger** läuft im Vollbild im Seitenverhältnis
des iPads. Eingerichtet wurde alles nur auf dem iPad, ohne PC oder Mac.

Madeira startet Windows-PC-Spiele auf iPhone und iPad, ohne Jailbreak. Die Spiele
laufen unverändert in einer einzigen iOS-App.

| | |
|---|---|
| **Version** | 0.2.002 ([Release](https://github.com/emrah1818/Madeira/releases/tag/v0.2.002)) |
| **Getestet auf** | iPad Air 11" (M3, 8 GB RAM), iPadOS 27.2.1 |
| **Spiel** | Digimon Story Time Stranger (Steam 1984270) |
| **Downloads** | [`Madeira.ipa`](https://github.com/emrah1818/Madeira/releases/download/latest/Madeira.ipa), `Digimon-Story-Time-Stranger-iPad.zip` (im [Release](https://github.com/emrah1818/Madeira/releases/tag/v0.2.002)) |

### Was diese Version kann

- **JIT über WireGuard, in die App eingebaut.** Madeira ist selbst die Gegenstelle
  des WireGuard-Profils „Loopback“ (Client `10.7.0.10`, Endpoint `127.0.0.1:51820`).
  LocalDevVPN und ein zweites Fenster braucht es nicht mehr: WireGuard einschalten,
  Madeira öffnen, und JIT geht von selbst an (neu in 0.2.002, siehe unten). Während sich der Debugger anhängt (und
  Madeira dabei anhält), übernimmt der JIT-Helfer die Verbindung und gibt sie danach
  zurück. Die App friert deshalb nicht mehr ein. Code: `build/rppairing-ios/src/loopback.rs`.
  Abschalten: `env.MADEIRA_WG_LOOPBACK = 0`.
- **JIT geht beim Öffnen von Madeira an** *(neu in 0.2.002)*. Ist WireGuard an,
  aktiviert Madeira JIT 2–3 Sekunden nach dem Öffnen oder nach der Rückkehr aus
  einer anderen App von selbst: Auf **JIT aktivieren** muss man nicht mehr tippen.
  Ist WireGuard aus, passiert nichts (keine Fehlermeldung). Schalter:
  **Einstellungen › JIT › JIT beim Öffnen von Madeira aktivieren** (standardmäßig an).
- **Gemeldeter Arbeitsspeicher.** `totalphys` in der Config eines Spiels kann den
  RAM, den Windows-Spiele sehen, jetzt auch *erhöhen* (vorher nur senken).
  `avail-phys-floor-mb` legt einen Mindestwert für den freien Speicher fest.
- **Digimon-Story-Time-Stranger-Paket** (`dinput8.dll` mit Quellcode):
  - behebt *„Insufficient memory or disk space“* beim Start, indem es dem Spiel 16 GB RAM meldet;
  - **Seitenverhältnis-Fix:** Die Spieloption **1280 x 800** rendert in **1152 × 800**,
    dem Format des iPad Air 11" (59:41). Keine schwarzen Balken, nichts verzerrt
    (Vert+), HUD richtig platziert, keine Kino-Balken in Zwischensequenzen.
    Grundlage ist der *DSTS-ResPatcher 1.3*, angewendet im Speicher; die EXE des
    Spiels bleibt unverändert.

  Einrichtung: [games/digimon-story-time-stranger](games/digimon-story-time-stranger/README.md).

### Screenshots und Leistung

Gemessen mit **Madeira 0.2.002** auf dem iPad Air 11" (M3) mit Madeiras Leistungsanzeige
(für die Version auf Basis von 0.2.209 gibt es noch keine Messwerte).
Render-Auflösung 1152 × 800 (im Spiel „1280 x 800“), Madeira-Anzeige *native, Fit*.

| | |
|---|---|
| ![Feld: Unterwasser-Ruinen](docs/assets/screenshots/dsts-field.jpg) **Feld** (aufwendige Gegend): **15 FPS**, 65,5 ms, CPU 19 %, GPU 98 %, **5838 MB** | ![Kampf](docs/assets/screenshots/dsts-battle.jpg) **Kampf:** **29 FPS**, 34,6 ms, CPU 30 %, GPU 83 %, **6517 MB** |
| ![Digimon-Menü](docs/assets/screenshots/dsts-digimon-menu.jpg) **Digimon-Menü:** **60 FPS**, 16,7 ms, CPU 18 %, GPU 89 %, **5824 MB** | ![Systemmenü](docs/assets/screenshots/dsts-system-menu.jpg) **Systemmenü:** **60 FPS**, 16,7 ms, CPU 16 %, GPU 73 %, **5817 MB** |

- **Menüs:** 60 FPS. **Kämpfe und der Großteil des Felds:** etwa 30 FPS. In
  aufwendigen Gegenden geht es auf etwa 15 FPS herunter; dort bremst die GPU
  (98 %), nicht die CPU.
- **Speicher:** Madeira belegt etwa **5,8 bis 6,5 GB** der 8 GB des iPads.
- **Wärme:** Das iPad wird beim Spielen *heiß* („Hot“). Spielen am Ladekabel
  geht; wird der Speicher knapp, zuerst MSAA und TAA ausschalten (`mipClampBC=1` in der Config hält ihn unter dem Limit).

### Schnellstart (iPad, ohne Computer)

1. [WireGuard](https://apps.apple.com/app/wireguard/id1441195209) mit dem
   Loopback-Profil installieren und [`Madeira.ipa`](https://github.com/emrah1818/Madeira/releases/download/latest/Madeira.ipa)
   mit SideStore installieren (kostenlose Apple-ID: alle 7 Tage neu signieren;
   Spiele und Spielstände bleiben erhalten).
2. WireGuard einschalten und Madeira öffnen: JIT geht nach 2–3 Sekunden von selbst
   an (der ⚡ neben „Madeira“ wird blau).
3. Für Digimon: `dinput8.dll` in den Spielordner kopieren und die Einstellungen
   aus der [Anleitung zum Spiel](games/digimon-story-time-stranger/README.md)
   übernehmen (große Speicherreservierungen an, `totalphys = 16384`,
   `pool-split = 1`, `dxmt = d3d11.mipClampBC=1`, im Spiel 1280 x 800). Die
   `mipClampBC`-Zeile ist wichtig: Ohne sie kann das Spiel beim Laden neuer
   Gebiete das 8-GB-Limit des iPads überschreiten und wird von iOS beendet.

### So funktioniert Madeira

| Ebene | Aufgabe |
|---|---|
| **FEX-Emu** | übersetzt den x86- und x86-64-Code des Spiels zur Laufzeit in ARM64 |
| **Wine** 11.4 | stellt Windows bereit, gebaut für ARM64EC: Wine selbst läuft nativ, nur der Code des Spiels wird übersetzt |
| **DXMT** | zeichnet Direct3D 9, 10 und 11 mit Metal |
| **madeira-d3d12** | Madeiras eigenes Direct3D 12 auf Metal |

Lizenz: GPL-3.0-or-later mit der Madeira Converter Exception (siehe [Licensing](#licensing)).
Madeira stammt von Will Faust und den Mitwirkenden (siehe [Credits](#credits)).
