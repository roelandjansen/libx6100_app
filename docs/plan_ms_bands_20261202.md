# MAIN / SUB on band-split rigs: test plan

Date: 20261202
Scope: libx6100_app (core and app), wfba2. IC-9700 now, IC-7110 to come.

## The problem

On the IC-9700, MAIN and SUB can never be on the same band. Each of 2 m, 70 cm and 23 cm
is on one receiver at most. The clients do not know this yet:

- App `<<` / `>>` step onto the band the other receiver is on.
- What happens then is not defined anywhere. It might be refused, the bands might swap,
  or the display might show something the rig did not do.
- After CHANGE, a band key or a typed frequency, the display can disagree with the rig.

The IC-7110 has the same problem in another shape: one receiver is HF (up to and
including 4 m), the other above it. For that rig the unit is a band group, not a band.

## First: what the rigs do (questions for the radios)

Nothing gets built before these are answered. Each answer decides a rule below.

| # | Question | Rig | How to find out |
|---|---|---|---|
| Q1 | Front panel: MAIN on 2 m, SUB on 70 cm; pick 70 cm on MAIN. Refused, or MAIN and SUB swap bands? | 9700 | front panel |
| Q2 | Same over CI-V: set a 70 cm frequency on MAIN (25 00 / 05) while SUB is on 70 cm. FB, FA, or a swap? | 9700 | wfba2 `--trace` and the rig display |
| Q3 | Band stacking register read (1A 01) for the band SUB is on, while MAIN is selected: does it answer? Does it give SUB's current frequency? | 9700 | `--trace` |
| Q4 | Tuning MAIN past the band edge into SUB's band (dial, digit click): stops at the edge, or swaps? | 9700 | wfba2 and the app |
| Q5 | Duplex offset after a band change with DUP+ kept on (70 cm to 2 m): does the rig change the offset per band (1.6 / 5 MHz to 600 kHz)? Do we read it again? | 9700 | `--trace` (0C) |
| Q6 | CHANGE (07 B0) with SUB selected: which receiver is selected afterwards? | 9700 | rig display |
| Q7 | IC-7110: how are MAIN / SUB done over CI-V (07 D0 / D1, Command29, Selected / Unselected)? Can either receiver be HF, or is MAIN always HF? | 7110 | its CI-V manual |
| Q8 | IC-7110: 4 m is in the HF group. Is that per region, and does its band stacking register have a code for it? | 7110 | its CI-V manual |

## Model (to agree on before code)

One rule for both rigs:

- **Exclusion groups.** Every band belongs to an exclusion group. MAIN and SUB are never
  in the same group at the same time.
  - IC-9700: each band is its own group (2 m, 70 cm and 23 cm separately).
  - IC-7110: two groups, HF up to and including 4 m, and VHF / UHF (2 m, 70 cm, and
    airband / WFM receive if it is a band there).
  - All other rigs: no groups, nothing changes.
- **Where the groups come from.** The rig files carry no such data. Proposal: a new
  optional field per band in our rig files, `Bands\N\Group=<n>` (bands without it are
  unrestricted), read by rigfile.c. The alternative, a table in the code per model, is
  worse: the core is meant to be driven by the rig files.
- **What the client does with a band in the other receiver's group.** This follows
  Q1 / Q2:
  - If the rig swaps: the client allows it and shows the swap once the rig reports it.
  - If the rig refuses: the client skips the band (`<<` / `>>`), and shows it dim, or
    leaves it out, in the chooser and on wfba2's BAND keys.

## Fakerig (so this can be tested without the radios)

- Model the groups: from the rig file field above, or from a fakerig table until then.
- A set into the other receiver's group does what Q2 says the real rig does: NG, or a
  swap of MAIN and SUB.
- Duplex offset per band (2 m 600 kHz, 70 cm 1.6 MHz, 23 cm 20 MHz), once Q5 says the
  rig does so.
- The TX frequency reported while keyed with duplex (already done).
- An IC-7110 profile once Q7 is known.

## Test matrix (IC-9700)

Start states: every (MAIN, SUB) band pair, six in all.

| Start (M / S) | 2 m / 70 | 2 m / 23 | 70 / 2 m | 70 / 23 | 23 / 2 m | 23 / 70 |
|---|---|---|---|---|---|---|

For each start state, the operations below, done first with MAIN selected and then with
SUB selected, in the app (A) and in wfba2 (W):

| # | Operation | Expected (fill in after Q1-Q6) | A | W |
|---|---|---|---|---|
| T1 | `>>` | the next band, skipping the other receiver's | | |
| T2 | `<<` | the previous band, skipping the other receiver's | | |
| T3 | Band chooser / BAND key: the other receiver's band | per Q1 / Q2: swap, or not offered | | |
| T4 | CHANGE | M and S bands exchanged, the selection as Q6 | | |
| T5 | Typed frequency (app keypad) in the other receiver's band | per Q2 | | |
| T6 | Digit click or dial across the band edge | per Q4 | | |
| T7 | DUP+ / DUP- TX on 2 m and on 70 cm | the TX frequency is RX ± that band's offset | | |
| T8 | Band change with DUP+ kept on, then TX | the offset of the new band (Q5) | | |
| T9 | SUB display after each of the above | SUB's real band and frequency (SUB band read) | | |
| T10 | Scope windows after T1-T4 | each scope on its own receiver's band | | |

The pass rule for every cell: the client shows what the rig's own display shows, within a
second, and never sends a set the rig refuses.

## IC-7110 (when the rig file and the radio are there)

The same matrix with the two groups (HF to 4 m, and VHF / UHF) in place of single bands:

- `<<` / `>>` on a receiver stay within that receiver's group.
- A band in the other group: as T3.
- 4 m is in the HF group, the edge case to test: 6 m to 4 m and 4 m to 2 m on the HF
  receiver.

## Order of work

1. Answer Q1-Q6 on the 9700 (`--trace` logs, photos of the rig display).
2. Agree on the model: the group field and the client rule.
3. Core: rigfile.c reads `Group`; the IC-9700 rig file gets the groups; tests in test_rig.
4. Fakerig: groups and the rig's answer (Q2); tests in test_fakerig.
5. App and wfba2: band stepping, the chooser and BAND keys, the displays. Then T1-T10 on
   fakerig.
6. T1-T10 on the 9700, the table filled in.
7. IC-7110: Q7 / Q8 from its manual, its rig file with the groups, then its matrix.
