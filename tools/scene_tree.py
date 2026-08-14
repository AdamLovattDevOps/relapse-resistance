#!/usr/bin/env python3
"""Rebuild scene hierarchies from the extracted object index.

Walks Transform parent/child links per level file and annotates each GameObject
with its components, resolving MonoBehaviour script pointers through the
serialized file's external-reference table to the owning MonoScript class.
"""
import json
import os
import sys

import UnityPy

CLASS = {1: "GameObject", 4: "Transform", 20: "Camera", 21: "Material",
         23: "MeshRenderer", 25: "Renderer", 28: "Texture2D", 33: "MeshFilter",
         43: "Mesh", 48: "Shader", 49: "TextAsset", 54: "Rigidbody",
         64: "MeshCollider", 65: "BoxCollider", 81: "AudioListener",
         82: "AudioSource", 83: "AudioClip", 92: "Behaviour", 95: "Animation",
         102: "TextMesh", 104: "RenderSettings", 108: "Light", 111: "Animator",
         114: "MonoBehaviour", 115: "MonoScript", 124: "Behaviour",
         135: "SphereCollider", 136: "CapsuleCollider", 137: "SkinnedMeshRenderer",
         143: "CharacterController", 124: "FlareLayer", 92: "GUILayer"}


def main(data_dir, assets_dir, out_dir):
    index = json.load(open(os.path.join(assets_dir, "index.json")))
    os.makedirs(out_dir, exist_ok=True)

    # pathID -> MonoScript class name, per file
    scripts = {}
    for fname, objs in index.items():
        scripts[fname] = {o["path_id"]: o.get("class") or o.get("name")
                          for o in objs if o["type"] == "MonoScript"}

    for fname, objs in index.items():
        if not fname.startswith("level") and fname != "mainData":
            continue
        env = UnityPy.load(os.path.join(data_dir, fname))
        sf = list(env.files.values())[0]
        externals = [os.path.basename(e.path) for e in sf.externals]

        gos = {o["path_id"]: o for o in objs if o["type"] == "GameObject"}
        trs = {o["path_id"]: o for o in objs if o["type"] == "Transform"}
        mbs = {o["path_id"]: o for o in objs if o["type"] == "MonoBehaviour"}
        go_of_tr = {p: t["game_object"][1] for p, t in trs.items()}

        def script_name(mb):
            fid, pid = mb["script"]
            if fid == 0:
                return scripts.get(fname, {}).get(pid, f"script:{pid}")
            ext = externals[fid - 1] if 0 < fid <= len(externals) else f"file{fid}"
            return scripts.get(ext, {}).get(pid, f"{ext}:{pid}")

        def describe(go):
            parts = []
            for c in go["components"]:
                cid, (fid, pid) = c["class_id"], c["pptr"]
                if cid == 114 and fid == 0 and pid in mbs:
                    parts.append(script_name(mbs[pid]))
                elif cid not in (1, 4):
                    parts.append(CLASS.get(cid, f"Class{cid}"))
            return parts

        roots = [p for p, t in trs.items() if t["father"][1] == 0]
        lines = [f"# {fname}  ({len(gos)} GameObjects, {len(trs)} Transforms)",
                 f"# externals: {', '.join(externals)}", ""]

        def walk(tp, depth):
            t = trs[tp]
            go = gos.get(go_of_tr.get(tp))
            if go is None:
                return
            comps = describe(go)
            pos = " ".join(f"{v:.2f}" for v in t["position"])
            tag = "" if go["active"] else " [inactive]"
            suffix = f"  <{', '.join(comps)}>" if comps else ""
            lines.append(f"{'  ' * depth}{go['name']}{tag}{suffix}   @({pos})")
            for _, cp in t["children"]:
                if cp in trs:
                    walk(cp, depth + 1)

        for r in sorted(roots):
            walk(r, 0)
        out = os.path.join(out_dir, f"{fname}.tree.txt")
        with open(out, "w") as fh:
            fh.write("\n".join(lines) + "\n")
        print(f"{fname:12} roots={len(roots):3} objects={len(gos):4} -> {out}")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], sys.argv[3])
