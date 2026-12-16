# Quellen für den Port von Madeira Nightly 0.2.209

Grundlage ist das [Quellarchiv 0.2.209-og](https://github.com/camhoc/Madeira/releases/download/0.2.209-og/Madeira.Nightly.0.2.209.og.source.zip) vom 14. Dezember 2026 laut `SOURCE-INFO.txt`.

SHA-256 des ZIP ist `83d7374aa53cb58a908bc4e5370b7d7379ccb657968bc9ba304402e02bfddef7`.

| Teil | Original-Commit laut Archiv | Verwendung |
| --- | --- | --- |
| Madeira | `781ed82494699030b92af2df024b3bfea2937e2f` | Arbeitsstand aus dem ZIP mit Anpassungen für macOS |
| Wine | `50475f5ea5b76f87d6a8ba9e4da573752eba9cb6` | [Quellstand](https://github.com/emrah1818/madeira-wine/tree/6cc49590eb7139831a1b75c5dc77ed23bc7e9aac) |
| FEX | `a43e0b919bf0d44ce4e5e30fee50b436db56da0a` | [Quellstand](https://github.com/emrah1818/madeira-FEX/tree/4c25cf4a092ae37b0fe87814d1e8fa70a5f18bea) mit 41 Patches |
| DXMT | `1b132ed2091c48b8c8fcf4ca7c9b5b73975bdb30` | [Quellstand](https://github.com/emrah1818/madeira-dxmt/tree/7943185608f43625fa77ee4097c924fc77c71061) mit 9 Patches |
| Dock | `9ce5d634fd7c72ad32292d007d533de84beb6a56` | [Original](https://github.com/willfaust/madeira-dock/tree/9ce5d634fd7c72ad32292d007d533de84beb6a56) plus 12 Patches aus `build/dock-patches` |

Die Quellbäume enthalten bereits die in `local-changes/` dokumentierten Änderungen. Die Diffs dürfen nicht ein zweites Mal angewendet werden. Beim Dock erzeugt der Patch-Stapel den Arbeitsstand aus dem ZIP. Die Unterprojekte sind über Git-Commits fixiert. Der rpmalloc-Spiegel liefert den von FEX benötigten Commit.

## Unterschiede beim Bau auf GitHub Actions

- Wine verwendet den macOS-Build aus dem Projekt. GnuTLS und LuaJIT verwenden den Host-Compiler von Xcode. MoltenVK wird aus dem in `tools/build/prepare-graphics.sh` festgelegten Quellstand gebaut. Das Original verwendete eine Bibliothek aus einer früheren IPA.
- KosmicKrisp verwendet Mesa 26.3.1 und die im Archiv dokumentierte Prüfsumme. OpenAL Soft und SDL3 werden im Windows-Build erzeugt und zusammen mit ihren Lizenztexten im Laufzeitpaket geprüft.
- Das Quellarchiv lässt gebaute Bibliotheken und DLLs aus. Vorhandene Eingabedateien des Projekts bleiben erhalten. Die CI erstellt die Laufzeitkomponenten aus den festgelegten Quellen oder lädt sie aus einem passenden, geprüften Cache. Die TLS-Prüfung läuft nach dem Bereitstellen der DLLs.
- Die zusätzlichen ARM64EC-Module aus `build/wine-pe/extra-modules.txt` werden in einem separaten Ordner gebaut. Die App blendet sie standardmäßig aus. Die Liste beschreibt mögliche Module. Das ZIP enthält keine vollständige Liste der tatsächlich ausgelieferten Binärdateien.
- Für den Metal Shader Converter bleibt die vom Projekt geprüfte Bibliothek (4.0 beta 2) erhalten. Die zusätzliche Apple-Bibliothek 4.0.3 ist laut Quellarchiv nicht enthalten.
- Die feste Team-ID ist entfernt. Die IPA wird zur späteren Signierung vorbereitet. Get Help kann ohne den privaten Schlüssel keine Berichte an den Server senden. Das lokale Speichern bleibt verfügbar.
