#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject stale iPhone bridges in both the upstream release and the packaged APK."""

import sys
import zipfile


def check(apk):
    bundle = "assets/gpu/reims-graphics.bundle/"
    with zipfile.ZipFile(apk) as archive:
        versions = [name for name in archive.namelist() if name.startswith(bundle + "wire-version-")]
        if versions != [bundle + "wire-version-3"]:
            raise SystemExit(f"{apk}: unsupported Metal protocol {versions}")
        for path, markers in (
            (bundle + "reims-graphics", [b"setViewportTransformEnabled:"]),
            ("assets/camera/ISP.mediacapture", [b"VideoOutputsEnabled", b"VideoOutputHandlers",
                                                b"VTRegisterVideoEncoderWithInfo"]),
            ("assets/daemons/idroid-dns", [b"net.idroid.dns4", b"net.idroid.resolve4"]),
        ):
            data = archive.read(path)
            for marker in markers:
                if marker + b"\0" not in data:
                    raise SystemExit(f"{apk}: {path} lacks {marker.decode()}")


if __name__ == "__main__":
    check(sys.argv[1])
