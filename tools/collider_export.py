#!/usr/bin/env python3
"""Export BoxColliders per level to assets/colliders.json.

unity2_extract.py reads ten object types and none of them was a collider, so
collision data never left the IPA and the port had to approximate the player's
bounds with a clamp derived from the camera's look-at range. This gets the real
volumes out.

Kept separate from unity2_extract.py for the same reason mesh_export.py is:
it needs UnityPy only for the object table, and re-running the main extractor
to add one reader would rewrite every texture and audio clip.

Body layout for serialized-file version 6, confirmed against all six levels -
44 bytes exactly, both bools 0/1, every size positive:

    PPtr m_GameObject   8
    PPtr m_Material     8
    bool m_IsTrigger    1
    bool m_Enabled      1
    pad                 2
    Vector3f m_Size    12
    Vector3f m_Center  12

MeshColliders are indexed but not exported: they carry only a PPtr to the mesh,
so a solid-span bake would have to go through meshes.json. The BoxColliders are
what the level designer used for barriers and exit volumes.

    collider_export.py <data dir> <assets dir>
"""
import json
import os
import struct
import sys

import UnityPy

BODY_LEN = 44


def read_boxcollider(d):
    if len(d) != BODY_LEN:
        raise ValueError(f"BoxCollider body is {len(d)} bytes, expected {BODY_LEN}")
    trigger, enabled, pad1, pad2 = d[16], d[17], d[18], d[19]
    if trigger not in (0, 1) or enabled not in (0, 1) or pad1 or pad2:
        raise ValueError("BoxCollider bool/padding block did not validate")
    return {
        "game_object": list(struct.unpack_from("<ii", d, 0)),
        "is_trigger": bool(trigger),
        "size": [round(v, 6) for v in struct.unpack_from("<3f", d, 20)],
        "center": [round(v, 6) for v in struct.unpack_from("<3f", d, 32)],
    }


def main(data_dir, assets_dir):
    out = {}
    for level in ["level0", "level1", "level2", "level3", "level4", "level5"]:
        path = os.path.join(data_dir, level)
        if not os.path.exists(path):
            continue
        sf = list(UnityPy.load(path).files.values())[0]
        boxes = []
        for obj in sf.objects.values():
            if obj.type.name != "BoxCollider":
                continue
            boxes.append(read_boxcollider(obj.get_raw_data()))
        out[level] = boxes
        solid = sum(1 for b in boxes if not b["is_trigger"])
        print(f"{level}: {len(boxes)} BoxCollider(s), {solid} solid, "
              f"{len(boxes) - solid} trigger")

    dest = os.path.join(assets_dir, "colliders.json")
    with open(dest, "w") as f:
        json.dump(out, f, indent=1)
    print(f"wrote {dest}")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1
         else "extracted/Payload/Relapse.app/Data",
         sys.argv[2] if len(sys.argv) > 2 else "assets")
