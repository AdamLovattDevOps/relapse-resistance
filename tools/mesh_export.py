#!/usr/bin/env python3
"""Parse Unity iPhone 1.0.2 Mesh objects and export Wavefront OBJ.

Field order taken from the binary's serialization string table:
  m_Name, m_Use16BitIndices, m_IndexBuffer, m_SubMeshes, m_Vertices, m_Skin,
  m_BindPose, m_UV, m_UV1, m_TangentSpace, m_LocalAABB, m_Colors,
  m_CollisionTriangles, m_CollisionVertexCount, m_MeshUsageFlags

The two unknowns -- SubMesh field count and TangentSpace stride -- are resolved
by requiring the parse to consume the object exactly.
"""
import glob
import json
import os
import struct
import sys

import UnityPy


def parse_mesh(d, submesh_fields, tangent_floats):
    o = 0

    def u32():
        nonlocal o
        v = struct.unpack_from("<I", d, o)[0]
        o += 4
        return v

    def align():
        nonlocal o
        o = (o + 3) & ~3

    n = u32()
    name = d[o:o + n].decode("utf-8", "replace")
    o += n
    align()

    use16 = u32()
    ibsize = u32()
    idx = list(struct.unpack_from(f"<{ibsize // 2}H", d, o))
    o += ibsize
    align()

    nsub = u32()
    subs = []
    for _ in range(nsub):
        f = [u32() for _ in range(submesh_fields)]
        subs.append({"first_byte": f[0], "index_count": f[1], "fields": f})

    nv = u32()
    verts = list(struct.unpack_from(f"<{nv * 3}f", d, o))
    o += nv * 12

    nskin = u32()
    skin = []
    for _ in range(nskin):   # BoneInfluence: 4 weights then 4 bone indices
        w = struct.unpack_from("<4f", d, o)
        b = struct.unpack_from("<4i", d, o + 16)
        skin.append((w, b))
        o += 32
    nbind = u32()
    bindposes = []
    for _ in range(nbind):   # column-major Matrix4x4
        bindposes.append(list(struct.unpack_from("<16f", d, o)))
        o += 64

    nuv = u32()
    uv = list(struct.unpack_from(f"<{nuv * 2}f", d, o))
    o += nuv * 8
    nuv1 = u32()
    uv1 = list(struct.unpack_from(f"<{nuv1 * 2}f", d, o)) if nuv1 else []
    o += nuv1 * 8

    ntan = u32()
    tan = list(struct.unpack_from(f"<{ntan * tangent_floats}f", d, o))
    o += ntan * tangent_floats * 4

    aabb = list(struct.unpack_from("<6f", d, o))
    o += 24
    ncol = u32()
    o += ncol * 4
    ncoll = u32()
    o += ncoll * 4           # m_CollisionTriangles: 32-bit indices
    coll_vc = u32()
    usage = u32()

    return {"name": name, "use16": use16, "indices": idx, "submeshes": subs,
            "vertices": verts, "uv": uv, "tangents": tan, "aabb": aabb,
            "skin": skin, "bindposes": bindposes, "uv1": uv1,
            "collision_vertex_count": coll_vc, "usage": usage,
            "consumed": o, "size": len(d), "normals_stride": tangent_floats}


def strip_to_tris(idx):
    tris = []
    for i in range(len(idx) - 2):
        a, b, c = idx[i], idx[i + 1], idx[i + 2]
        if a == b or b == c or a == c:
            continue
        tris.append((a, c, b) if i % 2 else (a, b, c))
    return tris


def write_obj(m, path):
    v = m["vertices"]
    uv = m["uv"]
    tan = m["tangents"]
    stride = m["normals_stride"]
    with open(path, "w") as f:
        f.write(f"# {m['name']} - Relapse: Resistance (Unity iPhone 1.0.2)\n")
        for i in range(0, len(v), 3):
            f.write(f"v {v[i]:.6f} {v[i+1]:.6f} {v[i+2]:.6f}\n")
        for i in range(0, len(uv), 2):
            f.write(f"vt {uv[i]:.6f} {uv[i+1]:.6f}\n")
        for i in range(0, len(tan), stride):
            f.write(f"vn {tan[i]:.6f} {tan[i+1]:.6f} {tan[i+2]:.6f}\n")
        has_uv, has_n = bool(uv), bool(tan)
        for si, s in enumerate(m["submeshes"]):
            f.write(f"g submesh{si}\n")
            start = s["first_byte"] // 2
            sub = m["indices"][start:start + s["index_count"]]
            for a, b, c in strip_to_tris(sub):
                out = []
                for k in (a, b, c):
                    k += 1
                    if has_uv and has_n:
                        out.append(f"{k}/{k}/{k}")
                    elif has_uv:
                        out.append(f"{k}/{k}")
                    elif has_n:
                        out.append(f"{k}//{k}")
                    else:
                        out.append(str(k))
                f.write("f " + " ".join(out) + "\n")


def main(data_dir, out_dir):
    os.makedirs(out_dir, exist_ok=True)
    report = []
    variants = [(sf, tf) for sf in (4, 3, 5) for tf in (7, 8, 6)]
    counts = {}

    for path in sorted(glob.glob(os.path.join(data_dir, "*"))):
        if os.path.isdir(path) or path.endswith((".dll", ".config")):
            continue
        env = UnityPy.load(path)
        for obj in env.objects:
            if obj.type.name != "Mesh":
                continue
            d = obj.get_raw_data()
            best = None
            for sf, tf in variants:
                try:
                    m = parse_mesh(d, sf, tf)
                except Exception:
                    continue
                slack = m["size"] - m["consumed"]
                nv = len(m["vertices"]) // 3
                ok = (0 <= slack < 4 and nv > 0
                      and (not m["indices"] or max(m["indices"]) < nv))
                if ok:
                    best = (m, sf, tf)
                    break
            if best is None:
                report.append({"file": os.path.basename(path),
                               "path_id": obj.path_id, "status": "unparsed"})
                continue
            m, sf, tf = best
            counts[(sf, tf)] = counts.get((sf, tf), 0) + 1
            safe = "".join(c if c.isalnum() or c in "-_." else "_"
                           for c in m["name"])[:70] or f"mesh_{obj.path_id}"
            out = os.path.join(out_dir, f"{safe}.obj")
            write_obj(m, out)
            if m["uv1"]:
                # second UV set: the lightmap channel (texcoord1)
                with open(os.path.join(out_dir, f"{safe}.uv1"), "wb") as fh:
                    fh.write(struct.pack("<I", len(m["uv1"]) // 2))
                    fh.write(struct.pack(f"<{len(m['uv1'])}f", *m["uv1"]))
            if m["skin"]:
                # sidecar: [u32 verts][u32 bones] then per vertex 4f weights +
                # 4i indices, then bone-count 4x4 bind pose matrices
                with open(os.path.join(out_dir, f"{safe}.skin"), "wb") as fh:
                    fh.write(struct.pack("<2I", len(m["skin"]), len(m["bindposes"])))
                    for w, b in m["skin"]:
                        fh.write(struct.pack("<4f4i", *w, *b))
                    for bp in m["bindposes"]:
                        fh.write(struct.pack("<16f", *bp))
            report.append({"file": os.path.basename(path), "path_id": obj.path_id,
                           "name": m["name"],
                           "vertices": len(m["vertices"]) // 3,
                           "indices": len(m["indices"]),
                           "submeshes": len(m["submeshes"]),
                           "uv": len(m["uv"]) // 2,
                           "normals": len(m["tangents"]) // tf,
                           "variant": f"sub{sf}/tan{tf}", "exported": out,
                           "skin_vertices": len(m["skin"]),
                           "bones": len(m["bindposes"])})

    ok = [r for r in report if r.get("exported")]
    print(f"meshes: {len(ok)}/{len(report)} exported")
    print("layout variants used:", {f"sub{k[0]}/tan{k[1]}": v for k, v in counts.items()})
    with open(os.path.join(out_dir, "meshes.json"), "w") as fh:
        json.dump(report, fh, indent=1)
    for r in ok[:12]:
        print(f"  {r['name'][:34]:36} v={r['vertices']:5} idx={r['indices']:6} "
              f"uv={r['uv']:5} n={r['normals']:5} {r['variant']}")
    for r in report:
        if not r.get("exported"):
            print("  UNPARSED", r)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
