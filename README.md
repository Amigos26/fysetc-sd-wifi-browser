# FYSETC SD-WiFi File Server

[Polski](README.pl.md)

Firmware for the **FYSETC SD-WiFi v2.1 (ESP8285H16, 2 MB flash)**. It lets you browse and download files from the adapter's microSD card over your local Wi-Fi network. The dashboard, file browser, and update dialogs follow the main language requested by your browser. English is the default, with Polish selected for Polish locales.

## How it works

| Address | What it does |
| --- | --- |
| `/` and `/status` | Display the device status and connected Wi-Fi name, open the SD root automatically, and show volume size and format. The same page includes Restart and signed OTA. |
| `/files` | Browse directories and download individual files. SD errors are displayed inside the browser. |
| `/api/status` | Return JSON with uptime, Wi-Fi status, firmware version, free heap, and the last reset reason. |
| `/dir` and `/download` | Provide the ezShare-style HTTP file endpoints. |

Use the adapter on a trusted local network. The card is opened read-only. The v2.1 board shares SPI with the host without a hardware multiplexer. The firmware checks whether the bus is busy before mounting the card, and releases it after each request. Test the adapter with the host idle before using it alongside equipment that writes continuously.

If the adapter loses Wi-Fi during operation, it tries to reconnect for 60 seconds. If it is still offline, it starts the `CpapDash-XXXX` access point with Wi-Fi setup at `http://192.168.4.1`. The saved network stays in place. If the portal times out, the adapter tries that network again.

## Build and install

Install [PlatformIO](https://platformio.org/install/cli) and run this command from the project directory:

```sh
pio run -e cpapdash
```

PlatformIO writes `.pio/build/cpapdash/firmware.bin`. The default build supports browsing and restart. To enable signed OTA, provision a public key before building. For the first USB2UART installation, follow [the board-specific instructions](docs/HARDWARE.md). After the adapter joins your Wi-Fi network, open its IP address in a browser.

## Enable signed OTA

Use OpenSSL and Python 3 to generate a signing key locally and embed its public key:

```sh
umask 077
mkdir -p .ota
openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out .ota/signing-key.pem
python3 tools/provision_ota_key.py .ota/signing-key.pem
pio run -e cpapdash
```

Install that raw image once via USB2UART or an existing compatible updater. Keep the private key local. To build an OTA update, increase `OTA_RELEASE` in `src/config.h` and update the displayed application version in `src/config.h` and `platformio.ini`. Build and sign:

```sh
pio run -e cpapdash
python3 tools/sign_ota.py .pio/build/cpapdash/firmware.bin \
  --key .ota/signing-key.pem --output firmware-signed.bin
```

Upload `firmware-signed.bin` under **OTA update**. The adapter verifies its signature before staging the image and checks the image digest before restarting. It rejects older and equal release numbers. Updates write to the ESP8285 flash. The microSD card is not needed to install firmware.

## Acknowledgments and license

Based on [hms-cpap-arduino](https://github.com/hms-homelab/hms-cpap-arduino), starting at upstream commit `5df7c04`. Distributed under the [MIT License](LICENSE).
