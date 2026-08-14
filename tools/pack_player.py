#!/usr/bin/env python3
"""Pack the player character: skeleton, skinned mesh, weapon attachments and
every animation clip, into one file the runtime can load without parsing any
Unity structures.

  pack_player.py <assets dir> <meshes dir> <animations dir> <level> <out.ppak>

Animation curves address bones by path relative to the character root, so the
skeleton is emitted as a flat node list and every curve is rewritten to a node
index at pack time.
"""
import glob
import json
import os
import struct
import sys

from PIL import Image

MAGIC = b"RRPL"
VERSION = 1
NAME_LEN = 64


def name_bytes(s):
    b = s.encode("utf-8")[:NAME_LEN - 1]
    return b + b"\0" * (NAME_LEN - len(b))


def load_obj(path):
    v, vt, vn, faces = [], [], [], []
    for line in open(path):
        p = line.split()
        if not p:
            continue
        if p[0] == "v":
            v.append(tuple(float(x) for x in p[1:4]))
        elif p[0] == "vt":
            vt.append(tuple(float(x) for x in p[1:3]))
        elif p[0] == "vn":
            vn.append(tuple(float(x) for x in p[1:4]))
        elif p[0] == "f":
            faces.append([int(t.split("/")[0]) - 1 for t in p[1:4]])
    return v, vt, vn, faces


def safe_name(n):
    return "".join(c if c.isalnum() or c in "-_." else "_" for c in n)[:70]


def main(assets_dir, meshes_dir, anim_dir, level, out_path):
    index = json.load(open(os.path.join(assets_dir, "index.json")))
    bindings = json.load(open(os.path.join(assets_dir, "bindings.json")))
    mesh_report = json.load(open(os.path.join(meshes_dir, "meshes.json")))

    names = {f: {o["path_id"]: o.get("name") for o in objs}
             for f, objs in index.items()}
    for r in mesh_report:
        if r.get("name") and "path_id" in r:
            names.setdefault(r["file"], {})[r["path_id"]] = r["name"]

    lvl = index[level]
    lvl_bind = bindings[level]
    externals = lvl_bind["externals"]

    def resolve(owner, pptr):
        fid, pid = pptr
        if fid == 0:
            return owner, names.get(owner, {}).get(pid)
        ext = bindings.get(owner, {}).get("externals") or externals
        if not (0 < fid <= len(ext)):
            return None, None
        f = ext[fid - 1]
        return f, names.get(f, {}).get(pid)

    transforms = {o["path_id"]: o for o in lvl if o["type"] == "Transform"}
    gameobjects = {o["path_id"]: o for o in lvl if o["type"] == "GameObject"}
    go_of_tr = {p: t["game_object"][1] for p, t in transforms.items()}
    tr_of_go = {v: k for k, v in go_of_tr.items()}

    # character root: the top-level "Eminem" object
    root_tp = None
    for tp, t in transforms.items():
        go = gameobjects.get(go_of_tr[tp])
        if go and go["name"] == "Eminem" and t["father"][1] == 0:
            root_tp = tp
            break
    if root_tp is None:
        print("player root not found")
        return

    # flatten the subtree; paths are relative to the root (root itself is "")
    nodes, node_of_tp, path_of_node = [], {}, {}

    def walk(tp, parent_index, path):
        go = gameobjects.get(go_of_tr[tp])
        t = transforms[tp]
        idx = len(nodes)
        node_of_tp[tp] = idx
        nodes.append({"name": go["name"] if go else "?", "parent": parent_index,
                      "pos": t["position"], "rot": t["rotation"],
                      "scale": t["scale"]})
        path_of_node[path] = idx
        for _, cp in t["children"]:
            if cp in transforms:
                child_go = gameobjects.get(go_of_tr.get(cp))
                cname = child_go["name"] if child_go else "?"
                walk(cp, idx, f"{path}/{cname}" if path else cname)

    walk(root_tp, -1, "")
    subtree = set(node_of_tp)

    # skinned mesh
    skin_entry = None
    for o in lvl_bind["objects"]:
        if o["type"] == "SkinnedMeshRenderer" and tr_of_go.get(o["game_object"][1]) in subtree:
            skin_entry = o
            break
    if not skin_entry:
        print("no SkinnedMeshRenderer under the player")
        return

    mesh_file, mesh_name = resolve(level, skin_entry["mesh"])
    verts, uvs, normals, faces = load_obj(os.path.join(meshes_dir, f"{safe_name(mesh_name)}.obj"))
    skin_path = os.path.join(meshes_dir, f"{safe_name(mesh_name)}.skin")
    with open(skin_path, "rb") as fh:
        nvert, nbone = struct.unpack("<2I", fh.read(8))
        influences = [struct.unpack("<4f4i", fh.read(32)) for _ in range(nvert)]
        bindposes = [struct.unpack("<16f", fh.read(64)) for _ in range(nbone)]

    bone_nodes = []
    for pptr in skin_entry["bones"]:
        tp = pptr[1]
        bone_nodes.append(node_of_tp.get(tp, -1))

    # textures, keyed by name
    textures, tex_index = [], {}

    def add_texture(file, tname):
        if tname in tex_index:
            return tex_index[tname]
        p = os.path.join(assets_dir, "Textures", f"{tname}.png")
        if not os.path.exists(p):
            return -1
        img = Image.open(p).convert("RGBA").transpose(Image.FLIP_TOP_BOTTOM)
        tex_index[tname] = len(textures)
        textures.append((tname, img))
        return tex_index[tname]

    def material_texture(owner, pptr):
        mf, mname = resolve(owner, pptr)
        if not mname:
            return -1
        for o in bindings.get(mf, {}).get("objects", []):
            if o["type"] == "Material" and o.get("name") == mname:
                env = o["tex_envs"].get("_MainTex")
                if env:
                    tf, tn = resolve(mf, env["texture"])
                    if tn:
                        return add_texture(tf, tn)
        return -1

    player_tex = material_texture(level, skin_entry["materials"][0]) \
        if skin_entry["materials"] else -1

    # weapon meshes parented to hand joints
    attachments = []
    filters = {o["game_object"][1]: o for o in lvl_bind["objects"]
               if o["type"] == "MeshFilter"}
    renderers = {o["game_object"][1]: o for o in lvl_bind["objects"]
                 if o["type"] == "MeshRenderer"}
    for tp, ni in node_of_tp.items():
        gp = go_of_tr[tp]
        mf, mr = filters.get(gp), renderers.get(gp)
        if not (mf and mr):
            continue
        mfile, mname = resolve(level, mf["mesh"])
        if not mname:
            continue
        op = os.path.join(meshes_dir, f"{safe_name(mname)}.obj")
        if not os.path.exists(op):
            continue
        av, auv, an, af = load_obj(op)
        tex = material_texture(level, mr["materials"][0]) if mr["materials"] else -1
        attachments.append({"name": gameobjects[gp]["name"], "node": ni,
                            "verts": av, "uvs": auv, "normals": an,
                            "faces": af, "texture": tex,
                            "visible": mr["enabled"] and gameobjects[gp]["active"]})

    # animation clips, curve paths rewritten to node indices
    clips = []
    for p in sorted(glob.glob(os.path.join(anim_dir, "*.json"))):
        if os.path.basename(p) == "clips.json":
            continue
        c = json.load(open(p))
        curves, duration = [], 0.0
        for channel, key in ((0, "rotation_curves"), (1, "position_curves"),
                             (2, "scale_curves")):
            for cur in c[key]:
                if not cur["keys"]:
                    continue
                ni = path_of_node.get(cur["path"])
                if ni is None:
                    continue
                curves.append((ni, channel, cur["keys"]))
                duration = max(duration, cur["keys"][-1]["time"])
        if curves:
            clips.append((c["name"], duration, curves))

    with open(out_path, "wb") as f:
        f.write(MAGIC)
        f.write(struct.pack("<I", VERSION))

        f.write(struct.pack("<I", len(nodes)))
        for n in nodes:
            f.write(name_bytes(n["name"]))
            f.write(struct.pack("<i", n["parent"]))
            f.write(struct.pack("<3f", *n["pos"]))
            f.write(struct.pack("<4f", *n["rot"]))
            f.write(struct.pack("<3f", *n["scale"]))

        f.write(struct.pack("<I", len(bone_nodes)))
        for i, ni in enumerate(bone_nodes):
            f.write(struct.pack("<i", ni))
            f.write(struct.pack("<16f", *bindposes[i]))

        f.write(struct.pack("<i", player_tex))
        f.write(struct.pack("<I", len(verts)))
        for i in range(len(verts)):
            w, b = influences[i][:4], influences[i][4:]
            uv = uvs[i] if i < len(uvs) else (0.0, 0.0)
            nr = normals[i] if i < len(normals) else (0.0, 1.0, 0.0)
            f.write(struct.pack("<8f", *verts[i], *nr, *uv))
            f.write(struct.pack("<4f4i", *w, *b))
        f.write(struct.pack("<I", len(faces) * 3))
        for tri in faces:
            f.write(struct.pack("<3I", *tri))

        f.write(struct.pack("<I", len(textures)))
        for tname, img in textures:
            f.write(name_bytes(tname))
            f.write(struct.pack("<2I", img.width, img.height))
            f.write(img.tobytes())

        f.write(struct.pack("<I", len(attachments)))
        for a in attachments:
            f.write(name_bytes(a["name"]))
            f.write(struct.pack("<2iI", a["node"], a["texture"],
                                1 if a["visible"] else 0))
            f.write(struct.pack("<I", len(a["verts"])))
            for i in range(len(a["verts"])):
                uv = a["uvs"][i] if i < len(a["uvs"]) else (0.0, 0.0)
                nr = a["normals"][i] if i < len(a["normals"]) else (0.0, 1.0, 0.0)
                f.write(struct.pack("<8f", *a["verts"][i], *nr, *uv))
            f.write(struct.pack("<I", len(a["faces"]) * 3))
            for tri in a["faces"]:
                f.write(struct.pack("<3I", *tri))

        f.write(struct.pack("<I", len(clips)))
        for cname, duration, curves in clips:
            f.write(name_bytes(cname))
            f.write(struct.pack("<fI", duration, len(curves)))
            for ni, channel, keys in curves:
                width = 4 if channel == 0 else 3
                f.write(struct.pack("<2iI", ni, channel, len(keys)))
                for k in keys:
                    f.write(struct.pack("<f", k["time"]))
                    f.write(struct.pack(f"<{width}f", *k["value"]))
                    f.write(struct.pack(f"<{width}f", *k["in"]))
                    f.write(struct.pack(f"<{width}f", *k["out"]))

    print(f"{out_path}: {os.path.getsize(out_path)/1e6:.2f} MB")
    print(f"  skeleton nodes {len(nodes)}, skin bones {len(bone_nodes)} "
          f"(unresolved {sum(1 for b in bone_nodes if b < 0)})")
    print(f"  mesh {mesh_name}: {len(verts)} verts, {len(faces)} tris, tex={player_tex}")
    print(f"  attachments {[a['name'] for a in attachments]}")
    print(f"  textures {[t[0] for t in textures]}")
    print(f"  clips {len(clips)}")


if __name__ == "__main__":
    main(*sys.argv[1:6])
