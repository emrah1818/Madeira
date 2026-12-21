# DigimonUpscale

MetalFX Temporal upscaling for Digimon Story Time Stranger on Madeira (Wine + DXMT), without ReShade.
A port of [DigimonDLSS](https://github.com/GreatDanish1026/DigimonDLSS) 1.0.5 by GreatDanish (MIT,
`LICENSE-DigimonDLSS.txt`): the game's TAA pass is replaced, its dynamic-resolution rates set the
render size, the scene is jittered, and motion vectors are rebuilt from depth (`motion.hlsl`).
DLSS/FSR are replaced by DXMT's `IMTLD3D11ContextExt1::TemporalUpscale`, which runs MetalFX.

- Put `DigimonUpscale.dll` next to the game's exe, with the `dinput8.dll` from the folder above
  (it loads the add-on when the file is there).
- `DigimonUpscale.ini` is written on first start and read again when it changes.
  Hold L3 + R3 to step through Off, Native AA, Quality, Balanced, Performance, Ultra Performance.
- `DigimonUpscale.log` says what was found and why the game's TAA was used, if it was.
- Without DXMT (or without MetalFX Temporal) the game's own TAA stays.
