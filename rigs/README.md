# Rig files

wfview `.rig` files, used unchanged. The client picks the file whose
`CIVAddress` matches the model ID the radio announces (Transceiver ID,
`19 00`); only Icom files (`Manufacturer=0`) are considered, as wfview does.

## Sources

| Files | Source | Commit |
|---|---|---|
| all except `X6100.rig` and `IC-7110.rig` | wfview, branch `main`, `rigs/` (https://github.com/wf-group/wfview) | `ae0e493` |
| `X6100.rig` | libx6100, `contrib/wfview/X6100.rig` (https://github.com/roelandjansen/libx6100) | `9b75edb` |
| `IC-7110.rig` | wfview's IC-7110 file (rebuilt on it 2026-12-19) plus the local changes below: `VFO Mode` (07, set) and the `HFAttenuators` / `VUHF...` keys; nothing else differs (checked against an installed wfview, 2026-12-22). Tested on the radio: MAIN / SUB, dual watch, ATT / P.AMP per band, MW on channel 0. Started as a draft from `IC-705.rig` (`docs/ic7110_rig_draft_20261127.md`) | - |

Licence: GPL-3.0, as the projects they come from.

## Local changes: keep them when updating

The files are no longer plain copies. Changes made here since the import, which a copy
from wfview (or a rebuild of a file on wfview's base) loses; `git log -- rigs/` has them
all. The ones the core relies on:

- `VFO Mode` (07, settable) in IC-785x, IC-7600, IC-7110 (2026-12-12): memory write
  goes 08 ch, 07, 09; without it MW is sent in memory mode and fails. The IC-7110's was
  lost when its file was rebuilt on wfview's base (2026-12-19) and added back
  (2026-12-22); `test_mw_vfo_mode` checks it on the IC-705, 9700, 7110 and 7300.
- Memory Write / to VFO / Clear in IC-9700 and IC-7300 (2026-12-12).
- libx6100_app keys: `AttenuatorMaxHz` (IC-705), `VUHFFromHz`, `VUHFAttenuators`,
  `VUHFPreamps`, `HFAttenuators`, `HFPreamps` (IC-705, IC-7110; addition 81).
- IC-705: Vd / Id tables, a 4 m band. IC-785x: VSC Status, RX Antenna polled with Max 2.
  IC-7760: Antenna Max 3. IC-9700: Break-In Status up to 2, VFO Swap M/S settable.
- IC-7110: `VFO Mode` and the attenuator / preamp keys above (the rest is wfview's).

So update a file by comparing it with the new wfview one and taking over what changed
there, not by copying it over.

## Updating

Take over what changed in the sources above (see the local changes before), and update the
commit column. Where possible, fix a file upstream as well.

```
diff -u -- rigs/IC-7610.rig ../wfview/rigs/IC-7610.rig
diff -u -- rigs/X6100.rig ../libx6100/contrib/wfview/X6100.rig
```
