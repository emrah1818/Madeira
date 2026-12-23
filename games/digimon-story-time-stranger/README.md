# Digimon Story Time Stranger auf dem iPad (Madeira)

Getestet auf einem **iPad Air 11" (M3, 8 GB RAM), iPadOS 27.2.1**, Steam-Version des Spiels (App 1984270), mit Madeira 0.2.001, 0.2.002 und 0.2.209 Upgrade aus diesem Repository. Läuft mit den Einstellungen unten mit glatten 30 FPS (Median 30 über 2,5 Stunden, kein Absturz).

## Was hier drin ist

`dinput8.dll` ist eine Proxy-DLL. Das Spiel lädt sie aus seinem eigenen Ordner, und sie reicht alles an die echte `dinput8.dll` von Windows weiter. Beim Start macht sie vier Dinge:

1. **Speicher-Anzeige.** Das Spiel prüft beim Start den Arbeitsspeicher und bricht auf dem 8-GB-iPad mit *„Insufficient memory or disk space“* ab. Die DLL meldet ihm deshalb mindestens 16 GB RAM, davon 8 GB frei. Das sind nur die Zahlen, die das Spiel liest, mehr echten Speicher gibt es dadurch nicht.
2. **Seitenverhältnis-Fix ohne Balken.** Das ist eine Umsetzung des *DSTS-ResPatcher 1.3*, nur im Speicher statt in der EXE. Die EXE bleibt also unverändert, und ein Steam-Update oder „Dateien prüfen“ macht den Fix nicht kaputt, solange sich der Spielcode nicht ändert.
   - Der Menüeintrag **„1280 x 800“** rendert in **1152 × 800**. Das ist das Format des iPad Air 11" (59:41).
   - Die Basis ist 16:10: Das Bild wird oben und unten erweitert (Vert+), nicht verzerrt, und das HUD sitzt wie bei 16:10.
   - In Zwischensequenzen werden keine Kino-Balken gezeichnet.
   - Jede der 12 Code-Stellen und die Auflösungstabelle sucht die DLL über ihre Original-Bytes. Passt eine Stelle nicht eindeutig (etwa nach einem Spiel-Update), lässt sie den Fix weg, und das Spiel läuft normal.
3. **Alle Digi-Eier bei Zudomon und Wendimon** (ohne Reloaded-II, nur im Speicher, nach dem Vorbild von Nexus-Mod 92 *Early Digimentals*):
   - Zudomon und Wendimon (Labor-Werkstätten) stellen alle 11 Digi-Eier her (Mut, Freundschaft, Liebe, Aufrichtigkeit, Wissen, Zuverlässigkeit, Hoffnung, Licht, Wunder, Schicksal, Güte), dazu die Spirits der Flamme und des Lichts und das Omni Blade. Jedes kostet 10.000 Bits, braucht keine Materialien und lässt sich beliebig oft kaufen.
   - Alles, was Zudomon sonst erst im Lauf der Story anbietet (56 Einträge wie Brunnen, Iglu, Spielplatz, Zug, Training-Sets B und C), gibt es sofort.
   - Die DLL hakt sich an denselben Stellen ein wie der MVGL.FileLoader von DSTS.ModLoader. Fragt das Spiel nach `data/shop.mbe` oder `data/develop.mbe`, liest die DLL die Tabelle selbst aus dem Archiv auf der Festplatte (`patch.*.mvgl` im Spielordner), baut sie um und gibt sie dem Spiel direkt, genau wie der FileLoader. (Die eigene Lesefunktion des Spiels wird erst später im Hintergrund fertig, deshalb lässt sich ihr Puffer nicht umbauen.) Die Spieldateien bleiben unverändert.
   - Lässt sich die Rezept-Tabelle nicht ändern, verkaufen die beiden die Eier mit den Original-Rezepten (mit Materialien, ohne Ei der Güte).
   - Nach einem Spiel-Update, das diese Stellen oder die Tabellen ändert, lässt die DLL die Shops so, wie sie sind (Hinweis im Log).
   - Ausschalten: eine leere Datei `shopmod-off.txt` neben die `dinput8.dll` legen. Gekaufte Eier bleiben im Spielstand. Mehr Log-Ausgabe: `shopmod-debug.txt`.
4. **Alle Items im Zwischentheater-Shop** (Listen 91–96): jedes Item aus `item.mbe` außer den DLC-Kostümen für ein Hundertstel des normalen Preises (20.000 → 200; mindestens 1 Bit), ohne Story-Sperren und Kauflimit. Eine frühere Version mit 6.000 Zusatzzeilen stürzte beim Speichern ab; diese braucht keine.
   - Quest-Items besser nicht mitten in der Story kaufen. Ausblenden: leere Datei `theater-ohne-questitems.txt` neben der DLL; die 451 Karten sind nur mit einer leeren Datei `theater-mit-karten.txt` dabei (mehr Tabellenzeilen, Verdacht auf Absturz beim Speichern).

`pc/dinput8.dll` ist die PC-Version: nur die Shops (3 und 4), ohne Speicher-Anzeige und Seitenverhältnis-Fix.

In `memhack-log.txt` im Spielordner steht, was gegriffen hat:
```
[shopmod] on: ReadFile at +0x..., GetFileSize at +0x...
[shopmod] patch\data\develop.mbe: read from patch....mvgl, ... bytes, 16 rows added, 0 Zudomon story locks removed
[shopmod] patch/data/shop.mbe: read from patch....mvgl, ... bytes, 32 rows added, 56 Zudomon story locks removed, own recipes (no materials)
[shopmod] patch/data/shop.mbe: patched table handed to the game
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
3. **Im Spiel**, unter Grafikeinstellungen (getestet mit Madeira 0.2.209 Upgrade, glatte 30 FPS):

   | Einstellung | Wert |
   |---|---|
   | Anzeigemodus | Randlos |
   | Auflösung | **1280 x 800** (rendert in 1152 × 800) |
   | Bildrate | **30** |
   | Qualitätsvoreinstellung | Benutzerdefiniert (ergibt sich aus den Werten unten) |
   | VSync | Ein |
   | FXAA | **Ein** |
   | MSAA | **0x** (8x kostet bis zu 1 GB mehr Speicher) |
   | TAA | Aus |
   | Tiefenschärfe | Ein |
   | Bloom | Ein |
   | Volumetrischer Nebel | **Aus** |
   | Screen Space Reflection | **Aus** |
   | Umgebungsverdeckung | Ein |
   | Texturqualität | **Hoch** (bei Speicherproblemen *Mittel*) |
   | Texturfilterung | Anisotrop (16x) |
   | Charakterdichte | Hoch |

   Ergebnis: Median 30 FPS über eine 2,5-Stunden-Sitzung ohne Absturz,
   Speicherspitze 7,3–7,8 GB. Messwerte und Screenshots:
   [README, Screenshots und Leistung](../../README.md#screenshots-und-leistung-gemessen-mit-02209-upgrade).
   - **Speicher knapp** (iOS schließt die App beim Laden eines Gebiets): Texturqualität *Mittel*.
   - **iPad heiß, FPS unter 30:** Umgebungsverdeckung aus, danach Tiefenschärfe aus.
   - **Nicht** `env.FEX_VECTORTSOENABLED = 0` setzen: Damit bleibt das Spiel beim Start mit weißem Bild hängen.
4. Möglichst ohne Ladekabel und ohne Hülle spielen und Pausen machen: Nach 20–40 Minuten wird das iPad heiß und taktet die GPU herunter.

### Wichtig: `dxmt = d3d11.mipClampBC=1`

Ohne diese Zeile stürzt das Spiel an manchen Stellen ab (z. B. beim Laden neuer Gebiete): Es lädt dort Hunderte MB an 4096er-Texturen auf einmal, Madeira überschreitet das 8-GB-Limit des iPads und iOS beendet die App. Die Zeile lässt bei diesen Texturen die größte Stufe weg (4096 → 2048) und spart so rund drei Viertel des Textur-Speichers. Bei 1152 × 800 sieht man davon praktisch nichts.

Kein `swap-mb`/`swap-mode = 2` verwenden: Das verhindert zwar den Absturz, macht das Spiel aber unspielbar langsam. Reicht der Speicher doch einmal nicht, zuerst `mipClampBC=2` probieren oder `swap-mb = 2048` **ohne** `swap-mode`. Auch `avail-phys-floor-mb` wird nicht gebraucht (die DLL meldet schon genug Speicher).

Rückgängig machen: `dinput8.dll` aus dem Spielordner löschen.

## Selbst bauen

```
sh build.sh      # braucht MinGW-w64: apt install gcc-mingw-w64-x86-64
```
`respatch_data.h` enthält die 12 Byte-Stellen des ResPatchers (alt → neu), `shopmod.c`, `mbepatch.h` und `mvgl.h` (Archiv-Leser mit LZ4) den Zudomon-Shop, `memhack.c` den Rest.

Tests (Linux, gcc und Python 3), mit aus dem Spiel exportierten Tabellen (z. B. `data/Base` aus ElderLich/Time-Stranger-Mod-Studio):
```
python3 tests/run-mbepatch-test.py <Base-Ordner>   # Tabellen-Patcher
gcc -O2 -o hooktest tests/shopmod-hooktest.c        # Hooks und Trampoline (x86-64, Windows-Aufrufkonvention)
python3 tests/mvgl.py <Ordner>/patch.dx11.mvgl 'data\develop.mbe=<Ordner>/patch/data/develop.mbe' 'data\shop.mbe=<Ordner>/patch/data/shop.mbe'
./hooktest <Ordner> out patch/data/develop.mbe patch/data/shop.mbe
```
