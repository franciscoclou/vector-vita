#!/usr/bin/env python3
"""Make the game data the Vita port reads, from your own Vector APK.

    python3 make_game_data.py <vector-1.2.0.apk> [-o <folder>]

Writes a folder called vector next to the APK (or to -o). Copy it to
ux0:data/ on the Vita, so Vector.s3e.raw ends up in ux0:data/vector/.
Needs Python 3, and ffmpeg for the videos (below). The APK can be an
unzipped folder too.

The game code is assets/Vector.s3e in the APK: an LZMA-alone stream (props
0x5D, 64 KiB dictionary, 8-byte size field) wrapping a Marmalade image whose
magic is "XE3U". The stream has no end marker and its last few bytes fail to
decode. A decoder that raises discards its buffered output, so the tail is fed
one byte at a time: that recovers all but the last byte, which belongs to the
trailing licence ("extra") section the loader never reads. The output is
zero-padded to the declared size. Decompressing here keeps an LZMA decoder out
of the Vita build.

Everything else in assets/ (the Derbh .dz archives, the MP3 music, the MP4
videos, Fonts/ and Graphics/) is copied as it is, at the same relative path:
Marmalade's rom:// is the APK's assets/ folder. The vg_*.png files are the ad
SDK's buttons, read only by its Java side, and are left out.

The two videos are re-encoded for the Vita's hardware decoder, which plays
H.264 only: Video/intro.mp4 is MPEG-4 Part 2 (Simple Profile), and
end_video.mp4 H.264 High at 1280x720. With ffmpeg on the PATH both become
H.264 Main, 960x540, AAC; without it they are copied as they are, and the
port skips the intro (the game goes straight on, as with no video at all).

Unlike Shadow Fight 2, Vector ships no app_android.icf: its app settings are
embedded in the image after Marmalade's own s3e.icf (docs/RE_NOTES.md).
"""
import argparse
import hashlib
import lzma
import os
import shutil
import subprocess
import struct
import sys
import zipfile

S3E = "assets/Vector.s3e"
S3E_SHA256 = "36ee13eb420cfa75c84bc8ff2dc1c2f271916a35d2f158664b1934aa98c10e18"
RAW = "Vector.s3e.raw"
SKIP_PREFIX = "vg_"


class Failure(Exception):
    pass


# --- the APK, zipped or unzipped --------------------------------------------

class Source:
    def __init__(self, path):
        self.zip = None
        self.dir = None
        if os.path.isdir(path):
            self.dir = path
        elif zipfile.is_zipfile(path):
            self.zip = zipfile.ZipFile(path)
        else:
            raise Failure("%s is not an APK." % path)

    def names(self):
        if self.zip:
            return [n for n in self.zip.namelist() if not n.endswith("/")]
        found = []
        for root, _, files in os.walk(self.dir):
            rel = os.path.relpath(root, self.dir).replace(os.sep, "/")
            found += [f if rel == "." else rel + "/" + f for f in files]
        return found

    def open(self, name):
        if self.zip:
            return self.zip.open(name)
        return open(os.path.join(self.dir, *name.split("/")), "rb")


def read_s3e(src):
    if S3E not in src.names():
        raise Failure("No %s in this file, so it isn't the Vector APK.\n"
                      "An .xapk or split APK won't work: the port needs the single "
                      "APK of version 1.2.0 for armeabi-v7a." % S3E)
    with src.open(S3E) as f:
        raw = f.read()
    if hashlib.sha256(raw).hexdigest() != S3E_SHA256:
        raise Failure("This APK holds a different build of the game. The port only "
                      "runs version 1.2.0 (versionCode 5000101), because it patches "
                      "fixed addresses in the game's code.")
    return raw


def unpack_s3e(raw):
    declared = struct.unpack("<Q", raw[5:13])[0]
    dec = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE)
    out = bytearray()
    i = 0
    try:
        while i < len(raw) and not dec.eof:
            n = 4096 if len(out) < declared - (1 << 20) else 1
            out += dec.decompress(raw[i:i + n])
            i += n
    except lzma.LZMAError:
        pass
    out += bytes(max(0, declared - len(out)))
    if out[:4] != b"XE3U":
        raise Failure("The game code did not unpack to an XE3U image.")
    return out


def write_game_files(src, raw, out):
    print("Unpacking the game code...")
    with open(os.path.join(out, RAW), "wb") as f:
        f.write(unpack_s3e(raw))

    print("Copying the game files...")
    count = 0
    for name in src.names():
        parts = name.split("/")
        if parts[0] != "assets" or ".." in parts or len(parts) < 2:
            continue
        if name == S3E or (len(parts) == 2 and parts[1].startswith(SKIP_PREFIX)):
            continue
        dst = os.path.join(out, *parts[1:])
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with src.open(name) as r, open(dst, "wb") as w:
            shutil.copyfileobj(r, w)
        count += 1
    if count == 0:
        raise Failure("The APK has no game files.")
    print("  %d files" % count)


VIDEOS = ("Video/intro.mp4", "Video/end_video.mp4")


def convert_videos(out):
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        print("ffmpeg not found: the videos stay as they are and the Vita skips the intro.")
        return
    print("Converting the videos for the Vita (ffmpeg)...")
    for rel in VIDEOS:
        path = os.path.join(out, *rel.split("/"))
        if not os.path.exists(path):
            continue
        tmp = path + ".vita.mp4"
        cmd = [ffmpeg, "-y", "-loglevel", "error", "-i", path,
               "-c:v", "libx264", "-profile:v", "main", "-level", "3.1", "-pix_fmt", "yuv420p",
               "-vf", "scale=960:540", "-preset", "medium", "-crf", "20",
               "-c:a", "aac", "-b:a", "128k", "-ar", "48000", "-ac", "2",
               "-movflags", "+faststart", tmp]
        if subprocess.run(cmd).returncode != 0 or not os.path.exists(tmp):
            print("  %s: conversion failed, left as it is" % rel)
            if os.path.exists(tmp):
                os.remove(tmp)
            continue
        os.replace(tmp, path)
        print("  %s" % rel)


def run(args):
    apk = args.apk
    if not apk:
        apk = input("Drag your Vector 1.2.0 APK here and press Enter: ")
        apk = apk.strip().strip("\"'")
    if not os.path.exists(apk):
        raise Failure("Can't find %s." % apk)
    out = args.out or os.path.join(os.path.dirname(os.path.abspath(apk)), "vector")

    src = Source(apk)
    raw = read_s3e(src)
    os.makedirs(out, exist_ok=True)
    write_game_files(src, raw, out)
    convert_videos(out)
    print("\nDone: %s" % out)
    print("Copy that folder to ux0:data/ on your Vita.")


def main():
    parser = argparse.ArgumentParser(
        description="Make the Vita port's game data from your own Vector APK.")
    parser.add_argument("apk", nargs="?", help="the 1.2.0 APK, or an unzipped copy")
    parser.add_argument("-o", "--out", help="output folder")
    status = 0
    try:
        run(parser.parse_args())
    except Failure as e:
        print("\nError: %s" % e, file=sys.stderr)
        status = 1
    except KeyboardInterrupt:
        status = 130
    # A window opened by double-clicking would close before this could be read.
    if os.name == "nt" and sys.stdin.isatty():
        input("\nPress Enter to close.")
    return status


if __name__ == "__main__":
    sys.exit(main())
