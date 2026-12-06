#!/usr/bin/env python3
import argparse
import pathlib
import re
import subprocess


def main():
    parser = argparse.ArgumentParser(description="Provision an OTA public key into the firmware source tree.")
    parser.add_argument("key", type=pathlib.Path, help="Local RSA-2048 private PEM key")
    args = parser.parse_args()

    public = subprocess.run(
        ["openssl", "pkey", "-in", str(args.key), "-pubout"],
        capture_output=True, check=True,
    ).stdout
    details = subprocess.run(
        ["openssl", "rsa", "-pubin", "-text", "-noout"],
        input=public, capture_output=True, check=True,
    ).stdout
    match = re.fullmatch(rb"-----BEGIN PUBLIC KEY-----\r?\n[A-Za-z0-9+/=\r\n]+-----END PUBLIC KEY-----\r?\n?", public)
    if not match or b"(2048 bit)" not in details:
        parser.error("Expected an RSA-2048 public key")
    header = pathlib.Path(__file__).resolve().parents[1] / "src" / "ota_public_key.h"
    with header.open("x", encoding="ascii", newline="\n") as file:
        file.write('#pragma once\n#include <Arduino.h>\nstatic const char ota_public_key[] PROGMEM = R"PEM(\n')
        file.write(public.decode("ascii").strip() + '\n)PEM";\n')
    print(f"Generated {header.name}")


if __name__ == "__main__":
    main()
