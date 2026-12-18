#!/usr/bin/env python3
#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# surface_packages.py - Desktop package management
#
# Lists, installs and removes application packages on a running TikuSurface
# desktop.
#
# SPDX-License-Identifier: Apache-2.0

"""List, install and remove application packages on a running TikuSurface desktop."""
import argparse
import hashlib
from pathlib import Path
import secrets
import struct
import time

CHANNEL = 0xf7
ESCAPES = {0xc0: 0xdc, 0xdb: 0xdd, 0: 0xde}
UNESCAPE = {v: k for k, v in ESCAPES.items()}


class PackageError(RuntimeError):
    def __init__(self, op, status):
        super().__init__(f"package command {op} returned {status}")
        self.status = status


class Installer:
    def __init__(self, wire):
        self.wire = wire

    def request(self, op, body=b""):
        token = op.encode() + secrets.token_bytes(4)
        frame = bytearray([0xc0, CHANNEL])
        for byte in token + body:
            if byte in (0xc0, 0xdb):
                frame.extend((0xdb, ESCAPES[byte]))
            else:
                frame.append(byte)
        frame.append(0xc0)
        self.wire.write(frame)
        until = time.monotonic() + 20
        reply = bytearray()
        inside = escaped = False
        while time.monotonic() < until:
            chunk = self.wire.read(self.wire.in_waiting or 1)
            for byte in chunk:
                if byte == 0xc0:
                    if inside and len(reply) >= 7 and reply[:6] == bytes([CHANNEL]) + token:
                        status = struct.unpack("b", reply[6:7])[0]
                        if status:
                            raise PackageError(op, status)
                        return bytes(reply[7:])
                    reply.clear()
                    inside, escaped = True, False
                elif inside and escaped:
                    if byte in UNESCAPE:
                        reply.append(UNESCAPE[byte])
                    else:
                        inside = False
                    escaped = False
                elif inside and byte == 0xdb:
                    escaped = True
                elif inside and len(reply) < 128:
                    reply.append(byte)
                else:
                    inside = False
        raise TimeoutError(f"no reply to package command {op}")

    def install(self, data):
        magic, length, elf = struct.unpack_from("<8sII", data)
        if magic != b"TSAPP001" or not 0 < length <= 4096 or len(data) < 16 + length + elf:
            raise ValueError("invalid package envelope")
        manifest = data[16:16+length].decode().splitlines()
        ids = [line[3:] for line in manifest if line.startswith("id=")]
        if len(ids) != 1:
            raise ValueError("expected one manifest ID")
        self.request("B", struct.pack("<I", len(data)) + ids[0].encode())
        try:
            for offset in range(0, len(data), 512):
                self.request("D", struct.pack("<I", offset) + data[offset:offset+512])
            self.request("C", hashlib.sha256(data).digest())
        except (Exception, KeyboardInterrupt):
            try:
                self.request("A")
            except (OSError, TimeoutError, PackageError):
                pass
            raise
        return ids[0]

    def entries(self):
        index = 0
        while True:
            try:
                yield self.request("L", struct.pack("<I", index)).decode()
            except PackageError as error:
                if error.status == -6:
                    return
                raise
            index += 1


def main():
    import serial
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    actions = parser.add_subparsers(dest="op", required=True)
    actions.add_parser("list")
    actions.add_parser("abort", help="release an interrupted host upload")
    actions.add_parser("install").add_argument("package", type=Path)
    actions.add_parser("remove").add_argument("id")
    args = parser.parse_args()
    wire = serial.Serial(port=None, baudrate=115200, timeout=.1, exclusive=True)
    wire.port = args.port
    wire.dtr = wire.rts = False
    with wire:
        client = Installer(wire)
        if args.op == "list":
            for item in client.entries():
                print(item)
        elif args.op == "install":
            print(client.install(args.package.read_bytes()))
        elif args.op == "remove":
            client.request("R", args.id.encode())
        else:
            client.request("A")


if __name__ == "__main__":
    main()
