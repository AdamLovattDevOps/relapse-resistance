#!/usr/bin/env python3
"""Extract the render bindings a native port needs: which mesh and which
material each object draws with, which texture each material samples, and the
bone list that maps a skinned mesh's influence indices to transforms.

Layouts (field order from the binary's serialization string table):
  Renderer  : m_GameObject, m_Enabled, m_CastShadows, m_ReceiveShadows,
              m_LightmapIndex, m_Materials[], m_LightmapTilingOffset
  MeshFilter: m_GameObject, m_Mesh
  SkinnedMeshRenderer: Renderer, m_Quality, flags, staticBatchRoot,
              m_Mesh, m_Bones[]
  Material  : m_Name, m_Shader, m_TexEnvs{}, m_Floats{}, m_Colors{}
"""
import glob
import json
import os
import struct
import sys

import UnityPy


class Reader:
    def __init__(self, d):
        self.d, self.o = d, 0

    def i32(self):
        v = struct.unpack_from("<i", self.d, self.o)[0]
        self.o += 4
        return v

    def u32(self):
        v = struct.unpack_from("<I", self.d, self.o)[0]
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

    def byte(self):
        v = self.d[self.o]
        self.o += 1
        return v

    def pptr(self):
        return (self.i32(), self.i32())

    def string(self):
        n = self.u32()
        v = self.d[self.o:self.o + n].decode("utf-8", "replace")
        self.o += n
        self.o = (self.o + 3) & ~3
        return v

    def left(self):
        return len(self.d) - self.o


def read_renderer_head(r):
    """The Renderer base shared by MeshRenderer and SkinnedMeshRenderer."""
    head = {"game_object": r.pptr(), "enabled": bool(r.byte()),
            "cast_shadows": bool(r.byte()), "receive_shadows": bool(r.byte()),
            "lightmap_index": r.byte()}
    head["materials"] = [r.pptr() for _ in range(r.u32())]
    head["lightmap_tiling_offset"] = r.floats(4)
    return head


def read_meshfilter(r):
    return {"game_object": r.pptr(), "mesh": r.pptr()}


def read_meshrenderer(r):
    return read_renderer_head(r)


def read_skinnedmeshrenderer(r):
    d = read_renderer_head(r)
    d["quality"] = r.i32()
    d["flags"] = r.u32()
    d["static_batch_root"] = r.pptr()
    d["mesh"] = r.pptr()
    d["bones"] = [r.pptr() for _ in range(r.u32())]
    d["trailing"] = r.i32() if r.left() >= 4 else None
    return d


def read_material(r):
    m = {"name": r.string(), "shader": r.pptr()}
    m["tex_envs"] = {}
    for _ in range(r.u32()):
        k = r.string()
        m["tex_envs"][k] = {"texture": r.pptr(), "scale": r.floats(2),
                            "offset": r.floats(2)}
    m["floats"] = {}
    for _ in range(r.u32()):
        k = r.string()
        m["floats"][k] = r.f32()
    m["colors"] = {}
    for _ in range(r.u32()):
        k = r.string()
        m["colors"][k] = r.floats(4)
    return m


READERS = {"MeshFilter": read_meshfilter, "MeshRenderer": read_meshrenderer,
           "SkinnedMeshRenderer": read_skinnedmeshrenderer,
           "Material": read_material}


def main(data_dir, out_path):
    out, stats = {}, {"ok": 0, "slack": 0, "fail": 0}
    for path in sorted(glob.glob(os.path.join(data_dir, "*"))):
        if os.path.isdir(path) or path.endswith((".dll", ".config")):
            continue
        base = os.path.basename(path)
        env = UnityPy.load(path)
        sf = list(env.files.values())[0]
        entries = {"externals": [os.path.basename(e.path) for e in sf.externals],
                   "objects": []}
        for obj in env.objects:
            fn = READERS.get(obj.type.name)
            if not fn:
                continue
            r = Reader(obj.get_raw_data())
            try:
                parsed = fn(r)
            except Exception as e:
                stats["fail"] += 1
                entries["objects"].append({"path_id": obj.path_id,
                                           "type": obj.type.name,
                                           "error": str(e)})
                continue
            leftover = r.left()
            if leftover:
                stats["slack"] += 1
            stats["ok"] += 1
            parsed.update({"path_id": obj.path_id, "type": obj.type.name,
                           "leftover_bytes": leftover})
            entries["objects"].append(parsed)
        if entries["objects"]:
            out[base] = entries

    with open(out_path, "w") as fh:
        json.dump(out, fh, indent=1)

    print(f"parsed ok={stats['ok']} fail={stats['fail']} "
          f"(with leftover bytes: {stats['slack']})")
    for base, e in out.items():
        kinds = {}
        for o in e["objects"]:
            kinds[o["type"]] = kinds.get(o["type"], 0) + 1
        print(f"  {base:26} " + ", ".join(f"{k}:{v}" for k, v in kinds.items()))
    skins = [o for e in out.values() for o in e["objects"]
             if o["type"] == "SkinnedMeshRenderer"]
    print(f"\nskinned meshes: {len(skins)}")
    for s in skins:
        print(f"  mesh={s['mesh']} bones={len(s['bones'])} "
              f"materials={s['materials']} leftover={s['leftover_bytes']}")
    mats = [o for e in out.values() for o in e["objects"] if o["type"] == "Material"]
    print(f"\nmaterials: {len(mats)}, "
          f"{sum(1 for m in mats if m['tex_envs'])} with textures")
    for m in mats[:6]:
        tex = ", ".join(f"{k}->{v['texture']}" for k, v in m["tex_envs"].items())
        print(f"  {m['name'][:28]:30} {tex}  leftover={m['leftover_bytes']}")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
