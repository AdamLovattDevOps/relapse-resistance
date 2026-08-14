#!/usr/bin/env python3
"""Parse Unity iPhone 1.0.2 AnimationClip objects.

Layout (field order from the binary's serialization string table):
  m_Name
  m_RotationCurves : [ AnimationCurve<Quaternionf>, path ]
  m_PositionCurves : [ AnimationCurve<Vector3f>,    path ]
  m_ScaleCurves    : [ AnimationCurve<Vector3f>,    path ]
  m_FloatCurves    : [ AnimationCurve<float>, attribute, path, classID, script ]
  m_SampleRate, m_WrapMode

AnimationCurve<T> = { Keyframe<T>[] m_Curve; int m_PreInfinity; int m_PostInfinity }
Keyframe<T>       = { float time; T value; T inSlope; T outSlope }

The parse is required to consume each object exactly, which is what validates
the layout: 38 clips, none of them the same size, all landing on zero slack.
"""
import glob
import json
import os
import struct
import sys

import UnityPy


class Reader:
    def __init__(self, d):
        self.d = d
        self.o = 0

    def u32(self):
        v = struct.unpack_from("<I", self.d, self.o)[0]
        self.o += 4
        return v

    def i32(self):
        v = struct.unpack_from("<i", self.d, self.o)[0]
        self.o += 4
        return v

    def f32(self):
        v = struct.unpack_from("<f", self.d, self.o)[0]
        self.o += 4
        return v

    def floats(self, n):
        v = list(struct.unpack_from(f"<{n}f", self.d, self.o))
        self.o += n * 4
        return v

    def string(self):
        n = self.u32()
        v = self.d[self.o:self.o + n].decode("utf-8", "replace")
        self.o += n
        self.o = (self.o + 3) & ~3
        return v

    def left(self):
        return len(self.d) - self.o


def read_curve(r, width):
    """AnimationCurve<T> where T is `width` floats."""
    keys = []
    for _ in range(r.u32()):
        f = r.floats(1 + width * 3)
        keys.append({"time": f[0],
                     "value": f[1:1 + width],
                     "in": f[1 + width:1 + width * 2],
                     "out": f[1 + width * 2:1 + width * 3]})
    return {"keys": keys, "pre_infinity": r.i32(), "post_infinity": r.i32()}


def parse_clip(d):
    r = Reader(d)
    clip = {"name": r.string()}

    rot = []
    for _ in range(r.u32()):
        c = read_curve(r, 4)
        c["path"] = r.string()
        rot.append(c)
    pos = []
    for _ in range(r.u32()):
        c = read_curve(r, 3)
        c["path"] = r.string()
        pos.append(c)
    scale = []
    for _ in range(r.u32()):
        c = read_curve(r, 3)
        c["path"] = r.string()
        scale.append(c)
    flt = []
    for _ in range(r.u32()):
        c = read_curve(r, 1)
        c["attribute"] = r.string()
        c["path"] = r.string()
        c["class_id"] = r.i32()
        c["script"] = (r.i32(), r.i32())
        flt.append(c)

    clip.update({"rotation_curves": rot, "position_curves": pos,
                 "scale_curves": scale, "float_curves": flt,
                 "sample_rate": r.f32(), "wrap_mode": r.i32(),
                 "slack": r.left()})
    return clip


def main(data_dir, out_dir):
    os.makedirs(out_dir, exist_ok=True)
    summary = []
    for path in sorted(glob.glob(os.path.join(data_dir, "*"))):
        if os.path.isdir(path) or path.endswith((".dll", ".config")):
            continue
        env = UnityPy.load(path)
        for obj in env.objects:
            if obj.type.name != "AnimationClip":
                continue
            d = obj.get_raw_data()
            try:
                clip = parse_clip(d)
            except Exception as e:
                summary.append({"path_id": obj.path_id,
                                "error": f"{type(e).__name__}: {e}"})
                continue

            dur = max([k["time"] for c in clip["rotation_curves"]
                       + clip["position_curves"] + clip["scale_curves"]
                       for k in c["keys"]] or [0.0])
            nkeys = sum(len(c["keys"]) for c in clip["rotation_curves"]
                        + clip["position_curves"] + clip["scale_curves"]
                        + clip["float_curves"])
            safe = "".join(ch if ch.isalnum() or ch in "-_." else "_"
                           for ch in clip["name"])[:70]
            with open(os.path.join(out_dir, f"{safe}.json"), "w") as fh:
                json.dump(clip, fh)
            summary.append({"name": clip["name"], "bones": len(clip["rotation_curves"]),
                            "pos": len(clip["position_curves"]),
                            "scale": len(clip["scale_curves"]),
                            "float": len(clip["float_curves"]),
                            "keys": nkeys, "duration": round(dur, 3),
                            "sample_rate": clip["sample_rate"],
                            "wrap_mode": clip["wrap_mode"],
                            "slack": clip["slack"]})

    with open(os.path.join(out_dir, "clips.json"), "w") as fh:
        json.dump(summary, fh, indent=1)

    good = [s for s in summary if s.get("slack") == 0]
    print(f"clips: {len(good)}/{len(summary)} parsed with zero slack")
    print(f"{'name':24} {'bones':>5} {'pos':>4} {'scl':>4} {'flt':>4} "
          f"{'keys':>6} {'dur':>7} {'rate':>6} {'slack':>5}")
    for s in summary:
        if "error" in s:
            print(f"  ERROR path_id={s['path_id']}: {s['error']}")
            continue
        print(f"{s['name'][:24]:24} {s['bones']:5} {s['pos']:4} {s['scale']:4} "
              f"{s['float']:4} {s['keys']:6} {s['duration']:7.3f} "
              f"{s['sample_rate']:6.0f} {s['slack']:5}")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
