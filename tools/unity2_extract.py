#!/usr/bin/env python3
"""
Extractor for Unity iPhone 1.0.2 (serialized file format v6) player data.

These files predate every public tool: they carry no type trees and no version
string, so UnityPy/AssetRipper can parse the object table but not object bodies.
The layouts below were recovered from the shipped armv6 binary's serialization
field-name tables and validated against the data.

Usage: unity2_extract.py <Data dir> <out dir>
"""
import glob
import json
import os
import struct
import sys

import UnityPy
from PIL import Image

# ---------------------------------------------------------------- primitives


class R:
    """Little-endian reader with Unity's 4-byte alignment rules."""

    def __init__(self, d, off=0):
        self.d = d
        self.o = off

    def i(self):
        v = struct.unpack_from("<i", self.d, self.o)[0]
        self.o += 4
        return v

    def u(self):
        v = struct.unpack_from("<I", self.d, self.o)[0]
        self.o += 4
        return v

    def f(self):
        v = struct.unpack_from("<f", self.d, self.o)[0]
        self.o += 4
        return v

    def b(self):
        v = self.d[self.o]
        self.o += 1
        return v

    def align(self):
        self.o = (self.o + 3) & ~3

    def s(self):
        n = self.u()
        v = self.d[self.o : self.o + n]
        self.o += n
        self.align()
        return v.decode("utf-8", "replace")

    def floats(self, n):
        v = list(struct.unpack_from(f"<{n}f", self.d, self.o))
        self.o += n * 4
        return v

    def raw(self, n):
        v = self.d[self.o : self.o + n]
        self.o += n
        return v

    def pptr(self):
        return (self.i(), self.i())

    def left(self):
        return len(self.d) - self.o


# ---------------------------------------------------------------- textures

TEX_FMT = {
    1: "Alpha8", 2: "ARGB4444", 3: "RGB24", 4: "RGBA32", 5: "ARGB32",
    7: "RGB565", 10: "DXT1", 12: "DXT5",
    30: "PVRTC_RGB2", 31: "PVRTC_RGBA2", 32: "PVRTC_RGB4", 33: "PVRTC_RGBA4",
}


def read_texture(d):
    r = R(d)
    t = {
        "name": r.s(), "width": r.i(), "height": r.i(),
        "complete_image_size": r.i(),
    }
    fmt = r.i()
    t["format"] = TEX_FMT.get(fmt, f"Unknown({fmt})")
    t["format_id"] = fmt
    t["mip_map"] = bool(r.b())
    t["is_readable"] = bool(r.b())
    t["read_allowed"] = bool(r.b())
    r.align()
    t["image_count"] = r.i()
    t["dimension"] = r.i()
    t["filter_mode"] = r.i()
    t["aniso"] = r.i()
    t["mip_bias"] = r.f()
    t["wrap_mode"] = r.i()
    size = r.i()
    t["data"] = r.raw(size)
    t["data_size"] = size
    return t


def decode_texture(t):
    w, h, f, data = t["width"], t["height"], t["format_id"], t["data"]
    if f == 2:  # ARGB4444
        img = Image.new("RGBA", (w, h))
        px = img.load()
        for i in range(w * h):
            v = struct.unpack_from("<H", data, i * 2)[0]
            a = (v >> 12) & 0xF
            rr = (v >> 8) & 0xF
            g = (v >> 4) & 0xF
            bb = v & 0xF
            px[i % w, i // w] = (rr * 17, g * 17, bb * 17, a * 17)
        return img
    if f == 7:  # RGB565
        return Image.frombytes("RGB", (w, h), data, "raw", "BGR;16")
    if f == 3:
        return Image.frombytes("RGB", (w, h), data[: w * h * 3])
    if f in (4, 5):  # RGBA32 / ARGB32
        img = Image.frombytes("RGBA", (w, h), data[: w * h * 4])
        if f == 5:
            a, rr, g, bb = img.split()
            img = Image.merge("RGBA", (rr, g, bb, a))
        return img
    if f == 1:
        return Image.frombytes("L", (w, h), data[: w * h])
    if f in (30, 31, 32, 33):
        import texture2ddecoder
        two_bit = f in (30, 31)
        dec = texture2ddecoder.decode_pvrtc(data, w, h, two_bit)
        return Image.frombytes("RGBA", (w, h), dec, "raw", "BGRA")
    if f in (10, 12):
        import texture2ddecoder
        dec = (texture2ddecoder.decode_bc1 if f == 10 else texture2ddecoder.decode_bc3)(data, w, h)
        return Image.frombytes("RGBA", (w, h), dec, "raw", "BGRA")
    return None


# ---------------------------------------------------------------- other types


def read_textasset(d):
    r = R(d)
    return {"name": r.s(), "text": r.s()}


def read_shader(d):
    r = R(d)
    return {"name": r.s(), "source": r.s()}


def read_monoscript(d):
    r = R(d)
    return {"name": r.s(), "namespace": r.s(), "class": r.s()}


AAC_FOURCC = b"\x20\x63\x61\x61"  # 'aac ' stored little-endian
ADTS_FREQ = [96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000,
             12000, 11025, 8000, 7350]


def wav_header(nbytes, freq, channels, bits=16):
    return (b"RIFF" + struct.pack("<I", 36 + nbytes) + b"WAVEfmt "
            + struct.pack("<IHHIIHH", 16, 1, channels, freq,
                          freq * channels * bits // 8, channels * bits // 8, bits)
            + b"data" + struct.pack("<I", nbytes))


def adts_frame(payload, freq_idx, channels, profile):
    n = len(payload) + 7
    return bytes([
        0xFF, 0xF1,
        ((profile & 3) << 6) | ((freq_idx & 0xF) << 2) | ((channels >> 2) & 1),
        ((channels & 3) << 6) | ((n >> 11) & 3),
        (n >> 3) & 0xFF,
        ((n & 7) << 5) | 0x1F,
        0xFC]) + payload


def read_audioclip(d):
    """AudioClip: header, then either trailing raw PCM (m_Format 4) or a
    CoreAudio AAC stream described by an ASBD + esds + packet table (5)."""
    r = R(d)
    a = {"name": r.s(), "format": r.i(), "length": r.f(), "frequency": r.i(),
         "size": r.i()}
    i = d.find(AAC_FOURCC)

    if a["format"] != 5 or i < 0:
        # PCM16 payload is end-anchored; channels fall out of the clip length
        pcm = d[len(d) - a["size"]:]
        ch = max(1, round(a["size"] / max(a["length"] * a["frequency"] * 2, 1)))
        a.update({"ext": "wav", "channels": ch,
                  "data": wav_header(len(pcm), a["frequency"], ch) + pcm})
        return a

    sample_rate = struct.unpack_from("<d", d, i - 8)[0]
    _flags, _bpp, frames_pp, _bpf, channels, _bits, _res = struct.unpack_from(
        "<7I", d, i + 4)
    p = i + 32
    esds_len = struct.unpack_from("<I", d, p)[0]
    esds = d[p + 4:p + 4 + esds_len]

    # AudioSpecificConfig lives in the esds DecoderSpecificInfo (tag 0x05)
    j = esds.find(b"\x05\x80\x80\x80")
    asc = esds[j + 5:j + 5 + esds[j + 4]]
    object_type = (asc[0] >> 3) & 0x1F
    freq_idx = ((asc[0] & 7) << 1) | (asc[1] >> 7)
    asc_channels = (asc[1] >> 3) & 0xF

    # packet table: 16-byte records of (size, cumulative_end, 0, 0)
    tbl = -1
    scan = (p + 4 + esds_len + 3) & ~3
    for cand in range(scan, min(scan + 400, len(d) - 64), 4):
        prev = 0
        ok = True
        for k in range(8):
            sz, end, z1, z2 = struct.unpack_from("<4I", d, cand + 16 * k)
            if not (0 < sz < 8192 and end == prev + sz and z1 == 0 and z2 == 0):
                ok = False
                break
            prev = end
        if ok:
            tbl = cand
            break
    if tbl < 0:
        raise ValueError("AAC packet table not found")

    sizes, prev, k = [], 0, 0
    while tbl + 16 * k + 16 <= len(d):
        sz, end, z1, z2 = struct.unpack_from("<4I", d, tbl + 16 * k)
        if not (0 < sz < 8192 and end == prev + sz and z1 == 0 and z2 == 0):
            break
        sizes.append(sz)
        prev = end
        k += 1

    start = tbl + 16 * len(sizes) + 12  # 12-byte gap before the payload
    out, off = bytearray(), start
    for sz in sizes:
        out += adts_frame(d[off:off + sz], freq_idx, asc_channels or channels,
                          max(object_type - 1, 0))
        off += sz
    a.update({"ext": "aac", "data": bytes(out), "channels": asc_channels,
              "packets": len(sizes), "sample_rate": sample_rate,
              "frames_per_packet": frames_pp,
              "codec": {2: "AAC-LC"}.get(object_type, f"objtype{object_type}"),
              "trailing_bytes": len(d) - off})
    return a


def read_gameobject(d):
    r = R(d)
    n = r.i()
    comps = []
    for _ in range(n):
        cls = r.i()
        comps.append({"class_id": cls, "pptr": r.pptr()})
    g = {"components": comps, "layer": r.i(), "name": r.s()}
    if r.left() >= 4:
        g["tag"] = struct.unpack_from("<H", d, r.o)[0]
    g["active"] = bool(d[-1])
    return g


def read_transform(d):
    r = R(d)
    t = {"game_object": r.pptr(),
         "rotation": [r.f() for _ in range(4)],
         "position": [r.f() for _ in range(3)],
         "scale": [r.f() for _ in range(3)]}
    n = r.i()
    t["children"] = [r.pptr() for _ in range(n)]
    t["father"] = r.pptr() if r.left() >= 8 else (0, 0)
    return t


def read_monobehaviour(d):
    r = R(d)
    m = {"game_object": r.pptr(), "enabled": r.i(), "script": r.pptr()}
    m["name"] = r.s()
    m["payload"] = d[r.o:]
    return m


# ---------------------------------------------------------------- driver

def read_rendersettings(d):
    """m_Fog, m_FogColor, m_FogDensity, m_AmbientLight, ... (derived from the
    binary's field table and confirmed against the data)."""
    r = R(d)
    out = {"fog": r.i(), "fog_color": r.floats(4), "fog_density": r.f()}
    out["raw_ambient"] = r.floats(4)
    return out


def read_light(d):
    r = R(d)
    li = {"game_object": r.pptr(), "enabled": r.i(), "type": r.i(),
          "color": r.floats(4), "attenuate": r.i(), "intensity": r.f(),
          "range": r.f(), "spot_angle": r.f()}
    return {"light": li}


def read_animationclip(d):
    return {"name": R(d).s()}


def read_material(d):
    r = R(d)
    return {"name": r.s(), "shader": r.pptr()}


READERS = {
    "RenderSettings": read_rendersettings, "Light": read_light,
    "AnimationClip": read_animationclip, "Material": read_material,
    "Texture2D": read_texture, "TextAsset": read_textasset,
    "Shader": read_shader, "MonoScript": read_monoscript,
    "AudioClip": read_audioclip, "GameObject": read_gameobject,
    "Transform": read_transform, "MonoBehaviour": read_monobehaviour,
}


def main(data_dir, out_dir):
    os.makedirs(out_dir, exist_ok=True)
    index = {}
    stats = {"ok": 0, "fail": 0}
    used = set()

    for path in sorted(glob.glob(os.path.join(data_dir, "*"))):
        if os.path.isdir(path) or path.endswith((".dll", ".config")):
            continue
        base = os.path.basename(path)
        env = UnityPy.load(path)
        file_index = []
        for o in env.objects:
            tname = o.type.name
            fn = READERS.get(tname)
            entry = {"path_id": o.path_id, "type": tname}
            if not fn:
                file_index.append(entry)
                continue
            try:
                obj = fn(o.get_raw_data())
                stats["ok"] += 1
            except Exception as e:
                entry["error"] = f"{type(e).__name__}: {e}"
                stats["fail"] += 1
                file_index.append(entry)
                continue

            name = obj.get("name") or f"{tname}_{o.path_id}"
            safe = "".join(c if c.isalnum() or c in "-_. " else "_" for c in name)[:80]
            entry["name"] = name
            # names are not unique across files (two distinct "crack" textures)
            key = (tname, safe)
            if key in used:
                safe = f"{safe}_{o.path_id}"
            used.add(key)

            if tname == "Texture2D":
                entry.update({k: obj[k] for k in ("width", "height", "format", "mip_map")})
                d = os.path.join(out_dir, "Textures")
                os.makedirs(d, exist_ok=True)
                try:
                    img = decode_texture(obj)
                    if img:
                        img.transpose(Image.FLIP_TOP_BOTTOM).save(
                            os.path.join(d, f"{safe}.png"))
                        entry["exported"] = f"Textures/{safe}.png"
                    else:
                        entry["error"] = "no decoder for " + obj["format"]
                except Exception as e:
                    entry["error"] = f"decode: {type(e).__name__}: {e}"
                    with open(os.path.join(d, f"{safe}.raw"), "wb") as fh:
                        fh.write(obj["data"])
            elif tname == "TextAsset":
                d = os.path.join(out_dir, "TextAssets")
                os.makedirs(d, exist_ok=True)
                with open(os.path.join(d, f"{safe}.txt"), "w") as fh:
                    fh.write(obj["text"])
                entry["exported"] = f"TextAssets/{safe}.txt"
            elif tname == "Shader":
                d = os.path.join(out_dir, "Shaders")
                os.makedirs(d, exist_ok=True)
                with open(os.path.join(d, f"{safe}.shader"), "w") as fh:
                    fh.write(obj["source"])
                entry["exported"] = f"Shaders/{safe}.shader"
            elif tname == "AudioClip":
                d = os.path.join(out_dir, "Audio")
                os.makedirs(d, exist_ok=True)
                ext = obj["ext"]
                with open(os.path.join(d, f"{safe}.{ext}"), "wb") as fh:
                    fh.write(obj["data"])
                entry.update({"frequency": obj["frequency"], "container": ext,
                              "bytes": len(obj["data"])})
                entry["exported"] = f"Audio/{safe}.{ext}"
            elif tname == "MonoScript":
                entry["class"] = obj["class"]
            elif tname == "GameObject":
                entry.update({"layer": obj["layer"], "active": obj["active"],
                              "components": obj["components"]})
            elif tname == "Transform":
                entry.update({"game_object": obj["game_object"],
                              "position": obj["position"],
                              "rotation": obj["rotation"],
                              "scale": obj["scale"],
                              "children": obj["children"],
                              "father": obj["father"]})
            elif tname == "RenderSettings":
                entry["raw_ambient"] = obj["raw_ambient"]
            elif tname == "Light":
                entry["light"] = obj["light"]
            elif tname == "MonoBehaviour":
                entry.update({"game_object": obj["game_object"],
                              "script": obj["script"],
                              "payload_bytes": len(obj["payload"])})
            file_index.append(entry)
        index[base] = file_index
        print(f"{base:28} {len(file_index):4} objects")

    with open(os.path.join(out_dir, "index.json"), "w") as fh:
        json.dump(index, fh, indent=1)
    print(f"\nparsed ok={stats['ok']} fail={stats['fail']}")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
