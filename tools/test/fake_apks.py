#!/usr/bin/env python3
"""Make small stand-in APKs and bundles for testing setup's input handling (host/tests/setup_inputs.sh).

They hold made-up bytes, plus a minimal compiled AndroidManifest.xml naming a package and version. Nothing comes
from the game. Setup finds the right parts in them, then stops at the signature check, as it should.

usage: fake_apks.py OUT_DIR
"""
import os
import struct
import sys
import zipfile

GAME = "com.ea.game.simpsons4_row"


def string_pool(strings):
    """A UTF-8 ResStringPool chunk (short ASCII strings only)."""
    data, offsets = b"", []
    for s in strings:
        b = s.encode()
        offsets.append(len(data))
        data += bytes([len(s), len(b)]) + b + b"\0"
    while len(data) % 4:
        data += b"\0"
    start = 28 + 4 * len(strings)
    head = struct.pack("<HHIIIIII", 0x0001, 28, start + len(data), len(strings), 0, 0x100, start, 0)
    return head + b"".join(struct.pack("<I", o) for o in offsets) + data


def manifest(package, version):
    """A compiled <manifest package=... versionName=...> with nothing inside."""
    pool = string_pool(["manifest", "package", "versionName", package, version])
    ext = struct.pack("<IIHHHHHH", 0xFFFFFFFF, 0, 20, 20, 2, 0, 0, 0)
    attrs = b"".join(struct.pack("<IIIHBBI", 0xFFFFFFFF, n, v, 8, 0, 0x03, v) for n, v in ((1, 3), (2, 4)))
    start = struct.pack("<HHIII", 0x0102, 16, 16 + len(ext) + len(attrs), 1, 0xFFFFFFFF) + ext + attrs
    end = struct.pack("<HHIIIII", 0x0103, 16, 24, 1, 0xFFFFFFFF, 0xFFFFFFFF, 0)
    body = pool + start + end
    return struct.pack("<HHI", 0x0003, 8, 8 + len(body)) + body


def write_zip(path, files):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in files.items():
            z.writestr(name, data)


def base(package=GAME, version="4.69.5", libs=None):
    files = {"AndroidManifest.xml": manifest(package, version), "resources.arsc": b"stand-in table",
             "classes.dex": b"stand-in code", "assets/readme.txt": b"stand-in asset"}
    files.update(libs or {})
    return files


def engine_libs(abi):
    return {f"lib/{abi}/libscorpio.so": b"stand-in engine", f"lib/{abi}/libother.so": b"stand-in library"}


def split(abi):
    return {"AndroidManifest.xml": manifest(GAME, "4.69.5"), **engine_libs(abi)}


def as_bytes(files):
    import io
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in files.items():
            z.writestr(name, data)
    return buf.getvalue()


def main(out):
    os.makedirs(out, exist_ok=True)
    j = lambda *p: os.path.join(out, *p)
    os.makedirs(j("split"), exist_ok=True)
    write_zip(j("split", "base.apk"), base())
    write_zip(j("split", "split_config.arm64_v8a.apk"), split("arm64-v8a"))
    write_zip(j("split", "split_config.xxhdpi.apk"), {"AndroidManifest.xml": manifest(GAME, "4.69.5"), "res/x.png": b"x"})
    write_zip(j("universal.apk"), base(libs=engine_libs("arm64-v8a")))
    write_zip(j("old-version.apk"), base(version="4.60.0", libs=engine_libs("arm64-v8a")))
    write_zip(j("other-app.apk"), base(package="com.example.other", libs=engine_libs("arm64-v8a")))
    write_zip(j("game.apks"), {"toc.pb": b"stand-in", "splits/base-master.apk": as_bytes(base()),
                               "splits/base-arm64_v8a.apk": as_bytes(split("arm64-v8a"))})
    write_zip(j("game.xapk"), {"manifest.json": b"{}", "icon.png": b"x", GAME + ".apk": as_bytes(base()),
                               "config.arm64_v8a.apk": as_bytes(split("arm64-v8a"))})
    os.makedirs(j("armv7"), exist_ok=True)
    write_zip(j("armv7", "base.apk"), base())
    write_zip(j("armv7", "split_config.armeabi_v7a.apk"), split("armeabi-v7a"))
    os.makedirs(j("two-bases"), exist_ok=True)
    write_zip(j("two-bases", "a.apk"), base(libs=engine_libs("arm64-v8a")))
    write_zip(j("two-bases", "b.apk"), base())
    write_zip(j("no-manifest.zip"), {"hello.txt": b"just a zip"})
    with open(j("not-a-zip.apk"), "wb") as f:
        f.write(b"this is not a zip file\n" * 10)
    os.makedirs(j("empty-folder"), exist_ok=True)


if __name__ == "__main__":
    main(sys.argv[1])
