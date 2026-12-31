# libx6100 app 0.1

**Quick install guide for Android**

An Android app to operate an Icom radio over its network connection: receive, transmit, spectrum
scope, waterfall and FreeDV RADE. It is free software (GPL-3.0-or-later) and not affiliated with Icom.

## What it needs

| | Minimum |
|---|---|
| Android | 10 or newer |
| Processor | 64-bit ARM (arm64-v8a): nearly every phone and tablet that has Android 10 or newer. Not for Intel devices or most emulators |
| Free space | about 60 MB (the APK is 27 MB) |
| Screen | any size, held upright (portrait only) |
| Network | Wi-Fi in the same network as the radio, or the radio reachable over the internet. About 1 Mbit/s each way with the standard audio (PCM16 at 48 kHz), much less with Opus |
| Microphone | only to transmit speech; a Bluetooth headset works too |

## Install (sideloading)

The app is not in the Play Store. Installing an app from a file is called *sideloading*. The words
differ a little per brand and Android version.

1. On the phone, open <https://github.com/roelandjansen/libx6100_app/releases> and download `libx6100_app-0.1-arm64.apk`.
2. Open the file: tap the download notification, or find it under **Downloads** in the Files app.
3. The first time, Android says that this app may not install unknown apps. Tap **Settings**, switch on **Allow from this source**, and go back.
4. Tap **Install**. If Play Protect does not know the app, choose **More details > Install anyway**.
5. Switch **Allow from this source** off again: **Settings > Apps > Special app access > Install unknown apps**.

**If the phone refuses**

- **Samsung:** *Auto Blocker* stops every sideloaded app. Switch it off for the installation under **Settings > Security and privacy > Auto Blocker**, and on again afterwards.
- **"Unverified developer":** Google is introducing a check on who made an app: since September 2026 in Brazil, Indonesia, Singapore and Thailand, elsewhere expected from 2027. Such a phone needs **Allow apps from unverified developers** in the developer options, once, with a restart and a 24-hour wait.
- **"App not installed":** a copy signed with another key is on the phone. Uninstall that one first; its saved connections are lost.
- **From a computer:** with USB debugging on and Android's platform tools installed, `adb install libx6100_app-0.1-arm64.apk` works too.

Only install the APK from the page above. A newer version goes over the old one, and the saved connections stay.

## Set up the radio

The names differ a little per model. Look in **SET > Network**, or on radios with Wi-Fi in
**SET > WLAN SET > Remote Settings**.

1. Connect the radio to the network: an Ethernet cable, or the radio joined to the Wi-Fi network.
2. Note the radio's **IP address**. A fixed address, or a reservation in the router, saves looking it up again.
3. Set **Network Control** to **ON**.
4. Under **Network User1**, set an **ID** and a **password**. Do not use a password that is in use elsewhere.
5. Leave the ports as they are: **50001** (control), **50002** (serial) and **50003** (audio), all UDP.
6. To switch the radio on from a distance, set **Power OFF Setting (for Remote Control)** to **Standby/Shutdown**.
7. Switch the radio off and on, so the network settings take effect.

The radio accepts one remote program at a time: close RS-BA1, wfview or the other program first.

## Connect

![IC-7110 on 2 m](images/android_ic7110_2m.png)

1. Start **libx6100 app** and allow the microphone (to transmit) and notifications (the sound keeps running with the screen off).
2. Fill in a **name**, the radio's IP address at **Server**, and the **username** and **password** set on the radio. Control port: 50001.
3. Tap **Save**, then **Connect**. Up to 16 radios can be saved.

**The main controls**

- The **upper or lower half of a digit** tunes up or down; holding **F-INP** opens the keypad.
- Tap the **mode**, **filter**, **step** or **band** to change it.
- Tap the **spectrum** to tune there, drag it sideways to tune in steps.
- **PTT** transmits as long as it is held. **VOL**: tap to mute, hold for the volume.

## Radios

The app talks to the radio's own network connection; no computer is needed at the radio.

**Tested on the author's own radios**

| Radio | Network connection | Notes |
|---|---|---|
| IC-7850, IC-7851 | Ethernet | the same radio in another finish; MAIN and SUB |
| IC-7760 | Ethernet | MAIN and SUB |
| IC-9700 | Ethernet | two bands, D-STAR |
| IC-705 | Wi-Fi only | D-STAR |
| IC-7110 | Wi-Fi only | MAIN and SUB, D-STAR; *Audio latency* 300 ms |
| Xiegu X6100 | wfserver or x6100_trx on the radio | |

**Should work, not tested**

| Radio | Network connection | Notes |
|---|---|---|
| IC-7610 | Ethernet | MAIN and SUB |
| IC-7300MK2 | Ethernet | |
| IC-905 | Ethernet | D-STAR |
| IC-R8600 | Ethernet | receiver only |

These have their rig file in the program, but nobody has reported on them yet. Older Icom radios
without a network connection (IC-7300, IC-7100, IC-7600, IC-9100 and others) can only be reached
through wfview's server program (wfserver) on a computer at the radio; that is not tested, except
with the X6100. The IC-7700 and IC-7800 are not supported.

## Digital voice: FreeDV RADE and D-STAR

- **FreeDV RADE is built in**, V1 and V2, receive and transmit, on every radio here that has SSB; no other program is needed. Tap the **mode**, then **FreeDV** at the end of the list: choose V1 or V2, fill in the call sign and grid, and switch **Receive** on. With **TX RADE** on, PTT sends RADE. The station can also show on [FreeDV Reporter](https://qso.freedv.org).
- **D-STAR** is supported on every radio that has it: IC-705, IC-7110, IC-905 and IC-9700. The radio does the coding itself. In DV, the screen shows the station heard; hold the **mode** to set the route: CQ, repeater, reflector or call sign.

## If something does not work

- **It stays at connecting:** check the address, that Network Control is ON, that the phone is on the same network, and that no other remote program is connected.
- **The login is refused:** the ID and password are those of Network User1 on the radio, with capitals as typed there.
- **The sound drops out:** raise **Audio latency**, to 300 ms over Wi-Fi, or pick an Opus codec.
- **No modulation:** allow the microphone (**Settings > Apps > libx6100 app > Permissions**), and leave *Rig mic input* at "LAN while connected".
- **Away from home:** forward UDP ports 50001, 50002 and 50003 in the router to the radio, and use the public address at **Server**. The home address of the radio can go in **Internal address**: it is tried when Server gives no answer. The radio does not encrypt its password, so use one for the radio alone.

Problems and questions: <https://github.com/roelandjansen/libx6100_app/issues>
