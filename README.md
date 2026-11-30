# META RADAR PRESENCE

**Who comes and goes on a Wi-Fi network, on an M5Stack Cardputer ADV.**

Current release: [1.0.21](https://github.com/Katiuxa/Meta-Radar-Presence/releases/tag/v1.0.21).

Leave the Cardputer on a network you are allowed to watch. It notices phones and computers as they arrive and leave, and it can show the same list on your phone. No app, no account, and nothing to install on the router.

---

## What you get

Join a Wi-Fi network from the keyboard. The password is typed once and kept on the device. Each network has its own names and its own log, so Home and Work do not share a list. You can give the network a short name, such as Home or Office.

The opening sweeps learn who is already there. Those devices are not marked **NEW** and they are not marked **Last**. After that, a real arrival or departure is what the radar reports.

Name anyone from the device list. A name such as Brother, Partner, or Work Laptop stays with that MAC. Until you name them, a private MAC is shown as **Phone/tablet**, the gateway as **Router**, and a known manufacturer when the address matches one: Apple, Samsung, Google, Xiaomi, Huawei, Amazon, Raspberry Pi, Arris, and others in the built-in list. A name you typed is what you see. The guess never replaces it.

---

## Key features

* **Remote watch:** Turn it on and scan the QR. The Cardputer opens a public page at `bore.pub`. The address on the QR is never your home IP. Open it in Chrome or Firefox, including on mobile data. Keep that tab open. There is no account and no port forwarding.
* **Alerts on the phone:** The page shows who connected and who left, after the first look, so the household already home does not fire a burst of alerts. **Alert sound on** / **Alert sound off** keeps the banner and drops the beep. Tap a row for the full IP and the MAC. The Name button only renames.
* **On the Cardputer:** Phones, computers, and anything you have named raise a small card. OK closes it. Naming stays on the device list, not on the card. An **ALERT** device repeats the beep until you close it. Plugs and other odd devices stay in the list and do not fill the log every time they sleep.
* **Last and NEW:** **Last** is the latest arrival after the radar is already running. **NEW** is a device this network has not seen before. The first scan after power-on is neither.
* **Online hold:** A phone that locks its screen is not marked away at once. Named devices and phones stay **Online** for about a minute. Other devices, about a minute and a half. Refresh drops them immediately if they do not answer.
* **Two rest modes:** Both turn the panel off so the radar draws less power, and both keep watching.
  * From the menu, at your desk: the screen stays black, a small notice pops up, and it beeps if sound is on. OK, or a few seconds, and the panel goes dark again.
  * From the QR screen, when you leave the Cardputer somewhere discreet: no notice and no beep, even if sound is on. The phone page still alerts.
* **Log:** Came, left, and first-time visitors. Orange marks a device that is new to this network.
* **Storage:** Names, per-network lists, and the log are saved on the microSD under `/metaradar/` when a card is present, and in flash if it is not.
* **Help:** Eight short pages on the device, then an author page.

The public page is plain HTTP. A browser will usually refuse a system notification there. What works is the banner on the page, the tab title, and the sound if you left it on. Keep the page in the foreground or the alerts stay on that tab until you look.

A phone that hides its address, or that never answers the network, cannot be seen. The radar does not guess past that.

---

## Controls

| Key | Action |
| :--- | :--- |
| `<` / `>` | Move |
| `OK` | Open, save, or close an alert |
| `Esc` | Back |
| `W` | Wi-Fi networks |
| `S` | Refresh the scan. On the network list, rename that network |
| `N` | New only, in the log |
| `Del` | Clear the log, after a confirm |
| `H` | Help |
| `D` | Log |
| `R` | Rest. From the QR screen this rest is silent |
| `M` | Sound on / off |
| `A` | Alerts on / off, on the alert list |

The menu is Wi-Fi Devices, Alerts, Remote watch, Log, Rest mode, Audio, and Help.

---

## Hardware

* **Supported:** M5Stack Cardputer ADV (Stamp-S3A, ESP32-S3, 8 MB flash, no PSRAM).
* **Not supported:** Original Cardputer. This image is built for the ADV and for DIO flash.

---

## Installation (M5Burner)

1. Open **M5Burner** and select **Cardputer ADV**.
2. Load [`firmware/MetaRadarPresence-1.0.21.bin`](firmware/MetaRadarPresence-1.0.21.bin). This is the full flash image, bootloader included, which is what M5Burner writes.
3. Flash **1.0.21**.

Flash settings match the image header: ESP32-S3, **DIO**, 8 MB, 80 MHz. QIO does not boot on this board. The header is `E9 03 02 3F`.

A file named `MetaRadarPresence-1.0.21-app.bin` is only the application. Do not upload that file to M5Burner.

Direct link: https://github.com/Katiuxa/Meta-Radar-Presence/raw/main/firmware/MetaRadarPresence-1.0.21.bin

---

## Build from source

```bash
python -m platformio run -e cardputer-adv
```

The application image is written to `.pio/build/cardputer-adv/firmware.bin`. Merging that with the bootloader, the partition table, and `boot_app0` at DIO / 8 MB / 80 MHz produces the M5Burner file.

---

## Author

[@Metamovidas](https://github.com/Katiuxa)

More projects: [Meta TV](https://github.com/Katiuxa/Meta-TV-IR)
