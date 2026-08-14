#!/usr/bin/env python3
"""Pack the shared game assets: sprite atlases (HUD + enemies) and audio.

Sprite rectangles come from the TextAssets the original shipped alongside each
atlas texture ("name x y w h", top-left origin). UVs are precomputed here so the
runtime never has to know the atlas dimensions.

Audio is decoded offline to 22.05 kHz mono PCM16 so the runtime needs no codec.

  pack_game.py <assets dir> <out.gpak>
"""
import os
import re
import struct
import subprocess
import sys
import tempfile

from PIL import Image

MAGIC = b"RRGP"
VERSION = 1
NAME_LEN = 64
RATE = 22050

ATLASES = ["HudAtlas", "MalePatientAtlas", "MaleOrderlyAtlas", "FemaleDoctorAtlas",
           "LoadAndExtrasAtlas", "MenuAtlas"]

SOUNDS = ["punch1", "punch2", "punch3", "hit-miss", "9mm-single", "m16-single",
          "em-walk-left-step", "em-walk-right-step", "walk-left-step",
          "walk-right-step", "jump", "scream-male", "scream-female",
          "death-male", "death-female", "small-gun-holster",
          "large-gun-holster", "select1", "menu-music-loop", "level1",
          "level2", "level3", "ambience"]


def name_bytes(s):
    b = s.encode("utf-8")[:NAME_LEN - 1]
    return b + b"\0" * (NAME_LEN - len(b))


def peak_normalise(pcm, headroom_db=-1.0):
    """Scale a clip so its peak sits just under full scale.

    Several of the shipped clips are mastered very quietly - level1's music
    opens at -22 dBFS - which is inaudible once mixed at partial volume."""
    import array
    samples = array.array("h")
    samples.frombytes(pcm)
    peak = max((abs(x) for x in samples), default=0)
    if peak == 0:
        return pcm, 1.0
    target = 32767 * (10 ** (headroom_db / 20.0))
    gain = target / peak
    if gain <= 1.01:
        return pcm, 1.0
    for i, v in enumerate(samples):
        scaled = int(v * gain)
        samples[i] = 32767 if scaled > 32767 else (-32768 if scaled < -32768 else scaled)
    return samples.tobytes(), gain


def decode_audio(path):
    """-> raw PCM16 mono at RATE, via ffmpeg."""
    with tempfile.NamedTemporaryFile(suffix=".raw", delete=False) as tmp:
        out = tmp.name
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", path, "-f", "s16le",
                    "-acodec", "pcm_s16le", "-ac", "1", "-ar", str(RATE), out],
                   check=True)
    with open(out, "rb") as fh:
        data = fh.read()
    os.unlink(out)
    return data


def main(assets_dir, out_path):
    atlases = []
    for name in ATLASES:
        png = os.path.join(assets_dir, "Textures", f"{name}.png")
        txt = os.path.join(assets_dir, "TextAssets", f"{name}.txt")
        if not (os.path.exists(png) and os.path.exists(txt)):
            continue
        img = Image.open(png).convert("RGBA")
        w, h = img.size
        rects = []
        for line in open(txt):
            p = line.split()
            if len(p) != 5:
                continue
            x, y, rw, rh = (int(v) for v in p[1:5])
            # the atlas tables are in Unity texture space: origin bottom-left,
            # matching the packed (bottom-up) texture, so v maps directly
            u0, u1 = x / w, (x + rw) / w
            v0, v1 = y / h, (y + rh) / h
            rects.append((p[0], u0, v0, u1, v1, rw, rh))
        flipped = img.transpose(Image.FLIP_TOP_BOTTOM)
        atlases.append((name, flipped, rects))

    sounds = []
    for name in SOUNDS:
        for ext in (".wav", ".aac"):
            p = os.path.join(assets_dir, "Audio", name + ext)
            if os.path.exists(p):
                try:
                    pcm, gain = peak_normalise(decode_audio(p))
                    sounds.append((name, pcm))
                    if gain > 1.01:
                        print(f"  {name:22} normalised +{20 * __import__('math').log10(gain):.1f} dB")
                except subprocess.CalledProcessError:
                    print(f"  ! failed to decode {name}")
                break

    with open(out_path, "wb") as f:
        f.write(MAGIC)
        f.write(struct.pack("<I", VERSION))
        f.write(struct.pack("<I", len(atlases)))
        for name, img, rects in atlases:
            f.write(name_bytes(name))
            f.write(struct.pack("<2I", img.width, img.height))
            f.write(img.tobytes())
            f.write(struct.pack("<I", len(rects)))
            for rname, u0, v0, u1, v1, rw, rh in rects:
                f.write(name_bytes(rname))
                f.write(struct.pack("<4f2I", u0, v0, u1, v1, rw, rh))
        f.write(struct.pack("<II", RATE, len(sounds)))
        for name, pcm in sounds:
            f.write(name_bytes(name))
            f.write(struct.pack("<I", len(pcm) // 2))
            f.write(pcm)

    print(f"{out_path}: {os.path.getsize(out_path)/1e6:.1f} MB")
    for name, img, rects in atlases:
        print(f"  atlas {name:22} {img.width}x{img.height}  {len(rects)} sprites")
    total = sum(len(p) for _, p in sounds) / 2 / RATE
    print(f"  sounds {len(sounds)} ({total:.1f}s of audio at {RATE} Hz mono)")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
