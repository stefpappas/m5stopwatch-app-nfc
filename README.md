# m5stopwatch-app-nfc — M5Stack StopWatch app

**Website:** [m5stopwatch-apps.web.app/apps/nfc](https://m5stopwatch-apps.web.app/apps/nfc) · **GitHub Pages mirror:** [stefpappas.github.io/…/apps/nfc.html](https://stefpappas.github.io/m5stopwatch-apps-site/apps/nfc.html)

See all seven apps, screenshots and articles: [m5stopwatch-apps.web.app](https://m5stopwatch-apps.web.app) — source of the site: [m5stopwatch-apps-site](https://github.com/stefpappas/m5stopwatch-apps-site)


NFC Card app for the M5Stack StopWatch (C152) with the M5Stack Unit RFID2 (WS1850S, I2C address 0x28). Scans a card and shows everything readable: 7 swipe pages with UID / ATQA / SAK, GET_VERSION chip decode (vendor, type, storage, revision), full memory dump, decoded NDEF records, NFC counter, originality signature, lock & config bytes, memory map and raw TLV bytes. Every scan is saved as a `.txt` note in flash (`/spiflash/nfc_notes/nfc_<UID>.txt`). While open the app raises an open Wi-Fi AP **M5NFC** and serves a captive web page at `http://192.168.4.1` to browse, download and delete the notes (auto-refresh).

**Device:** M5Stack StopWatch C152 (ESP32-S3R8, 16 MB flash, 8 MB PSRAM, 466x466 AMOLED, BMI270 IMU, CST820 touch, ES8311 codec + mic, Wi-Fi/BLE).
**Framework:** [M5Stack M5StopWatch-UserDemo](https://github.com/m5stack/M5StopWatch-UserDemo) V1.0 (MCUI / mooncake-ui), ESP-IDF v5.5.x.

## Hardware

Grove port: connect the Unit RFID2 (shares the Grove port with ToF/AudioPlayer/Scales — only one unit at a time). The app powers the Grove port on open and releases it on close. Raw I2C master on I2C_NUM_1 (SDA G10, SCL G11).

## Screenshots

<img src="screenshots/nfc_card.png" width="230" alt="NFC Card: UID, chip and memory">
<img src="screenshots/nfc_ndef.png" width="230" alt="Decoded NDEF records">
<img src="screenshots/nfc_chip.png" width="230" alt="Chip details (GET_VERSION decode)">
<img src="screenshots/nfc_map.png" width="230" alt="Memory map">

## What is in this repo

```
├── app/app_nfc/             → copy to `main/apps/app_nfc/` of StopWatch-UserDemo
├── common/                → copy contents to `main/apps/common/` (needed by this app)
├── required-hal/          → HAL additions this app needs (copy over `main/hal/` if your project is unmodified upstream)
├── assets/images/         → copy the icon to `main/assets/images/`
├── webpage/nfc-notes-page.html   → the web page this app serves (reference copy; the firmware serves the raw string in `main/apps/app_nfc/notes_ap.cpp` — edit it there and rebuild)
├── LICENSE
└── README.md
```

## Install into StopWatch-UserDemo

1. Copy `app/app_nfc` into `main/apps/app_nfc`.
2. Copy any `common/` items into `main/apps/common/`.
3. Copy any `assets/images/*.pam` into `main/assets/images/`.
4. Add the icon name to the `images` list in `tools/asset_baker/assets.cmake` (e.g. `icon_nfc`).
5. In `main/apps/apps.h` add: `#include "app_nfc/app_nfc.h"`.

6. **HAL**: copy `required-hal/*` into `main/hal/` (these are the upstream files plus this app's additions: hal.h, hal_pmic.cpp, hal_network.cpp). If you have your own changes there, merge only the added functions.
6. In `main/main.cpp` add: `GetMooncake().installApp(std::make_unique<AppNfc>());`
7. Build and flash (ESP-IDF v5.5.x):

```bash
idf.py -DIDF_TARGET=esp32s3 build
esptool.py --chip esp32s3 -p <PORT> -b 921600 write-flash 0x20000 build/StopWatch-UserDemo.bin
```

## Ready-to-flash firmware

The full firmware image (one flash, all custom apps) lives in its own repo:
**[m5stopwatch-firmware](https://github.com/stefpappas/m5stopwatch-firmware)**.

```bash
git clone https://github.com/stefpappas/m5stopwatch-firmware
esptool.py --chip esp32s3 -p <PORT> -b 921600 write-flash 0x20000 m5stopwatch-firmware/firmware/StopWatch-UserDemo-full-20261227.bin
```

Flash the app partition at `0x20000` — bootloader, partition table and NVS of the watch stay untouched.
After flashing open the launcher and pick the app. Bundled third-party libraries and their licences:
see `THIRD_PARTY_NOTICES.md` (the image is built without the AGPL-licensed `app_kkavatar`).

## Web page

`webpage/nfc-notes-page.html` is the page this app serves (extracted from the `R"NFCHTML(...)NFCHTML"` raw string in
`main/apps/app_nfc/notes_ap.cpp`). The firmware serves that string directly — to change the page edit it there and
rebuild. To open it on a phone: connect to the watch's Wi-Fi AP and browse to `http://192.168.4.1`.

## Notes

- Only one Grove unit can be powered at a time (Grove power is switched per app).
- Touch gestures: swipe left/right or A/B for pages, swipe up/down to scroll; hold A+B to exit (as in the other apps of the firmware).

## License

MIT — see [LICENSE](LICENSE) (Copyright (c) 2026 stefpappas and M5Stack Technology CO LTD).

## Support the project

- ♥ **GitHub Sponsors:** https://github.com/sponsors/stefpappas
- ☕ **Ko-fi:** https://ko-fi.com/watchapps
- **Parts used / affiliate links:** https://m5stopwatch-apps.web.app/apps/nfc (buying through them supports development at no extra cost)
