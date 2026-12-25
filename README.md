# libx6100_app

Remote client for Icom-protocol radios on the network (RS-BA1 / wfview UDP protocol), written in C with an LVGL user interface. It connects to a wfview server (wfserver) or straight to an Icom radio with built-in LAN. First target: the Xiegu X6100 via wfserver.

Status: working on Android and the Linux desktop against an X6100 (wfserver) and an IC-7851 (built-in LAN): RX, TX, scope, waterfall, meter and basic controls.

<p>
<img src="docs/images/android_x6100.png" alt="Android, X6100 via wfserver" width="300">
<img src="docs/images/android_ic7851.png" alt="Android, IC-7851 built-in LAN" width="300">
</p>

*Left: X6100 via wfserver, 1.395 MHz AM. Right: IC-7851 over its own LAN port, 7.205 MHz AM.*

<img src="docs/images/x6100_trx_cqww_cw.png" alt="x6100_trx in CQ WW CW" width="600">

*libx6100's `x6100_trx`, the X6100's own front end, whose remote head mode runs on this core; here on its own receiver in CQ WW CW (2026-11-28): 20 m at 14.040 MHz, 10 W, FIL3 at 300 Hz, the RF scope over +-48 kHz full of contest stations and the audio scope beside it.*

## Features

- Connects to a wfview server or an Icom LAN radio over UDP: host name or IPv4, control port, username, password. The CI-V and audio ports are taken from the radio's announcement.
- Android: up to 16 saved connections on the connect page. Pick one to fill the form; Save keeps the form under its name (the same name replaces, a new one adds), Delete removes the picked one. The single profile from before becomes the first entry, named after its host.
- The rig is identified from its Transceiver ID reply and matched to the wfview `.rig` file with the same CI-V address. An unknown model is a hard error.
- RX audio: LPCM 8/16 bit, µ-law, ADPCM and Opus, mono or stereo. Mono rigs play on both channels. Stereo (Icom: main left, sub right): with dual watch main left and sub right; with a single receiver (right channel silent for 0.3 s) main on both. Rigs with dual watch: by default the selected receiver on both sides, following MAIN / SUB (2026-11-20); the rig-name menu can also give main left / sub right, or main or sub on both sides.
- Frequency: a tap on a digit's upper / lower half adds / takes one there, a long press, or F-INP between << and >>, opens the keypad (1 2 3 / 4 5 6 / 7 8 9 / . 0 ENT as the rig's F-INP keys, DEL beside the entry; 2026-12-11); < and > beside it step (repeating while held), << and >> above them a band down / up (round, to the band's last frequency; 2026-11-21). Band button (the rig file's bands, the last frequency per band kept), the step kept per mode and the last one chosen, on disk (it began at 100 Hz on every connect; 2026-11-22), FIL long press: the width of that filter (Filter Width), SQL: the squelch slider. PWR beside the meter (rigs with RF Power): the rig's RF power in %, amber under 10 %, a tap the slider (2026-11-20); under it the watts that gives on the TX band (the rig file's band power, a quarter in AM; 2026-11-27).
- Audio watch: NO AUDIO in the status bar when no audio packets came for 2 s, NO OUTPUT when they come but the phone plays none; a lost link (also 5 s without audio) is connected again by itself after 2 s.
- AGC per receiver on a rig with its own AGC per receiver (785x, 7610, 7760): the AGC row shows, sets and asks the selected receiver's (2026-11-22). Split: while transmitting the frequency, mode and band show the TX side (2026-11-20). SPLIT in the AGC row (dim off, amber on, a tap switches it; always there on a rig with Split/Duplex, so the row does not shift), SPLIT TX with the frequency and mode of the other VFO / receiver in amber at the top left of the scope, as x6100_trx (under the sub line while that shows; 2026-11-20). Status bar: the receiver / VFO as the rig has it (MAIN / SUB on the 785x, 7760, 7610; MAIN A ... SUB B on the 9700; VFO A / B on one-receiver rigs; SPLIT added), a tap chooses (VFO Main/Sub Band, VFO A / B Select); UTC date and time. VOL: a short tap mutes RX and TX (silence in place of the mic), a long press the volume. Scope markers as x6100_trx: red main / A, green sub / B, yellow TX with split, dashed with a letter tag each in its colour (stacked T, M, S on one column, as the IC-7851), for 10 s after a change also through the waterfall, << / >> at the edge when out of view.
- Dual watch (rigs with two receivers and VFO Dual Watch in the rig file): DW in the AGC row (dim off, amber on; a tap switches it on the rig); while on, the big frequency is the active receiver (tagged MAIN or SUB) and the other one is on a line over the top left of the spectrum (SUB 14.074.000 USB). A tap on that line makes it the active one on the rig, with the scope; tuning, mode and filter then go there.
- Band: the band name (`GEN` outside the rig file's bands) opens a chooser with every band of the rig file: 60 m on every HF rig, 4 m where the rig file has it (the IC-705 too, receive only). A band visited this session comes back as it was left; the rig's band stacking register only for a band not visited yet. A long press on the band name lists the band's three stacking registers (`1  144.300.000  USB`), a tap goes there (2026-12-07) with the register's tone mode, tone and TSQL, and on the IC-9700 / 705 / 905 its duplex and offset too (core addition 61; wfview takes frequency and mode only).
- Tone, split and duplex (2026-12-06): in FM a TONE tag takes AGC's place (OFF / TONE / TSQL / DTCS, the rig's tone squelch function on the IC-9700 and IC-705), a tap steps it. SPLIT / DUP in the AGC row: a tap switches split, or DUP- / DUP+ / off where the rig has duplex; a long press types the split TX frequency or the duplex offset on the keypad. Settings act on the selected receiver.
- Nothing moves as values change (2026-12-08): mode, filter, step, band and the AGC row have fixed widths and are right-aligned, in a monospace font (DroidSansMono on Android, the big frequency stays proportional): `AGC SLOW` / `AGC  MID`, `PRE OFF` / `PRE 1`. The AGC row takes a smaller font when its tags do not fit (IC-785x with DW, SQL, SPLIT and ANT1 IO-A ran into each other, cut at both ends; 2026-12-17).
- WFM: a 200 kHz passband centered on the scope, the filter shown as WIDE, the filter key does nothing there (the rig has one fixed filter in WFM). `ATT N/A` where the rig has no attenuator (the IC-705 above 4 m: the rig file's `AttenuatorMaxHz`).
- A rig refusing commands it always answers (an IC-9700 in a DV gateway mode, core addition 59): in terminal mode the rig name at the top turns amber, `IC-9700 refuses` (no scope, RF power, NB, ...; audio and tuning still work); in access point mode (every command refused, the ID query too) the overlay says `refuses all commands (DV gateway access point mode?)`, without Power on.
- D-STAR (IC-9700, IC-705, IC-905; core additions 63-65): a long press on the mode in DV lists the routes from the local repeater the rig has in R1: Local CQ, Gateway CQ, Echo, Info, Unlink, then the reflectors (`Link REF030 C`), repeaters (`Rpt PI1ALK B`) and calls used before; the route in use is marked, a tap sets UR / R1 / R2. What the rig transmits with, from its own DR mode too, is learned into the state file (`dv_rpt`, `dv_ref`, `dv_call`, 12 each). `ui-preview ... dv` shows the list.
- RX gain (2026-12-12): per connection, 100-1600 % (0 to +24 dB) after the volume, with a soft limiter over 0.7 of full scale (core session_set_rx_gain / profile.rx_gain). The rigs send their LAN audio at their AF output level, 50 % by default on most, so the received audio is often 20-30 dB under full scale; the app's connect page and wfba2's Connect Set have the field. 100 % leaves it as received. Live: the app's VOL long press shows RX gain in dB under the volume (saved into the connection in use, and its saved entry, when the radio screen pauses); wfba2 has RX GAIN on its main window.
- TX audio: Opus, PCM16, PCM8, µ-law and ADPCM (mono), from the phone or desktop microphone. Android: per connection the microphone (Phone, or Bluetooth headset: the session then runs in call mode with the headset as the call device, RX over the call link too) and a mic gain of 100-400 %; while keyed the PTT button shows the mic peak (TX -9 dB, TX CLIP). The rig's DATA OFF MOD is set to its LAN input while connected and put back at the disconnect (per connection, on by default; from the rig file's Data Off Mod Input).
- Spectrum and waterfall from the radio's scope data:
  - tap to tune to a point, drag sideways to tune by steps
  - span chooser; long press switches centre / fixed
- Multi-scale analog meter as in libx6100 `x6100_trx`: S / Po, SWR, COMP and ALC arcs, with the same needle ballistics (80 ms attack, 900 ms release) and peak hold.
- Controls: frequency (keypad entry, checked against the rig file bands), tuning step, mode, filter, AGC, preamp, attenuator, scope span and mode, frequency lock, volume.
- Only the controls the rig file defines are shown. AGC names follow the rig: Icom FAST / MID / SLOW, X6100 FAST / AUTO / SLOW.
- TX: hold-to-talk PTT, the ATU button with the rig's tuner state (ATU ? not known yet, ATU OFF, ATU ON green, TUNING amber; no button for a rig whose rig file has no tuner, as the IC-9700; short press: in / out, also without TX; long press: a tune cycle), PTT time-out (as wfview, 30–999 s). RX audio is muted on the phone while keyed.
- The rig on / off: tap the rig name at the top, Power on or Power off (asks again). Power off also leaves the LAN connection (2026-12-12): 1.5 s later the radio screen closes, as back does, and the profiles show; connect again to switch the rig on. While a rig in standby gives no state, the "reading radio state" overlay has a Power on button. Works from standby when the rig keeps its LAN alive (its power on over LAN setting); CI-V 18 01 / 18 00 to the address from the login, as wfview does. Native console: `power on|off`.
- PTT safety guards:
  - PTT is released on finger up, on a lost press, on app pause or loss of the window, on a lost microphone, on link loss, on disconnect, and on a missing UI heartbeat.
  - When the app disconnects while keyed, PTT off is sent straight to the rig.
  - At an SWR of 3:1 or more for three readings in a row while keyed, PTT is released (core addition 52).
- Android: foreground service with a low-latency Wi-Fi lock, so audio keeps running with the screen off. Audio follows headphone and Bluetooth changes without a reconnect.
- FreeDV RADE (2026-12-24, core additions 91 / 92): **FreeDV**, the last entry of the Mode list, opens its menu: Receive on / off, RADE V2 or V1, MAIN or SUB (two-receiver rigs), TX RADE, My call, Grid, Reporter and Remember. While receive runs the speech plays in place of the modem tones and two lines over the spectrum show the modem (green in sync: SNR and offset; while searching `search 45%  -32 dB`: V2's detector as a share of what sync takes, noise gives about 35-60 %, and the audio level; in amber TUNE HIGHER \/ LOWER, `no audio` or `silence (squelch?)`; V1 shows the level only, rade_c does not give its detector) and the call sign heard (DE ...); a tap on them opens the menu. With TX RADE on, PTT sends RADE from the microphone with My call in the reliable text, and on release the end-of-over before PTT drops (TX RADE is kept only with Remember on, so PTT does not send RADE by surprise after a restart). Reporter lists the station on qso.freedv.org while receive runs (frequency, USB / LSB, RADE mode, transmitting, call signs heard with SNR), as wfba2 does. Set the rig to USB (or USB-D) with no compression and the ALC barely moving; the lines show the receiver's mode, or in amber why it is wrong (V2 off USB, anything but USB / LSB; V1 on LSB is allowed for older stations on 40, 80 and 160 m). My call, Grid, Reporter, V1 / V2 and MAIN / SUB are always kept; with **Remember** on (2026-12-25) Receive and TX RADE too, so the next connect starts as this one was left. `make TARGET=android-arm64` fetches and cross-builds RADE once (`tools/rade-build.sh`, cmake and the NDK; rade_c, its Opus 1.6.1 and freedv-backend, all BSD-2, checked by SHA-256); `RADE=0` builds without it. RADE makes the APK about 18 MB bigger, nearly all of it neural network weights (V1 and V2). The library goes into the APK stripped (2026-12-25); the unstripped one stays as `build/android-arm64/libradio-debug.so`, for crash traces.

## Targets

| Target | Platform | State |
|---|---|---|
| `native` | Linux desktop (SDL2), test mode with text output and commands | working |
| `android-arm64` | Android 10 (API 29) and later, portrait | working |
| `x6100` | Xiegu X6100 as a control head (ARMv7, glibc) | planned |

### X6100 as a control head

The `x6100` target runs on the X6100 itself, with its baseband left off. The X6100 then acts as a hardware control head for a remote Icom, reached through wfserver or the radio's built-in LAN:

- **Display:** the same `ui/` operating screen on the 800 × 480 display, in landscape as `x6100_trx`.
- **Audio:** remote RX audio on the X6100's own speaker and headphone output, its microphone feeding remote TX, through ALSA on the X6100 codec.
- **Front panel:** VFO knob, encoders, keys and PTT through libx6100's input handling, mapped onto the same session controls.
- **Baseband:** never started. The X6100's own RF side stays idle and does not transmit.

## Building

Requirements:

- GNU make and a C11 compiler.
- **native:** SDL2 development files.
- **Android:** Android NDK (30.0.16248370), SDK platform 36, build-tools 37.0.0 and a JDK (javac). No Gradle needed.
- **X6100:** zig.

```
make TARGET=native
make TARGET=native test
make TARGET=native preview
make TARGET=android-arm64 apk
make TARGET=x6100
make DEBUG=1 TARGET=native
```

Toolchain paths come from the environment or a local `config.mk` (copy `config.mk.example`, not committed). A missing signing keystore is created on the first `apk` build.

`make TARGET=native preview` builds `ui-preview`, which renders the operating screen with made-up data to a PPM file:

```
./build/native/ui-preview /usr/share/fonts/truetype/DejaVuSans.ttf out.ppm 1080 2400 [mode|keypad|vol|tx|refuse1|refuse2|dv]
```

`dvrx` an IC-9700 in DV with a station heard; `refuse1` / `refuse2` show an IC-9700 refusing commands (DV gateway terminal / access point mode). `UI_PREVIEW_MONO=<font.ttf>` renders with a monospace font as the app on Android does.

The native test mode:

```
./build/native/radio <host> <control-port> <user> <password> [client-name] [rx-codec] [rx-rate] [latency-ms] [tx-codec] [tx-rate]
```

## Deviations from wfview

wfview main is the reference for protocol, timing and behaviour. Where this client differs, on purpose:

1. IPv4 only.
2. Link loss after 15 s without a packet on the control stream, or on the CI-V stream once open (wfview's own server value), or when the radio closes a stream. Audio alone does not keep the link: an IC-7851 dropped control and CI-V and went on sending audio. PTT is released locally.
3. An unknown model is a hard error.
4. "Radio not responding!" is shown after 20 are-you-there attempts.
5. AGC Status is read at start-up and after each set.
6. Scope Span is read at start-up and after each set.
7. µ-law TX uses the 16-bit segment ends. wfview `audioconverter.cpp` uses the 13-bit ends on 16-bit samples, which drives most samples into the top segments. To be reported upstream.
8. RX audio is muted on the client while keyed (radio monitor / RX audio during TX).
9. Disconnect: the sockets stay open up to 1 s after the shutdown, the radio's retransmit requests are answered and the disconnect goes out 3 times on each stream; the token is removed whenever the login took, also without streams. wfview sends all once and closes, which left an IC-7851 holding the session for about 90 s.
10. A radio busy without another client (our own earlier session still closing) is logged out of and into again, at least 1 s apart, up to 10 times.
11. RX Mode and RX Frequency (IC-9700: Selected / Unselected Freq and Mode), and RF Power (2026-11-21), are polled at High at the least (the rig files have Medium): a mode, DATA or filter change made on the rig, or the sub's frequency (no broadcast for the sub), showed only after several seconds. And a change of the active receiver (VFO Main/Sub Band) asks both receivers' frequency and mode at once.
12. No audio data for 5 s while control and CI-V run (with the rig file in, not around TX) counts as a lost link: "No audio from the radio". The app and x6100_trx connect again 2 s after a lost link (the new session first; the old stays until that works).
13. RX audio dropped as late (the ping delay estimate, as wfview) for 1 s without a break: the estimate starts afresh. Stuck high (a step of the rig's clock in its ping stamps, a stall) it dropped all audio for up to 20 s, now and then until a new connect. The status bar shows LATE while audio is dropped this way.
14. Android: the playback stream is watched (2026-11-20): one that failed to reopen is tried again each second, one whose callback has not run for 1 s while connected is reopened (NO OUTPUT now and then, until a reconnect).
15. TX refused by the server (wfserver gives TX audio to the first client only: wfview still connected): the PTT button says TX IN USE. After a reconnect that gets no TX where the connection had it (the old session still held it at wfserver), the app connects once more 3 s later, at most 3 times (2026-11-20).
16. The CI-V service block 1A D0-E7 is never sent, whatever the rig file says (core addition 58): on the IC-9700 1A D0 is All Reset without a password, 1A D7 arms a write of the Ethernet MAC address and 1A E6 reads and writes the calibration record. A frame in that range is dropped and shows in the CI-V trace as `civ !`.
17. A rig that refuses (FA) reads it always answers is told from the refusals, as no CI-V read shows an IC-9700's DV gateway mode (core addition 59): three refused in a row is "refusing", no answer with data for 3 s "refusing all"; meanwhile the recurring Scope On/Off (it recurs until the first scope row) is held, so nothing is sent again and again. A refused ID query counts too.
18. The IC-9700's SUB is polled from its band stacking register, never taken from the rig's broadcasts: the rig broadcasts changes on the selected band only, and not to the port that made them.
19. A band stacking register is decoded by the rig file's MemFormat from the frequency on (HF rigs: data / tone mode, tone, TSQL; IC-9700 / 705 / 905: data, duplex / tone mode, tone, TSQL, DTCS, offset, call signs), not by fixed offsets; a register picked from the list sets its tone and duplex too (core addition 61). The core can step the memory group on rigs with Memory Group (08 A0, IC-705 / 905; addition 60).
20. The IC-9700 browses the memories of its other bands with GROUP (core addition 62: each band's memory group). Out of DV the rig is taken out of DR first with VFO Mode (07), as its own key does (core addition 67); the IC-9700, 705 and 905 rig files gain VFO Mode and the DV call sign entries (additions 63, 67).
21. Memory Contents can be written back as read (core addition 68): a channel's bytes as the rig gave them, with a new channel number, every field kept (tone, duplex, DV call signs, name); an empty channel is cleared with Memory Clear. wfview writes a memory from its own fields only. Used by wfba2's memory editor to move and insert channels.
22. Rig file corrections over wfview's: the IC-9700 has OFF, BK-IN and F-BKIN, so Break-In Status goes to 2 (wfview: 1; 2026-12-11).
23. What is received in DV is read (core addition 69): 20 00 (caller, note, UR, RPT1, RPT2), 20 01 (message) and 20 02 (status) with 02 (Hamlib's read; 01 is the write, which the IC-9700 refused: trace 2026-12-11), while a receiver is in DV only (the rig sends none of it over the LAN on its own), status twice a second, the others once; an FA to them is no refusal. Read with 02 (01 is the transceive output form, refused as a read), as Icom's CI-V reference (IC-7110) has it and the IC-9700 answers (traces 2026-12-11): two header flag bytes, caller (8), note (4), called (8), R1 access / area repeater, R2 link / gateway (8 each); the message (20); the status bits (voice 40, signal 10, last call mine 20, BK 08, EMR 04, not DV 02, packet loss 01: RADIO_DV_RX_*); FF for nothing heard since power on. The app shows the caller over the bottom left of the scope (green while it receives, then how long ago).
24. The GPS / D-PRS position a caller sends is read too (core addition 70): 20 03 with 02 (2026-12-16: 02 00, the data number asked with, the IC-9700 refuses with FA; the answer is taken with or without the 00) (the position: call / SSID, symbol, latitude and longitude in BCD with N / E flags, altitude, course, speed, date, as the CI-V reference lays them out) and 20 04 with 02 (the GPS message), in the same DV round (each once in 2 s). The core gives degrees and the Maidenhead locator (dv_locator); the app adds the locator to the DV line when the position is the caller's own.
25. The rig's own position (GPS Position, 23 00: its GPS or manual position; added to the IC-705 and IC-905 rig files as the IC-9700's has it) is read each 10 s in DV (core addition 71), for the distance and bearing to a caller's position (dv_distance, great circle); dv_locator_pos gives a locator's centre for clients that let the user set one. The app shows them after the locator: `JO22NC 35 km 154°`.
26. RX-ANT (core addition 72, 2026-12-12): `Antenna RX-ANT` (RIG_RX_ANT) as a type for rig_set_value / session_set_value, 0 / 1, switches the RX ANT IN / OUT jacks for the antenna in use: the antenna as last read goes out again in 12 aa rr with the new second byte (IC-7610, 785x, 7760; unsupported where the rig sends no second byte). The IC-7760 rig file allows ANT1-4 (Antenna Max 3, it had 1).
27. Receiver keys changed on the rig show sooner (core addition 73, 2026-12-12): of the scheduler's 22 ticks a round the S meters (Highest) had every even one and Medium High, Medium and Medium Low one each, so on the IC-785x, with some twenty Medium Low reads (ANT, ATT, P.AMP, AGC, NB, NR, MAIN and SUB), a change made on the rig showed about 11 s later. While receiving five of the even ticks go to Medium Low and Medium (three a round each) and Medium High (two): those reads come round in about 4 s, each S meter of two about every 180 ms. While transmitting the TX meters keep all of Highest's.
28. IC-785x ANT-RX I/O (2026-12-12, from the IC-7850/7851 CI-V reference): RX Antenna (16 53, per receiver) is OFF / A / B, the file had Max 1; raised to 2 and polled (Medium Low, MAIN and SUB). Command 12's second byte is RX ANT OFF / ON for ANT1-3 (ANT4: always 00); the rig refused 12 00 01 with RX-I/O A set. Filter Shape (16 56, SHARP / SOFT) is refused in AM, where the rig has no DSP filter type.
29. Last heard (2026-12-12): the age a client shows (`2m15s ago`) is its own clock from when it saw the caller; the rig gives no time with 20 00-02 and nothing comes from the D-STAR network. The rig keeps its last caller, so the first read after a connect may be from long before: radio_state dv.rx_seen stays false until the core sees a new caller after that first read, or the RX status with voice / signal. Till then the app shows no caller (2026-12-13; before, `--m--s ago`), as x6100_trx, which says DV NOTHING HEARD YET.
30. Supply voltage and current (core addition 74, 2026-12-13): Vd Meter (15 15) and Id Meter (15 16) polled at Low (one tick in 22, about every 0.6 s each on LAN; Id at Highest with the TX meters while transmitting), calibrated by the rig file's Voltage / Current tables. The app shows them at the meter's top left (`13.8 V` over `0.4 A`; no Id on the X6100). Icom has no CI-V command for temperature. The IC-705 file had the IC-7300's Voltage / Current tables; now as the IC-705 CI-V reference has them (Vd 0000 = 0 V, 0075 = 5 V, 0241 = 16 V; Id 0000 = 0 A, 0121 = 2 A, 0241 = 4 A): a 7 V battery read about 12 V, so the 5 W battery scale (Vd under 10 V) never came on.
31. The route the rig transmits with, always shown in DV (core addition 75, 2026-12-14): dv_route_text makes one line of UR / R1 / R2 (`Gateway CQ via PI1UTR B`, `Reflector REF030 C via PI1UTR B`, `Echo via PI1UTR B`), dv_route_is_command tells Unlink / Info / Echo (commands to the repeater, no QSO). The app shows it as `TX ...` above the received lines, caller or not, amber for those commands; x6100_trx too. Before, the route was only seen in the route list: a call could go out still on Echo or still linked.
32. Reply to the last caller (2026-12-14): the app's D-STAR route list starts with `Reply PA3XYZ` (UR the caller, through the gateway) when a caller was heard while connected, as x6100_trx's route panel and wfba2's REPLY key; the call is not listed twice. Before, answering a gateway call needed the call from the learned list.
33. Typing a reflector, repeater or call in the app (core addition 76, 2026-12-14): the D-STAR route list ends with New reflector... / New repeater... / New call..., each a letter pad (ui_text_open: 0-9, A-Z, /, space, DEL, ENT). REF030C or REF030 C both work: dv_book_entry puts it in the book's form (`REF030 C`, the module 8th); the route is set from the repeater in R1 and the entry kept in the book. A reflector or repeater without a module letter opens the pad again with that hint. `ui-preview ... text` shows the pad.
34. D-STAR details in the app (core addition 77, 2026-12-14): a tap on the TX row or the received lines opens them (ui_info_open): the caller with UR / R1 / R2 and its message; its GPS position (dv_coord: `52 05.123N  005 07.456E`), locator, distance and bearing, altitude, course and speed (when moving), GPS time and message; what the rig transmits with: MY call, UR / R1 / R2, TX message. `ui-preview ... dvinfo` shows it.
35. Pinned D-STAR entries in the app (2026-12-14): a long press on a reflector, repeater or call in the route list pins it: shown first in its group, marked `*`, kept in the state file (`dv_pin_ref`, `dv_pin_rpt`, `dv_pin_call`), never pushed out by what is learned; a long press on a pinned one unpins it. The app's counterpart of x6100_trx's dvref / dvrpt / dvcall in its conf. ui_chooser_open_long: a long press per item (items then choose on a short click).
36. Antenna in the app (2026-12-14): an ANT tag at the end of the AGC row where the rig file has Antenna (IC-7610, 785x, 7760, ...). A tap steps ANT1 ... the rig file's Max; a long press steps ANT-RX I/O OFF / A / B on the IC-785x (RX Antenna, Max 2) or else switches RX-ANT (`RIG_RX_ANT`) where the rig sends that byte. Shown as `ANT2`, `ANT2 RX` or `ANT1 IO-A`, amber while the receive path leaves the antenna in use; the state follows the rig's answer. The preview takes another rig file with `UI_PREVIEW_RIG`.
37. D-STAR caller card in the app (core addition 78, 2026-12-16): a new caller heard while connected opens a card in the place of the DV lines, like the IC-9700 RX pop-up: the call (green while receiving, `RX` / `heard`), its message, position, distance, bearing and locator (only when the GPS data is the caller's own), the route the rig transmits with and `R1 ... to ...`. It stays 10 seconds after the caller ends; a tap closes it. core/dv_card.c holds the shared part (dv_card_make fills the card, dv_card_due the timer), so x6100_trx-style heads and wfba2 show the same card. `ui-preview ... dvrx` shows it.
38. Access repeaters in the app (core addition 79, 2026-12-16): the repeater the rig keys into (R1) can be picked from the app. The rig's own repeater list cannot be read or chosen over CI-V, and R1 alone (1F 01) leaves the rig on its old frequency, so the app learns each repeater the rig sits on (MAIN in DV, R1 a repeater with its module, DUP- / DUP+ with the offset; from the rig's DR mode or set by hand) with its frequency and shift (core/dv_access.c; state file `dv_acc`, 12, newest first; simplex is not learned: a hotspot, or R1 left from before while tuning). The D-STAR route list shows them as `Use PI1ALK C  145.7375 -0.6` (not the one in R1 now); it also opens with no repeater in R1, then with these only. A pick sends VFO Mode (07: DR left, as the rig's own key), then after 400 ms the frequency, DV, duplex and offset, and R1 / R2 with the route in use kept (Gateway CQ stays Gateway CQ via the new repeater; Local CQ when none); nothing is learned for 6 s meanwhile. `UI_PREVIEW_STATE=<state file> ui-preview ... dv` shows the list. Only with MAIN selected (the IC-9700 transmits DV on MAIN; with SUB selected the rig's rx[0], its duplex read and a pick's 07 and frequency are SUB's): nothing is learned then, and the list says `Repeaters: select MAIN first` in their place (dv_access_main_selected; also where rx[0] is MAIN always, Command29, as the duplex read and 07 follow the selected band, 2026-12-16). Not tried on the radio yet.
39. S meter of the unselected receiver on a band exchange rig (core addition 80, 2026-12-19): the IC-9700 and IC-7110 answer 15 02 for the selected band only and have no other S meter. The other receiver's reading was kept from the last SUB read (SUB selected for it every 3 s, on the IC-7110 every 15 s), so with dual watch SUB's needle stood still while its audio went on. Now only the selected receiver has an S meter; the other's is not known (wfba2: its needle rests), and the readings taken while SUB is selected for a read are left out (they moved MAIN's needle for a moment). Select SUB to see its meter live.
40. Attenuator and preamp steps per band (core addition 81, 2026-12-19): rig file keys `VUHFFromHz`, `VUHFAttenuators` / `VUHFPreamps` and `HFAttenuators` / `HFPreamps` (libx6100_app, as `AttenuatorMaxHz`) name the Attenuators / Preamps entries the rig takes from that frequency up and below it; `rigfile_attenuators_at` / `rigfile_preamps_at` give the list for a frequency (all while it is not known, none above `AttenuatorMaxHz`). IC-7110: only 20 dB up to 74.8 MHz (SUB on 80 m: the key went to 10 dB first, refused), only 10 dB above; P.AMP 2 on HF / 50 MHz only (IC-705 too). On 133 MHz wfba2's ATT went OFF, 10, then 20 dB, which the rig refused: the key stuck on 10 and OFF never came back (P.AMP the same at P.AMP 2). The app's pickers, wfba2's keys and x6100_trx's remote ATT now take only the steps of the selected receiver's band.
41. Squelch status for an RX lamp (core addition 82, 2026-12-20): 15 01 (noise / S meter squelch, busy) where the rig file has it, else 15 05 (Various Squelch), read for each receiver the rig addresses into `sql_open` (state and `rx[]`). The rig files poll neither (wfview shows none). Its own slot in the scheduler (`RIG_PRIO_SQUELCH`): two of Highest's even ticks a round while receiving, so the S meters keep four (each of two read about every 300 ms, was 200) and the squelch of each of two receivers is read about every 600 ms (one receiver: 300). On a band exchange rig (IC-9700, IC-7110) the selected band's only, as its S meter (addition 80). wfba2's RX lamp and the app's RX in the status bar: white while receiving, green while a squelch is open, as RS-BA1 (`rig_rx_busy`, one rule for both; green as before where the rig file has no squelch status). `UI_PREVIEW_SQL=open|shut` in the preview.
42. Slider values in the app (2026-12-21): the Volume, Squelch and RF power popups show their value on the title line, right-aligned, and it follows every − / + step and drag (only the RX gain slider under Volume had one; a + tap went unconfirmed). 0-100 % as the VOL and SQL tags round it (254 of 255: 100 %); RF power `35%  69 W`, the watts from the same `pwr_w` as the PWR label (a quarter in AM; % alone where the rig file has no power for the band). `ui_slider_open_fmt` takes a formatter; `ui_slider_open` is the % one.
43. Memory channel names (core addition 83, 2026-12-22): `rig_write_memory_name` / `session_memory_name` set a channel's name, written as Memory Contents over the channel's own record as read, so tone, duplex, the second frequency set and the DV call signs stay as the rig holds them (printable ASCII, padded with spaces; refused when too long, or for an empty or unread channel: write it first). Names read in full, 16 characters (`RADIO_MEM_NAME_LEN` was 10). And the IC-705, IC-7110, IC-7100 and IC-9100 had no names at all: their MemFormat has 34 fields, the reader kept 32 and the name is the last (`RIG_MAX_MEMFIELDS` now 48). `test_memory_name` on the IC-7110 layout.
44. Memory channels edited in place (core addition 84, 2026-12-22): `rig_write_memory_edit` / `session_memory_edit` with a `struct radio_mem_edit` set a channel's frequency, mode, filter, data, tone type, tone and TSQL frequencies and name, each only when given; the rest stays as the rig holds it. An empty channel is made new from the rig file's layout (the group in use, split off, blank calls and name, 88.5 Hz tones, DTCS 023), never from another channel's record, whose offset, DTCS code and D-STAR calls would come along. With split off the second set (F G H I J N O) gets the same, as the IC-705 / 7110 manuals ask. Values are checked (a mode of the rig file, filter 1-3, CTCSS 67.0-254.1 Hz, printable ASCII). Memory reads now also give the tone type, duplex and tone / TSQL frequencies (`radio_memory` tone_type, duplex, tone_tenths, tsql_tenths). Addition 83's name write is this with the name alone. `test_memory_edit` on the IC-7110 layout.
45. Memory Clear and Memory to VFO in memory mode (core addition 85, 2026-12-22): the select (08 ch) is followed by 08 alone before the action (0B / 0A), then VFO Mode (07) as before. The IC-7110 manual has 08 alone "selects the Memory mode" and 08 ch "selects the Memory channel"; on the IC-7110 a channel cleared from wfba2 stayed, as the select left it in VFO mode. The IC-9700 enters memory mode with the select, so the extra 08 changes nothing there. MW still goes without it (in VFO mode, after 07). `test_mw_vfo_mode` checks the order.
46. No TX request where the rig cannot transmit (core addition 86, 2026-12-22): `session_tx_inhibited()` is true on WFM (receive only) and on the airband, 108-137 MHz in any mode; `tx_ptt` and `tx_tune` then return `SESSION_ERR_TX_INHIBIT` and send nothing. The TX frequency is MAIN's VFO A, VFO B with split. Other frequencies, out of the amateur bands too, still go to the rig, which refuses what it must. The app greys PTT there with NO TX WFM / NO TX AIRBAND on it and skips the ATU tune; wfba2 and the X6100 head use the same check. `test_tx_inhibit`.
47. OVF in the app (2026-12-24, as wfba2's LCD OVF and the X6100 head's): the rig's ADC overflow (Overflow Status, polled with the S meters, about twice a second, a snapshot each time), red in the status bar right of the VFO name, shown 2 s after the last read that had it, so a lasting overload shows steadily and a single peak caught does not flicker. Placed, so nothing moves when it shows; not while transmitting.
48. A swept scope's tail not swept yet (core addition 87, 2026-12-24): the IC-7110's scope sweeps, and starts again from the left at each frequency change, so while tuning it sends rows whose right part is zero (its trace: 24 rows in a row ending at point 241 of 475); wfba2's scope showed "no data" on the right half until tuning stopped, the rig's own screen keeps the old trace there. A trailing run of four or more zero bins is now filled from the last row of the same span, moved by the change of its low edge, so the old signals stay at their frequency. A zero run the last row had too (the X6100's widest span) stays. `test_scope_sweep`.
49. A client's own sound in the playback (core addition 88, 2026-12-24): `audio_sdl_set_mix()` sets a function the SDL playback callback calls after the session has filled the buffer (stereo float, at the device's rate), to add sound of its own; wfba2's FreeDV (RADE) receiver adds its decoded speech this way, on the output Option > Audio chose, where a second SDL output would not open (one device only: plain ALSA, SDL's dummy driver). NULL removes it.
50. A client's filter over the captured audio (core addition 89, 2026-12-24): `audio_sdl_set_capture_filter()` sets a function the SDL capture callback calls with the mic buffer (mono float, at the capture rate) before the session takes it, to change it in place; wfba2's FreeDV RADE transmit puts its modem audio there in place of the mic, so the LAN TX level, PTT time-out and TX checks stay the core's. NULL removes it.
51. A keyed scope row that is mostly zero (core addition 90, 2026-12-24, IC-7110 trace): while transmitting the IC-7110 sends rows zero but for its own signal, so addition 87 filled only the zeros right of the signal and the left of the scope went black. While the rig transmits, a row with at least three quarters zero bins has every zero filled from the last received row at its frequency, the TX signal kept on top, and is not kept as the last row. Rigs that show a real scope during TX send few zeros and are left alone. Test: `test_scope_sweep`.
52. FreeDV RADE receive and transmit (core addition 91, 2026-12-24; from wfba2): `core/fdv.c`, RADE V1 / V2 (rade_c, BSD-2) on MAIN or SUB, the speech played in place of the modem tones, the microphone encoded while keyed, the call sign in FreeDV's reliable text (freedv-backend, BSD-2; V2 streamed, V1 in the end-of-over). A host (wfba2, the Android app) gives PTT, the receiver's mute, its audio hooks and a log through `struct fdv_host` and feeds the receiver's audio each pass; its playback and capture callbacks call `fdv_audio_mix()` / `fdv_audio_capture()`. Built with RADE when `FDV_RADE` is defined, from the archives `tools/rade-build.sh DIR [host|android-arm64]` makes (rade_c 2.0.0 with Opus 1.6.1, and the reliable text of freedv-backend 2.0.0 / 1.0.1, checked by SHA-256; afterwards only DIR/install is kept, about 30 MB of 300); without it `fdv_available()` is false and every target still links.
53. FreeDV Reporter (core addition 92, 2026-12-24; from wfba2): `core/fdv_reporter.c` lists the station on qso.freedv.org while RADE receive runs: socket.io over a plain websocket to port 80 (freedv-backend's protocol, role `report_wo`), with the receiver's frequency and sideband, RADEV1 / RADEV2 and transmitting, and each call sign decoded with its SNR. Its own thread does the network; POSIX sockets, so Linux, macOS and Android alike.
54. A second server address (core addition 93, 2026-12-25): `profile.host_alt`, `host` or `host:port` (the control port when none is given), empty for none. When the first address does not resolve, or nothing came from it in 3 s, the session goes to the other one, in turn until one answers; from then on it stays there. For a router without hairpin NAT (Cisco C1100): the public address works from outside, the internal one on the local network. `session_info.host_alt` tells which is in use, the status which is being tried. The app's connect page and wfba2's Connect Set have it as Internal address (optional, per connection). A new session starts with the first address again. Test: `test_session_loopback`.

## Security notes

- **The radio's network protocol does not protect the password.** Icom's LAN login only
  obfuscates it, and the audio and CI-V streams are not encrypted. Across any network you
  do not trust (the internet, a shared Wi-Fi), reach the radio through a VPN; do not
  forward its ports (50001-50003) from a router.
- **Stored passwords are plain text.** The Android app keeps them in its private settings
  (app backup is off, only the launcher activity is exported); wfba2 in
  `~/.config/wfba2/connections.conf` (mode 0600). Anyone with the device unlocked, or root,
  can read them: use a radio account for this, not a password used elsewhere.
- **The native test client** (`radio <host> <port> <user> <password>`) takes `-` as the
  password: it then comes from `RADIO_PASSWORD`, else one line on stdin. A password given
  as an argument shows in `ps` to every user on the machine.
- **Release APKs**: set `RADIO_KEYSTORE_PASS`; the `android` default is for local test
  builds and `tools/apk-build.sh` warns about it. The password reaches `keytool` and
  `apksigner` through the environment, not their command lines.
- Short or malformed CI-V frames from the radio are dropped (2026-12-21: a 4-byte frame
  read past the buffer; found by a security review, covered by `test_short_frames`).

## To do

- Clear connection errors instead of a silent `connecting`: host name not resolvable, no reply to the login within a few seconds, login refused (with the reason).
- Two-receiver rigs (IC-785x, IC-7610, IC-7760): show the sub receiver as VFO B.
- Spectrum scaling per rig (reference level / dB scale).
- Tuning steps from the rig file's `Tuning Steps` section (now a fixed list).
- More controls: RF gain, NB / NR, VFO B.
- `x6100` control-head target (see above).

## References

- [wfview](https://github.com/wf-group/wfview), branch main: protocol, timing and rig file format.
- [libx6100](https://github.com/roelandjansen/libx6100): X6100 support, `contrib/wfview/X6100.rig`, meter design (`tools/x6100_trx.c`).

## Licence

GPL-3.0-or-later. See `LICENSE`.

Each source file carries:

```c
// SPDX-License-Identifier: GPL-3.0-or-later
```

Third-party code keeps its own licence and copyright notices:

- LVGL 9.2.2: MIT
- Opus 1.5.2: BSD
- adpcm-xq: BSD
- rade_c 2.0.0 (FreeDV RADE) and the Opus 1.6.1 it builds: BSD 2-clause / BSD; freedv-backend 2.0.0 / 1.0.1 (the reliable text): BSD 2-clause. Fetched and built by `tools/rade-build.sh`, not in this repository; their notices go into the APK (`assets/licences`) and wfba2's release
