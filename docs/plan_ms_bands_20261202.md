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
| Q1 | Front panel: MAIN on 2 m, SUB on 70 cm; pick 70 cm on MAIN. Refused, or MAIN and SUB swap bands? **Answered (20261203):** MAIN alone, or MAIN and SUB on two different bands of the three, in any order (2/70, 2/23, 70/2, 70/23, 23/2, 23/70); never one band on both. **Answered (20261203):** a receiver is not moved onto the other one's band; instead the active receiver (upper or lower, the one that transmits) is switched between the two | 9700 | front panel |
| Q2 | Over CI-V: what the rig answers to a frequency set on MAIN in the band SUB is on (MAIN 2 m, SUB 70 cm, MAIN selected). **Answered (trace 20261203 18:51): FA, refused; no swap.** Test: today's wfba2 does exactly that, so press its 430 BAND key with `wfba2 --trace`: the lines show the `1a 01` read, the `25 00` / `05` set and `fb` (accepted) or `fa` (refused); note what the rig's display does. For fakerig to copy; the clients will not send it any more | 9700 | wfba2 `--trace` and the rig display |
| Q3 | Band stacking register read (1A 01) for the band SUB is on, while MAIN is selected: does it answer? Does it give SUB's current frequency? **Answered (trace 20261203 18:51):** it answers, with SUB's current state (1a 01 02 01: 430.125 FM FIL1); each band has its own register | 9700 | `--trace` |
| Q4 | Tuning MAIN past the band edge into SUB's band (dial, digit click): stops at the edge, or swaps? **Answered (20261203):** neither, tuning wraps within the band (2 m: 144 - 148 - 144 - 148); it never spills into another band | 9700 | wfba2 and the app |
| Q5 | Duplex offset after a band change with DUP+ kept on (70 cm to 2 m): does the rig change the offset per band (1.6 / 5 MHz to 600 kHz)? Do we read it again? **Answered (20261203):** each band has its own offset. So the core reads it again on every band change of the selected receiver, not only when duplex is switched or at TX on | 9700 | `--trace` (0C) |
| Q6 | Selecting SUB (or CHANGE): which receiver is the active one, and what CI-V reports. **Answered (20261203):** the selected receiver is the one that transmits and is shown as the new MAIN; the rig's display swaps top and bottom. **Checked (trace 20261203):** with SUB selected (`07 d2` reads `01`) `25 00` still reports MAIN's 2 m frequency, so over CI-V MAIN stays the band it was; the swap is the display's only. Addition 35 holds | 9700 | rig display and `--trace` |
| Q7 | IC-7110: how are MAIN / SUB done over CI-V (07 D0 / D1, Command29, Selected / Unselected)? Can either receiver be HF, or is MAIN always HF? **Partly answered (20261203):** HF is 160 m up to and including 6 m and 4 m; with dual watch it is HF plus VHF or UHF (never V and U together). The CI-V side is still open | 7110 | its CI-V manual |
| Q8 | IC-7110: 4 m is in the HF group. Is that per region, and does its band stacking register have a code for it? | 7110 | its CI-V manual |

## Model (to agree on before code)

One rule for both rigs:

- **Exclusion groups.** Every band belongs to an exclusion group. MAIN and SUB are never
  in the same group at the same time.
  - IC-9700: each band is its own group (2 m, 70 cm and 23 cm separately).
  - IC-7110: two groups. HF is 160 m up to and including 6 m and 4 m. The other group
    is VHF and UHF (2 m, 70 cm, and airband / WFM receive if it is a band there). With
    dual watch one receiver is on HF and the other on VHF or on UHF, never on both.
  - All other rigs: no groups, nothing changes.
  - MAIN alone (dual watch off, SUB not used): no group is taken by SUB, MAIN may be on
    any band (20261203; the IC-7110 the same).
- **Where the groups come from.** The rig files carry no such data. Proposal: a new
  optional field per band in our rig files, `Bands\N\Group=<n>` (bands without it are
  unrestricted), read by rigfile.c. The alternative, a table in the code per model, is
  worse: the core is meant to be driven by the rig files.
- **What the client does with a band in the other receiver's group.** The rigs do not
  move a receiver onto the other one's band; the operator switches which receiver is
  active, the one that transmits (Q1, 20261203; the IC-7110 the same, its TX band the
  "master"):
  - `<<` / `>>` skip the other receiver's band (group) and go round the rest.
  - Agreed (20261203, as the rig): the chooser and wfba2's BAND keys keep that band, and picking
    it makes that receiver the active one (as M/S select), not a frequency set.
  - MAIN alone (SUB off): every band is free (see above).
- **Tuning wraps within the band (Q4).** A step, digit click, dial or scope click past a
  band edge lands at the other edge of the same band, as the rig: 148.000 plus a step is
  144.000. The client computes the wrap itself, so it never sends a set outside the band
  for the rig to refuse. The band edges come from the rig file's band entry the
  frequency is in.
- **Duplex offset per band (Q5).** The rig keeps an offset per band. The core reads it
  again whenever the selected receiver's band changes, besides when duplex is switched
  and at TX on (core addition 44).

## IC-9700 trace, 20261203 (wfba2 --trace; MAIN 145.575 FM DUP-, SUB 430.125 FM)

- **Dual watch off (16 59 = 00) is "MAIN alone"**: select SUB (07 D1, 07 D2 01) is
  refused (FA). The SUB band read (addition 27 / 35) could not work and tried again
  every few seconds. With dual watch on
  (16 59 = 01) 07 D1 is FB, 03 / 04 read SUB (430.125 FM), 07 D0 goes back: those are
  the short flicks to S on the rig's display (Option > SUB band read turns them off).
  Rule: with dual watch off there is no SUB. The core does not try the SUB read, and
  the clients show SUB as off (wfba2: SUB half dim, no SUB band read).
- **25 00 and 25 01 both give MAIN's frequency** (145.575), selected receiver or not.
  SUB is only readable with 07 D1 then 03 / 04 (addition 35, as built).
- **The duplex offset follows the selected receiver's band**: 0C reads 00 60 00
  (600 kHz) with MAIN on 2 m selected, 00 60 01 (1.6 MHz) with SUB on 70 cm selected.
  So the offset is the selected band's; read again when the selection changes too
  (besides the band change, duplex switched and TX on).
- **FM refuses PBT and the IF filter**: 14 07 / 14 08 (PBT), 1A 03 (filter width) and
  16 56 (filter shape) are FA in FM. Harmless, but the polls are wasted: skip them while
  the receiver is in FM (and DV).
- **Second trace (18:48):** the rig had dual watch on at connect (16 59 read 01 twice);
  the first DUAL-W press sent 16 59 00 and switched it off, the second on again. Check
  (T11): wfba2's DUAL-W lamp shows the rig's state from the first read, so a press
  does what it shows.
- **MAIN / SUB select from wfba2 (07 D2 00 / 01): FB every time**, the selection read
  back at once. With SUB selected SUB is read straight (03 / 04: 430.125 FM), without
  the select-and-back; with MAIN selected the SUB read runs again. 25 00 stays MAIN's
  145.575 throughout, the duplex offset follows the selection (600 kHz / 1.6 MHz).
- **Third trace (18:51), Q2 / Q3:** wfba2's 430 key (MAIN 2 m, SUB 70 cm): the 70 cm
  band stacking register read (1a 01 02 01) answered with SUB's 430.125 FM, the set
  25 00 430.125 to MAIN refused (FA), twice. The 1200 key: 1a 01 03 01 gave 1298.3781
  USB, 25 00 FB, then 26 00 USB: MAIN on 23 cm. 430 after that: FA again.
  Side effect found: after the refused set wfba2 still sent the 70 cm band's mode
  (26 00 FM) to MAIN, and the rig took it. band_go sends the mode once the frequency
  is queued, not after the rig's FB. With the agreed rule (the other receiver's band
  selects that receiver) that path is gone; T12 checks no mode reaches the rig after a
  refused frequency.

## Fakerig (so this can be tested without the radios)

- Model the groups: from the rig file field above, or from a fakerig table until then.
- A frequency set into the other receiver's band (group) is refused, FA, with no swap
  (Q2). The band stacking register of that band answers with the other receiver's
  current state (Q3). Dual watch off: select SUB refused (FA).
- Duplex offset per band (2 m 600 kHz, 70 cm 1.6 MHz, 23 cm 20 MHz), as the rig keeps
  one per band (Q5).
- Tuning that wraps within the band (Q4): a set outside every band refused (FA).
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
| T3 | Band chooser / BAND key: the other receiver's band | that receiver becomes the active one (TX), the bands stay | | |
| T4 | CHANGE | M and S bands exchanged, the selection as Q6 | | |
| T5 | Typed frequency (app keypad) in the other receiver's band | per Q2 | | |
| T6 | Digit click, dial, keypad or scope click across the band edge | wraps within the band as the rig (148.000 + a step: 144.000); never a set outside the band | | |
| T7 | DUP+ / DUP- TX on 2 m and on 70 cm | the TX frequency is RX ± that band's offset | | |
| T8 | Band change with DUP+ kept on, then TX | the new band's own offset, read at the band change (Q5) | | |
| T9 | SUB display after each of the above | SUB's real band and frequency (SUB band read) | | |
| T10 | Scope windows after T1-T4 | each scope on its own receiver's band | | |
| T11 | DUAL-W right after connecting, with dual watch already on at the rig | the lamp lit from the first read; a press switches it off | | |
| T12 | A band change the rig refuses (FA on the frequency) | nothing else sent for it: no mode, no filter; the client shows the rig's state | | |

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

## Status (20261203)

Built, steps 3 to 5 of the order of work; the IC-9700 test matrix (T1-T12) on the radio
is next.

- Core, addition 45 (`7731f2a`): `Group` per band in the rig files (IC-9700: 2 m 1,
  70 cm 2, 23 cm 3), `rigfile_band_group()` / `rigfile_band_span()`; dual watch off sets
  `sub_off` and stops the SUB read; the duplex offset read again on a selection or band
  change; PBT and filter reads not sent in FM / WFM / DV. Tests in test_rig.
- wfba2 (`d326447`): a BAND key for the other receiver's band selects that receiver;
  tuning and digit clicks wrap within the band; SUB shown off with `sub_off`. fakerig
  behaves as the IC-9700 (FA into the other band, select SUB FA with dual watch off,
  offsets per band, `dw on|off`); test_fakerig has an IC-9700 session.
- App (`e2d0975`): `<<` / `>>` skip the other receiver's band, the chooser selects that
  receiver, tuning and digit taps wrap within the band.
- Not yet: T11 (the DUAL-W lamp right after connecting) to be seen on the radio; the
  IC-7110 (Q7).

### TX is on MAIN (20261203, radio)

On the IC-9700, TX is always on MAIN, with MAIN's DUP+/- and offset, whichever band is
selected. Selecting SUB only changes what 0F and 0C report: they then answer for SUB.
Before this fix, the app took the selected band's duplex and showed the shift on SUB.

- **Core**, addition 46 (`b999010`):
  - New fields `tx_split` and `tx_dup_offset` hold MAIN's duplex and offset.
  - They follow `split` and `dup_offset` only while MAIN is selected.
  - 0F is read again when MAIN is selected.
  - Test: `test_tx_dup_main`.
- **App:** the duplex TX frequency comes from MAIN's frequency and offset.
  - With MAIN selected, the big display shows it.
  - With SUB selected, the MAIN line shows it, as "MAIN TX".
  - The DUP+/- label stays the selected band's, since a tap sets the selected band.
- **wfba2** (`0622c33`): the TX frequency is shown on the MAIN half only.
- **Decided (b), addition 47** (app `10c0340`, wfba2 `9cdf704`): a band key for the
  band the other receiver is on puts that band on MAIN, the TX band.
  - MAIN selected: the bands are exchanged (VFO Swap M/S, 07 B0, the rig's CHANGE).
  - SUB selected (the key is for MAIN's band): MAIN is selected.
  - The core reads Split/Duplex again when the selected receiver changes band, since
    each band keeps its own duplex.

### The IC-9700 front panel, confirmed (20261203, radio, photos and video)

- The **upper band is MAIN** and transmits, with its own DUP+/- and offset. The lower
  band is SUB. In wfba2, MAIN is the left half and SUB the right.
- **MAIN knob**, short press: MAIN selected (the upper band lit). Long press (M/S): the
  bands are exchanged (07 B0), so the lower band goes on top and becomes the TX band.
- **SUB knob**, short press: SUB selected (the lower band lit), and TX stays on MAIN.
  Long press (OFF): SUB off, which is Dual Watch off, MAIN alone.
- **One scope**, showing MAIN or SUB (Scope Main/Sub), set apart from the selection.
  wfba2 (`1e0fa32`) has one scope window following it, with the SUB scope tile
  greyed out.
- Offsets seen per band: 2 m 600 kHz; 70 cm 1.6 or 7.6 MHz; 23 cm about 28 MHz. The
  core reads each from the rig (0C).
- The display flipping as a matter of course belongs to satellite mode (tracking and
  Doppler). Not in scope until MAIN/SUB works.
- App on the radio: selecting SUB shows SUB's frequency and plays SUB's audio
  (correct).

### Knob pushes by mode (20261203, radio)

| Mode | Short MAIN | Short SUB | Long MAIN | Long SUB |
|------|-----------|-----------|-----------|----------|
| MAIN only (DW off) | nothing | nothing | exchange: MAIN takes the band left on SUB (145 became 430) | SUB on (MAIN and SUB) |
| MAIN and SUB (DW on) | select MAIN | select SUB | exchange (M/S) | SUB off (MAIN only) |

- In MAIN only mode SUB keeps its band unseen; a long MAIN push brings it to MAIN.
  The core does not read SUB then (`sub_off`), and MAIN's new band arrives as an
  ordinary MAIN frequency and band change (0F / 0C read again).
- Sometimes the display goes into the swap and highlight cycle (likely satellite
  mode, tracking and Doppler). The sequence that starts it is not known yet; see the
  IC-9700 manual.

### From the IC-9700 manuals (Basic 6, Advanced 2, CI-V 4)

- **Knobs** (Basic, p. 2-2, item 9): a push selects MAIN or SUB. Holding M/S (upper)
  for 1 s exchanges MAIN's and SUB's frequency and mode. Holding OFF (lower) for 1 s
  turns Dual Watch on or off.
- **MAIN / SUB** (Basic, p. 3-2): MAIN is the upper half, SUB the lower. TX is on MAIN
  only, except in split. The selected band's readout is clear, the other's greyed out.
  The same frequency cannot be set on both bands.
- **Satellite mode** (Basic, section 7): entered with MENU » SATELLITE, by touching
  [SATELLITE] for 1 s; touching it for 1 s again exits.
  - **MAIN is the downlink (RX) and SUB the uplink (TX)**, the reverse of normal
    operation.
  - NOR / REV tracking: the uplink moves with the dial, or the other way.
  - Modes B / J / L: 435 up and 145 down, 145 up and 435 down, 1270 up and 435 down.
  - This was the display "dance" seen: both readouts moving together.
- **CI-V:**
  - 16 5A 00/01 reads and sets satellite mode. The rig file has it, but it is not polled
    or decoded yet.
  - In satellite mode, 07 00 selects the VFO mode and 07 01 is refused (FA).
- **Next, addition 48:** poll Satellite Mode. While it is on:
  - show SAT in the app and wfba2;
  - TX frequency = SUB's frequency;
  - no DUP± TX frequency;
  - the other band's key is not exchanged.
