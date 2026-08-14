#!/usr/bin/env python3
"""Pack the shipped .m4v cutscenes into a decoder-free format.

The originals are H.264 + AAC. The runtime has no video decoder, so frames are
decoded offline to RGB565 (uploaded straight to a GL texture) and the audio to
the same PCM16 format the rest of the game uses.

  pack_video.py <app dir> <out.vpak> [width] [fps]
"""
import os
import struct
import subprocess
import sys
import tempfile

MAGIC = b"RRVD"
VERSION = 1
NAME_LEN = 64
RATE = 22050
VIDEOS = ["shadysplash", "end"]


def name_bytes(s):
    b = s.encode("utf-8")[:NAME_LEN - 1]
    return b + b"\0" * (NAME_LEN - len(b))


def probe(path):
    out = subprocess.run(
        ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
         "stream=width,height", "-of", "csv=p=0", path],
        capture_output=True, text=True, check=True).stdout.strip()
    w, h = (int(v) for v in out.split(",")[:2])
    return w, h


def decode_video(path, width, fps):
    src_w, src_h = probe(path)
    height = int(round(width * src_h / src_w / 2)) * 2
    with tempfile.NamedTemporaryFile(suffix=".raw", delete=False) as tmp:
        out = tmp.name
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", path,
                    "-vf", f"fps={fps},scale={width}:{height}",
                    "-pix_fmt", "rgb565le", "-f", "rawvideo", out], check=True)
    data = open(out, "rb").read()
    os.unlink(out)
    frame_bytes = width * height * 2
    return width, height, data[:len(data) // frame_bytes * frame_bytes], frame_bytes


def decode_audio(path):
    with tempfile.NamedTemporaryFile(suffix=".raw", delete=False) as tmp:
        out = tmp.name
    try:
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", path, "-f", "s16le",
                        "-acodec", "pcm_s16le", "-ac", "1", "-ar", str(RATE), out],
                       check=True)
        data = open(out, "rb").read()
    except subprocess.CalledProcessError:
        data = b""
    os.unlink(out)
    return data


def main(app_dir, out_path, width=384, fps=12):
    width, fps = int(width), int(fps)
    entries = []
    for name in VIDEOS:
        path = os.path.join(app_dir, f"{name}.m4v")
        if not os.path.exists(path):
            continue
        w, h, frames, fb = decode_video(path, width, fps)
        audio = decode_audio(path)
        entries.append((name, w, h, fps, len(frames) // fb, frames, audio))

    with open(out_path, "wb") as f:
        f.write(MAGIC)
        f.write(struct.pack("<I", VERSION))
        f.write(struct.pack("<II", RATE, len(entries)))
        for name, w, h, fps_, count, frames, audio in entries:
            f.write(name_bytes(name))
            f.write(struct.pack("<4I", w, h, fps_, count))
            f.write(struct.pack("<I", len(frames)))
            f.write(frames)
            f.write(struct.pack("<I", len(audio) // 2))
            f.write(audio)

    print(f"{out_path}: {os.path.getsize(out_path)/1e6:.1f} MB")
    for name, w, h, fps_, count, frames, audio in entries:
        print(f"  {name:14} {w}x{h} @ {fps_} fps, {count} frames "
              f"({count/fps_:.1f}s), audio {len(audio)/2/RATE:.1f}s")


if __name__ == "__main__":
    main(*sys.argv[1:5])
