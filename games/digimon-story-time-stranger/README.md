# Digimon Story Time Stranger auf dem iPad (Madeira)

Getestet auf einem **iPad Air 11" (M3, 8 GB RAM), iPadOS 27.2.1**, Steam-Version des Spiels (App 1984270), mit Madeira 0.2.001, 0.2.002 und 0.2.209 Upgrade aus diesem Repository. Läuft im Spiel mit flüssigen 30 FPS, im Menü mit 60 FPS.

## Was hier drin ist

`dinput8.dll` ist eine Proxy-DLL. Das Spiel lädt sie aus seinem eigenen Ordner, und sie reicht alles an die echte `dinput8.dll` von Windows weiter. Beim Start macht sie zwei Dinge:

1. **Speicher-Anzeige.** Das Spiel prüft beim Start den Arbeitsspeicher und bricht auf dem 8-GB-iPad mit *„Insufficient memory or disk space“* ab. Die DLL meldet ihm deshalb mindestens 16 GB RAM, davon 8 GB frei. Das sind nur die Zahlen, die das Spiel liest, mehr echten Speicher gibt es dadurch nicht.
2. **Seitenverhältnis-Fix ohne Balken.** Das ist eine Umsetzung des *DSTS-ResPatcher 1.3*, nur im Speicher statt in der EXE. Die EXE bleibt also unverändert, und ein Steam-Update oder „Dateien prüfen“ macht den Fix nicht kaputt, solange sich der Spielcode nicht ändert.
   - Der Menüeintrag **„1280 x 800“** rendert in **1152 × 800**. Das ist das Format des iPad Air 11" (59:41).
   - Die Basis ist 16:10: Das Bild wird oben und unten erweitert (Vert+), nicht verzerrt, und das HUD sitzt wie bei 16:10.
   - In Zwischensequenzen werden keine Kino-Balken gezeichnet.
   - Jede der 12 Code-Stellen und die Auflösungstabelle sucht die DLL über ihre Original-Bytes. Passt eine Stelle nicht eindeutig (etwa nach einem Spiel-Update), lässt sie den Fix weg, und das Spiel läuft normal.

In `memhack-log.txt` im Spielordner steht, was gegriffen hat:
```
[respatch] resolution table patched: menu 1280x800 -> 1152x800
[respatch] aspect fix on: 12 of 12 places (16:10 base, Vert+, HUD, no cinema bars)
[memhack] GlobalMemoryStatusEx: total ... -> 16384 MB ...
```

## Einrichtung

1. **DLL kopieren:** `dinput8.dll` in den Spielordner legen, neben `Digimon Story Time Stranger.exe`. In der Dateien-App findest du ihn unter: Auf meinem iPad → Madeira → wine → drive_c → Program Files (x86) → Steam → steamapps → common → Digimon Story Time Stranger.
2. **Madeira, Spieldetails von Digimon:**
   - Kompatibilität → **Große Speicherreservierungen**: ein. Das Spiel reserviert beim Start 256 GB Adressraum.
   - Anzeige → Auflösung: **native (2360×1640)**. Seitenverhältnis & Skalierung: **Fit**.
   - Erweitert → Config dieses Spiels:
     ```
     totalphys = 16384
     pool-split = 1
     dxmt = d3d11.mipClampBC=1
     metalfx-upscale = 2.0
     env.MADEIRA_EC_HOOK_TRACE = 0
     ```
3. **Im Spiel**, unter Grafikeinstellungen: Auflösung **1280 x 800** (rendert in 1152 × 800), Anzeigemodus randlos.
   - **Empfohlen (getestet mit Madeira 0.2.209 Upgrade):** Qualitätsvoreinstellung *Hoch*, dann **MSAA 0x**, **FXAA an**, **TAA aus**. MSAA 8x kostet am meisten Speicher (bis 7,4 GB statt 6,3 GB).
   - **Mehr FPS oder iPad wird heiß:** zusätzlich *Volumetrischer Nebel* und *Screen Space Reflection* aus. Mit *Sehr niedrig* waren es im Test etwa 42 FPS statt etwa 35 auf *Hoch*.
4. Am besten mit Ladekabel spielen.

### Wichtig: `dxmt = d3d11.mipClampBC=1`

Ohne diese Zeile stürzt das Spiel an manchen Stellen ab (z. B. beim Laden neuer Gebiete): Es lädt dort Hunderte MB an 4096er-Texturen auf einmal, Madeira überschreitet das 8-GB-Limit des iPads und iOS beendet die App. Die Zeile lässt bei diesen Texturen die größte Stufe weg (4096 → 2048) und spart so rund drei Viertel des Textur-Speichers. Bei 1152 × 800 sieht man davon praktisch nichts.

Kein `swap-mb`/`swap-mode = 2` verwenden: Das verhindert zwar den Absturz, macht das Spiel aber unspielbar langsam. Reicht der Speicher doch einmal nicht, zuerst `mipClampBC=2` probieren oder `swap-mb = 2048` **ohne** `swap-mode`. Auch `avail-phys-floor-mb` wird nicht gebraucht (die DLL meldet schon genug Speicher).

Rückgängig machen: `dinput8.dll` aus dem Spielordner löschen.

## Selbst bauen

```
sh build.sh      # braucht MinGW-w64: apt install gcc-mingw-w64-x86-64
```
`respatch_data.h` enthält die 12 Byte-Stellen des ResPatchers (alt → neu), `memhack.c` den Rest.
