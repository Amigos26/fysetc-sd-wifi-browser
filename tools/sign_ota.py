#!/usr/bin/env python3
import argparse
import hashlib
import pathlib
import re
import struct
import subprocess


def main():
    parser = argparse.ArgumentParser(description="Sign a FYSETC SD-WiFi firmware image for browser OTA.")
    parser.add_argument("firmware", type=pathlib.Path)
    parser.add_argument("--key", required=True, type=pathlib.Path, help="RSA-2048 private PEM key")
    parser.add_argument("--output", required=True, type=pathlib.Path, help="New signed .bin file")
    args = parser.parse_args()

    if not 4096 < args.firmware.stat().st_size <= 2 * 1024 * 1024:
        parser.error("Unexpected ESP8285 image size")
    image = args.firmware.read_bytes()
    if image[0] != 0xE9 or image[2] != 2 or image[3] & 0xF0 != 0x30:
        parser.error("Expected a raw ESP8285 DIO image for a 2 MB flash chip")
    releases = set(re.findall(rb"FYSETC_OTA_RELEASE\[(\d+)\]", image))
    if len(releases) != 1:
        parser.error("The firmware must contain exactly one OTA release number")
    release = int(releases.pop())
    if not 0 < release <= 0xFFFFFFFF:
        parser.error("OTA release number is out of range")

    manifest = struct.pack("<8sII32s", b"FYSETC1\0", release, len(image), hashlib.sha256(image).digest())
    signature = subprocess.run(
        ["openssl", "dgst", "-sha256", "-sign", str(args.key)],
        input=manifest, capture_output=True, check=True,
    ).stdout
    if len(signature) != 256:
        parser.error("Signing requires an RSA-2048 key")
    with args.output.open("xb") as target:
        target.write(manifest)
        target.write(signature)
        target.write(image)
    print(f"Signed OTA release {release}: {args.output}")


if __name__ == "__main__":
    main()
