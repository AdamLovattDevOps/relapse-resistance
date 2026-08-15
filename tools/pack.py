#!/usr/bin/env python3
"""Pack a level into the runtime's flat binary format.

Everything the native port loads comes from here: textures as raw RGBA, meshes
as de-stripped triangle lists, materials as texture+colour, and one node per
drawable with a baked world matrix. No parsing of Unity structures, no image or
model libraries at runtime.

  pack.py <assets dir> <meshes dir> <level name> <out.pak>
"""
import glob
import json
import math
import os
import struct
import sys

from PIL import Image

MAGIC = b"RRPK"
VERSION = 15
NAME_LEN = 64


def quat_to_matrix(q):
    x, y, z, w = q
    return [
        1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0.0,
        2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0.0,
        2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0.0,
        0.0, 0.0, 0.0, 1.0]


def trs(pos, rot, scale):
    m = quat_to_matrix(rot)
    for c in range(3):
        for r in range(3):
            m[c * 4 + r] *= scale[c]
    m[12], m[13], m[14] = pos
    return m


def mat_mul(a, b):
    """Column-major 4x4: returns a*b."""
    out = [0.0] * 16
    for c in range(4):
        for r in range(4):
            out[c * 4 + r] = sum(a[k * 4 + r] * b[c * 4 + k] for k in range(4))
    return out


def hermite(t0, v0, out0, t1, v1, in1, t):
    dt = t1 - t0
    if dt <= 0:
        return v0
    s = (t - t0) / dt
    s2, s3 = s * s, s * s * s
    return ((2 * s3 - 3 * s2 + 1) * v0 + (s3 - 2 * s2 + s) * dt * out0 +
            (-2 * s3 + 3 * s2) * v1 + (s3 - s2) * dt * in1)


def sample_curve(keys, t):
    """Sample a Unity position curve (Hermite tangents) at time t."""
    if not keys:
        return [0.0, 0.0, 0.0]
    if t <= keys[0]["time"]:
        return list(keys[0]["value"])
    if t >= keys[-1]["time"]:
        return list(keys[-1]["value"])
    lo, hi = 0, len(keys) - 1
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if keys[mid]["time"] <= t:
            lo = mid
        else:
            hi = mid
    return [hermite(keys[lo]["time"], keys[lo]["value"][i], keys[lo]["out"][i],
                    keys[hi]["time"], keys[hi]["value"][i], keys[hi]["in"][i], t)
            for i in range(3)]


def load_uv1(path):
    """Sidecar written by mesh_export: the lightmap UV channel."""
    if not os.path.exists(path):
        return []
    with open(path, "rb") as f:
        n = struct.unpack("<I", f.read(4))[0]
        return list(struct.unpack(f"<{n * 2}f", f.read(n * 8)))


def load_obj(path):
    """Read back our own OBJ export (positions, uvs, normals, triangles)."""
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
            idx = []
            for tok in p[1:4]:
                parts = tok.split("/")
                idx.append(int(parts[0]) - 1)
            faces.append(idx)
    uv1 = load_uv1(os.path.splitext(path)[0] + ".uv1")
    verts = []
    for i in range(len(v)):
        pos = v[i]
        uv = vt[i] if i < len(vt) else (0.0, 0.0)
        nrm = vn[i] if i < len(vn) else (0.0, 1.0, 0.0)
        lm = (uv1[i * 2], uv1[i * 2 + 1]) if i * 2 + 1 < len(uv1) else uv
        verts.append((*pos, *nrm, *uv, *lm))
    return verts, faces


def name_bytes(s):
    b = s.encode("utf-8")[:NAME_LEN - 1]
    return b + b"\0" * (NAME_LEN - len(b))


def main(assets_dir, meshes_dir, level, out_path):
    index = json.load(open(os.path.join(assets_dir, "index.json")))
    bindings = json.load(open(os.path.join(assets_dir, "bindings.json")))

    # path_id -> object name, per file
    names = {f: {o["path_id"]: o.get("name") for o in objs}
             for f, objs in index.items()}
    # Mesh objects carry no name in index.json (the extractor has no Mesh
    # reader); mesh_export records them separately.
    for r in json.load(open(os.path.join(meshes_dir, "meshes.json"))):
        if r.get("name") and "path_id" in r:
            names.setdefault(r["file"], {})[r["path_id"]] = r["name"]
    types = {f: {o["path_id"]: o["type"] for o in objs}
             for f, objs in index.items()}

    lvl = index[level]
    lvl_bind = bindings[level]
    externals = lvl_bind["externals"]

    def resolve(owner_file, pptr):
        """(fileID, pathID) -> (file, name) following the external table."""
        fid, pid = pptr
        if fid == 0:
            return owner_file, names.get(owner_file, {}).get(pid)
        ext = bindings.get(owner_file, {}).get("externals") or externals
        if not (0 < fid <= len(ext)):
            return None, None
        f = ext[fid - 1]
        return f, names.get(f, {}).get(pid)

    transforms = {o["path_id"]: o for o in lvl if o["type"] == "Transform"}
    gameobjects = {o["path_id"]: o for o in lvl if o["type"] == "GameObject"}
    go_of_tr = {p: t["game_object"][1] for p, t in transforms.items()}
    tr_of_go = {v: k for k, v in go_of_tr.items()}

    # world matrix per transform, walking down from the roots
    world = {}

    def compute(tp):
        if tp in world:
            return world[tp]
        t = transforms[tp]
        local = trs(t["position"], t["rotation"], t["scale"])
        father = t["father"][1]
        world[tp] = mat_mul(compute(father), local) if father in transforms else local
        return world[tp]

    for tp in transforms:
        compute(tp)

    # the player character is packed separately (pack_player.py); its meshes
    # must not also appear as static level geometry
    player_subtree = set()
    for tp, t in transforms.items():
        go = gameobjects.get(go_of_tr[tp])
        if go and go["name"] == "Eminem" and t["father"][1] == 0:
            stack = [tp]
            while stack:
                cur = stack.pop()
                player_subtree.add(go_of_tr[cur])
                for _, cp in transforms[cur]["children"]:
                    if cp in transforms:
                        stack.append(cp)
            break

    renderers = {o["game_object"][1]: o for o in lvl_bind["objects"]
                 if o["type"] == "MeshRenderer"}
    filters = {o["game_object"][1]: o for o in lvl_bind["objects"]
               if o["type"] == "MeshFilter"}

    textures, tex_index = [], {}
    meshes, mesh_index = [], {}
    materials, mat_index = [], {}
    nodes = []

    def add_texture(file, tname):
        key = (file, tname)
        if key in tex_index:
            return tex_index[key]
        path = os.path.join(assets_dir, "Textures", f"{tname}.png")
        if not os.path.exists(path):
            return -1
        # PNGs were written top-down; GL wants the first row at v=0 (bottom)
        img = Image.open(path).convert("RGBA").transpose(Image.FLIP_TOP_BOTTOM)
        tex_index[key] = len(textures)
        textures.append((tname, img))
        return tex_index[key]

    def add_material(file, mname):
        key = (file, mname)
        if key in mat_index:
            return mat_index[key]
        entry = None
        for o in bindings.get(file, {}).get("objects", []):
            if o["type"] == "Material" and o.get("name") == mname:
                entry = o
                break
        tex, lightmap = -1, -1
        color = [1.0, 1.0, 1.0, 1.0]
        if entry:
            env = entry["tex_envs"].get("_MainTex")
            if env:
                tf, tn = resolve(file, env["texture"])
                if tn:
                    tex = add_texture(tf, tn)
            # "Lightmapped/Unlit": final = mainTex * lightmap * colour, with the
            # lightmap sampled from the second UV set and no dynamic lighting
            lm = entry["tex_envs"].get("_LightMap")
            if lm:
                lf, ln = resolve(file, lm["texture"])
                if ln:
                    lightmap = add_texture(lf, ln)
            color = entry["colors"].get("_Color", color)
        mat_index[key] = len(materials)
        materials.append((mname, tex, color, lightmap))
        return mat_index[key]

    def add_mesh(file, mname):
        key = (file, mname)
        if key in mesh_index:
            return mesh_index[key]
        safe = "".join(c if c.isalnum() or c in "-_." else "_" for c in mname)[:70]
        path = os.path.join(meshes_dir, f"{safe}.obj")
        if not os.path.exists(path):
            return -1
        mesh_index[key] = len(meshes)
        meshes.append((mname, *load_obj(path)))
        return mesh_index[key]

    node_of_tr = {}
    for gp, go in gameobjects.items():
        if gp in player_subtree:
            continue
        mf, mr = filters.get(gp), renderers.get(gp)
        if not (mf and mr):
            continue
        mesh_file, mesh_name = resolve(level, mf["mesh"])
        if not mesh_name:
            continue
        mi = add_mesh(mesh_file, mesh_name)
        if mi < 0:
            continue
        mat_i = -1
        if mr["materials"]:
            mat_file, mat_name = resolve(level, mr["materials"][0])
            if mat_name:
                mat_i = add_material(mat_file, mat_name)
        tp = tr_of_go.get(gp)
        m = world.get(tp, trs((0, 0, 0), (0, 0, 0, 1), (1, 1, 1)))
        node_of_tr[tp] = len(nodes)
        nodes.append((go["name"], mi, mat_i, m, mr["enabled"] and go["active"]))

    # player spawn: the GameObject the camera follows
    player_pos = (0.0, 0.0, 0.0)
    for gp, go in gameobjects.items():
        if go["name"] == "Eminem" and transforms.get(tr_of_go.get(gp), {}).get("father", [0, 0])[1] == 0:
            w = world.get(tr_of_go.get(gp))
            if w:
                player_pos = (w[12], w[13], w[14])
            break
    # the scene's own camera transform is exact; the follower offset only
    # reproduces it if you also account for the CameraFollowPoint child
    cam_world = None
    for gp, go in gameobjects.items():
        if any(c["class_id"] == 20 for c in go["components"]):
            cam_world = world.get(tr_of_go.get(gp))
            break
    if cam_world is None:
        cam_world = trs((0.0, 2.75, -11.0), (0, 0, 0, 1), (1, 1, 1))
    cam_offset = (0.0, 1.0, -5.0)
    follow = {"cameraAccelerationTime": 0.2, "maxCameraVelocity": 24.0,
              "targetDamping": 1.0, "maxTargetDamping": 0.1,
              "minPositionX": -1e30, "maxPositionX": 1e30,
              "minTargetX": -1e30, "maxTargetX": 1e30}
    mb_path = os.path.join(assets_dir, "monobehaviours.json")
    mb = json.load(open(mb_path)) if os.path.exists(mb_path) else {}
    # BoxColliders, from collider_export.py. Triggers give each level exit its
    # real volume; the one solid box in the game is level 1's LeftBarrier.
    col_path = os.path.join(assets_dir, "colliders.json")
    colliders = json.load(open(col_path)) if os.path.exists(col_path) else {}
    box_by_go = {}
    for c in colliders.get(level, []):
        box_by_go[c["game_object"][1]] = c

    def box_world_x(box, m):
        """(centre_x, half_extent_x) of a BoxCollider under world matrix m."""
        c, sz = box["center"], box["size"]
        cx = m[0] * c[0] + m[4] * c[1] + m[8] * c[2] + m[12]
        half = 0.5 * sum(abs(m[col * 4]) * sz[col] for col in range(3))
        return cx, half
    if mb:
        for b in mb.get(level, {}).get("behaviours", []):
            if b.get("script_class") == "TargetCameraFollower" and b.get("fields"):
                cam_offset = tuple(b["fields"]["positionOffset"])
                for k in follow:
                    if k in b["fields"]:
                        v = b["fields"][k]
                        follow[k] = 1e30 if v == float("inf") else (
                            -1e30 if v == float("-inf") else v)
                break

    # enemy spawning and the level exit, straight from the decoded components
    enemy = {"patientFrequency": 0.0, "orderlyFrequency": 0.0,
             "doctorFrequency": 0.0, "minEnemyCount": 0, "maxEnemyCount": 0,
             "spawnMinX": 0.0, "spawnMaxX": 0.0, "zPlane": -6.0,
             # 0 LeftToRight, 1 RightToLeft. Picks which side of the viewport
             # SpawnRandomEnemies fills first, and which end of [spawnMinX,
             # spawnMaxX] counts as "no progress" for the difficulty ramp.
             "levelProgression": 0}
    exits = []          # levels 2-5 have one at each end
    # Each level carries three enemy prefabs - patient, doctor, orderly - each
    # with its own EnemyController and ActorController. Pair them by GameObject
    # and key on EnemyController.enemyType (0 patient, 1 doctor, 2 orderly).
    default_ai = {"playerSpotDistance": 4.0, "playerSpottedDelay": 0.5,
                  "playerAttackDistance": 1.15, "maxRetreatTime": 1.0,
                  "attacksPerAdvance": 1, "maxWalkVelocity": 1.5,
                  "maxHealth": 1.2, "weaponDamageModifier": 0.45}
    per_type = {0: dict(default_ai), 1: dict(default_ai), 2: dict(default_ai)}
    actor_by_go, ctrl_by_go = {}, {}
    if os.path.exists(mb_path):
        for b in mb.get(level, {}).get("behaviours", []):
            fields = b.get("fields") or {}
            if b.get("script_class") == "EnemyManager":
                for k in enemy:
                    if k in fields:
                        enemy[k] = fields[k]
            elif b.get("script_class") == "EnemyController":
                ctrl_by_go[b["game_object"][1]] = fields
            elif (b.get("script_class") == "ActorController"
                  and fields.get("attackTagFilter") == "Player"):
                actor_by_go[b["game_object"][1]] = fields
            elif b.get("script_class") == "LevelExitTrigger":
                gp = b["game_object"][1]
                tp = tr_of_go.get(gp)
                w = world.get(tp)
                if w:
                    # OnTriggerEnter needs a real overlap. The exit volumes are
                    # 10 x 6 x 2 boxes, and the ones on rotated elevators put
                    # the long side down z, so the half-extent along x is 1.
                    box = box_by_go.get(gp)
                    cx, half = box_world_x(box, w) if box else (w[12], 2.0)
                    exits.append(((cx, w[13], w[14]),
                                  fields.get("nextSceneName", ""), half))

    # ElevatorDoorOpener: both doors slide 1.9 apart over 2s on a SmoothStep
    # when the player comes within openDistance of leftDoor, and close again
    # past it. Node indices, not names - level 2 has two elevators and both
    # call their doors door1_exit / door2_exit.
    elevators = []
    for b in mb.get(level, {}).get("behaviours", []):
        if b.get("script_class") != "ElevatorDoorOpener":
            continue
        f = b.get("fields") or {}
        li = node_of_tr.get(f.get("leftDoor", [0, 0])[1])
        ri = node_of_tr.get(f.get("rightDoor", [0, 0])[1])
        if li is None or ri is None:
            continue
        lw = world.get(f["leftDoor"][1])
        # The doors slide along the parent's local x. Column 0 of the parent's
        # world matrix is that axis in world space, scale included, so the
        # port can offset a baked world matrix by +/- num * axis.
        parent = transforms[f["leftDoor"][1]]["father"][1]
        pw = world.get(parent, trs((0, 0, 0), (0, 0, 0, 1), (1, 1, 1)))
        elevators.append((li, ri, lw[12], lw[13], lw[14],
                          float(f.get("openDistance", 5.0)),
                          pw[0], pw[1], pw[2]))

    # Solid BoxColliders bound where the player may walk. Only level 1 has one
    # - LeftBarrier, the invisible wall stopping you walking back off the start
    # - because every other level puts a MainMenu exit trigger there instead.
    barriers = []
    for gp, box in box_by_go.items():
        if box["is_trigger"]:
            continue
        m = world.get(tr_of_go.get(gp))
        if not m:
            continue
        cx, half = box_world_x(box, m)
        barriers.append((cx - half, cx + half))

    for gp, ctrl in ctrl_by_go.items():
        t = int(ctrl.get("enemyType", 0))
        if t not in per_type:
            continue
        for k in ("playerSpotDistance", "playerSpottedDelay", "playerAttackDistance",
                  "maxRetreatTime", "attacksPerAdvance"):
            if k in ctrl:
                per_type[t][k] = ctrl[k]
        act = actor_by_go.get(gp)
        if act:
            for k in ("maxWalkVelocity", "maxHealth", "weaponDamageModifier"):
                if k in act:
                    per_type[t][k] = act[k]

    # Scene lighting for the surfaces that are NOT lightmapped: those use
    # Normal-Diffuse / Normal-VertexLit, i.e. real Lambert from the scene's
    # lights plus RenderSettings ambient.
    ambient = [0.2, 0.2, 0.2, 1.0]
    lights = []
    for o in lvl:
        if o["type"] == "RenderSettings" and "raw_ambient" in o:
            ambient = o["raw_ambient"]
    for o in lvl:
        if o["type"] != "Light" or "light" not in o:
            continue
        li = o["light"]
        tp = tr_of_go.get(li["game_object"][1])
        w = world.get(tp)
        if not w:
            continue
        # a Unity light shines along its local +Z, i.e. the third basis column
        lights.append((w[12], w[13], w[14], w[8], w[9], w[10],
                       li["color"][0], li["color"][1], li["color"][2],
                       li["intensity"], li["range"], li["type"]))

    # IntroCinematic: bake the camera fly-through to a fixed-rate table so the
    # runtime needs no curve evaluator. The clip animates three transforms -
    # position, look-at target and up reference.
    cine_rate, cine_samples = 60, []
    door_name, door_angle, door_delay, door_damping = "", 70.0, 10.0, 4.0
    cine = None
    for b in mb.get(level, {}).get("behaviours", []):
        if b.get("script_class") == "IntroCinematic" and b.get("fields"):
            cine = b["fields"]
            break
    if cine:
        def go_name(pptr):
            tp = pptr[1]
            if tp in transforms:
                return gameobjects.get(go_of_tr.get(tp), {}).get("name", "")
            return gameobjects.get(tp, {}).get("name", "")
        want = [go_name(cine["cameraPosition"]), go_name(cine["cameraTarget"]),
                go_name(cine["cameraUp"])]
        door_name = go_name(cine["door"])
        door_angle = cine.get("doorOpenAngle", 70.0)
        door_delay = cine.get("doorOpenDelay", 10.0)
        door_damping = cine.get("doorOpenDamping", 4.0)

        clips_dir = os.path.join(os.path.dirname(assets_dir.rstrip("/")), "animations")
        clips_dir = clips_dir if os.path.isdir(clips_dir) else "animations"
        chosen, duration = {}, 0.0
        for cf in glob.glob(os.path.join(clips_dir, "*.json")):
            if os.path.basename(cf) == "clips.json":
                continue
            data = json.load(open(cf))
            paths = {cu["path"].split("/")[-1]: cu for cu in data["position_curves"]}
            if all(w in paths for w in want if w):
                chosen = paths
                duration = max(k["time"] for cu in data["position_curves"]
                               for k in cu["keys"] if cu["keys"])
                break
        if chosen:
            n = int(duration * cine_rate) + 1
            for i in range(n):
                t = i / cine_rate
                for w in want:
                    cine_samples.extend(sample_curve(chosen[w]["keys"], t))

    with open(out_path, "wb") as f:
        f.write(MAGIC)
        f.write(struct.pack("<I", VERSION))

        f.write(struct.pack("<I", len(textures)))
        for tname, img in textures:
            f.write(name_bytes(tname))
            f.write(struct.pack("<2I", img.width, img.height))
            f.write(img.tobytes())

        f.write(struct.pack("<I", len(meshes)))
        for mname, verts, faces in meshes:
            f.write(name_bytes(mname))
            f.write(struct.pack("<2I", len(verts), len(faces) * 3))
            for v in verts:
                f.write(struct.pack("<10f", *v))
            for tri in faces:
                f.write(struct.pack("<3I", *tri))

        f.write(struct.pack("<I", len(materials)))
        for mname, tex, color, lightmap in materials:
            f.write(name_bytes(mname))
            f.write(struct.pack("<i4fi", tex, *color, lightmap))

        f.write(struct.pack("<I", len(nodes)))
        for nname, mi, mat_i, m, visible in nodes:
            f.write(name_bytes(nname))
            f.write(struct.pack("<2iI", mi, mat_i, 1 if visible else 0))
            f.write(struct.pack("<16f", *m))

        # camera block: the player's spawn and the follower's offset, so the
        # runtime opens on the same view the original game did
        f.write(struct.pack("<6f", *player_pos, *cam_offset))
        f.write(struct.pack("<16f", *cam_world))
        f.write(struct.pack("<8f",
                            follow["cameraAccelerationTime"], follow["maxCameraVelocity"],
                            follow["targetDamping"], follow["maxTargetDamping"],
                            follow["minPositionX"], follow["maxPositionX"],
                            follow["minTargetX"], follow["maxTargetX"]))
        f.write(struct.pack("<3f2i3fi",
                            enemy["patientFrequency"], enemy["orderlyFrequency"],
                            enemy["doctorFrequency"],
                            int(enemy["minEnemyCount"]), int(enemy["maxEnemyCount"]),
                            enemy["spawnMinX"], enemy["spawnMaxX"], enemy["zPlane"],
                            int(enemy["levelProgression"])))
        lo_x, hi_x = 1e30, -1e30
        for _n, mi, _mat, m, vis in nodes:
            if mi < 0 or not vis:
                continue
            vlist = meshes[mi][1]
            for vtx in vlist:
                x = m[0] * vtx[0] + m[4] * vtx[1] + m[8] * vtx[2] + m[12]
                lo_x = min(lo_x, x)
                hi_x = max(hi_x, x)
        if lo_x > hi_x:
            lo_x, hi_x = 0.0, 0.0
        f.write(struct.pack("<2f", lo_x, hi_x))
        f.write(struct.pack("<I", len(exits)))
        for pos, scene, half in exits:
            f.write(struct.pack("<3f", *pos))
            f.write(struct.pack("<f", half))
            f.write(name_bytes(scene))
        f.write(struct.pack("<I", len(barriers)))
        for lo, hi in barriers:
            f.write(struct.pack("<2f", lo, hi))
        f.write(struct.pack("<I", len(elevators)))
        for li, ri, lx, ly, lz, od, ax, ay, az in elevators:
            f.write(struct.pack("<2i7f", li, ri, lx, ly, lz, od, ax, ay, az))
        f.write(struct.pack("<4f", *ambient))
        f.write(struct.pack("<I", len(lights)))
        for L in lights:
            f.write(struct.pack("<11fi", *L[:11], int(L[11])))
        for t in (0, 1, 2):
            a = per_type[t]
            f.write(struct.pack("<4fi3f",
                                a["playerSpotDistance"], a["playerSpottedDelay"],
                                a["playerAttackDistance"], a["maxRetreatTime"],
                                int(a["attacksPerAdvance"]), a["maxWalkVelocity"],
                                a["maxHealth"], a["weaponDamageModifier"]))
        count = len(cine_samples) // 9
        f.write(struct.pack("<2I", cine_rate, count))
        if count:
            f.write(struct.pack(f"<{len(cine_samples)}f", *cine_samples))
        f.write(name_bytes(door_name))
        f.write(struct.pack("<3f", door_angle, door_delay, door_damping))

    tri_total = sum(len(faces) for _, _, faces in meshes)
    print(f"{out_path}: {os.path.getsize(out_path)/1e6:.1f} MB")
    print(f"  textures  {len(textures)}")
    print(f"  meshes    {len(meshes)}  ({tri_total} triangles)")
    print(f"  materials {len(materials)} "
          f"({sum(1 for m in materials if m[3] >= 0)} lightmapped)")
    print(f"  nodes     {len(nodes)}  ({sum(1 for n in nodes if n[4])} visible)")
    print(f"  player    {tuple(round(x,2) for x in player_pos)}  "
          f"camera at ({cam_world[12]:.2f}, {cam_world[13]:.2f}, {cam_world[14]:.2f})")
    print(f"  enemies   {enemy['minEnemyCount']}-{enemy['maxEnemyCount']} on "
          f"x[{enemy['spawnMinX']}, {enemy['spawnMaxX']}] z={enemy['zPlane']}  "
          f"freq p/o/d {enemy['patientFrequency']}/{enemy['orderlyFrequency']}/{enemy['doctorFrequency']}"
          f"  {'left-to-right' if not enemy['levelProgression'] else 'right-to-left'}")
    for pos, scene, half in exits:
        print(f"  exit      x={pos[0]:7.2f} +/-{half:.2f} -> {scene!r}")
    for lo, hi in barriers:
        print(f"  barrier   x[{lo:7.2f}, {hi:7.2f}]")
    for li, ri, lx, _ly, _lz, od, _ax, _ay, _az in elevators:
        print(f"  elevator  doors {li}/{ri} at x={lx:.2f}, opens within {od:.0f}")
    for t, label in ((0, "patient"), (1, "doctor"), (2, "orderly")):
        a = per_type[t]
        print(f"  enemy {label:8} hp={a['maxHealth']:.2f} dmg={a['weaponDamageModifier']:.2f} "
              f"spot={a['playerSpotDistance']:.1f} attacks/advance={int(a['attacksPerAdvance'])}")
    kinds = {0: "spot", 1: "directional", 2: "point"}
    print(f"  lighting  ambient {[round(a,2) for a in ambient[:3]]}, "
          f"{len(lights)} lights " +
          ", ".join(f"{kinds.get(int(L[11]), '?')} i={L[9]:.2f} r={L[10]:.0f}" for L in lights))
    if cine_samples:
        print(f"  cinematic {len(cine_samples)//9} samples @ {cine_rate} Hz "
              f"({len(cine_samples)/9/cine_rate:.1f}s), door {door_name!r} "
              f"{door_angle:.0f}deg after {door_delay:.0f}s")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4])
