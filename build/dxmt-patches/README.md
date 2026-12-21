# Madeira's DXMT patches

Changes to DXMT (the `dxmt` submodule) that live in this repository until
they are in DXMT's own repository. `apply.sh` applies them, in file-name
order, to the `dxmt` working tree before `build/dxmt-ios/build.sh` (the
native Direct3D 9 frontend in `libdxmt_combined.a`),
`build/wine-i386/build.sh` (the 32-bit DLLs) and
`build/windows-runtime/build.sh` (the 64-bit DLLs) build DXMT; it skips a
patch that is already applied, and `apply.sh --revert` takes them out. The
`dxmt` submodule pin does not change.

| Patch | What it fixes |
|---|---|
| `0001-d3d9-index-range-per-draw.patch` | A 32-bit Direct3D 9 indexed draw copies only the index bytes it reads, instead of the whole index buffer before every draw after a lock (Call of Duty: Black Ops drew at 2 to 20 FPS). `env.MADEIRA_D3D9_INDEX_RANGE = 0` goes back to the whole copy. Checked by `tests/host/check-d3d9-index-range.py` |
| `0002-d3d11-video-device-fallback.patch` | With `env.MADEIRA_D3D11_NO_VIDEO_DEVICE = 1`, refuse a Direct3D 11 device explicitly requested for video so Unity can fall back to CPU-backed Media Foundation samples. Ordinary rendering devices still work. |

A patch must apply on the current `dxmt` pin. When the pin moves, rebase the
patches onto it (or drop a patch the new pin already covers).

0012 pass-time-trace-samplebuf (camhawk): the pass-time counter sample buffer asked for 131072 B (limit 32768), so the trace never started on A.A.U.; now 1024 slots.

0024 framegen-pyramid-flow (port-221): frame generation's motion search runs coarse to fine over a 4-level luminance pyramid (after AMD FidelityFX FSR3 optical flow, MIT, as DroidDeck's DD-FG adapts it) with a 3x3 vector median, about +-240 px of motion at full size instead of +-48 px. Its kernels compile as their own library, so a failure leaves the single-level search. `env.MADEIRA_FRAMEGEN_PYRAMID = 0` goes back to the single level.
