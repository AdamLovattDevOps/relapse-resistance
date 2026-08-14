#!/usr/bin/env python3
"""Decode MonoBehaviour serialized fields — the values set in the Unity editor.

Nothing in the asset files records field names or types: a MonoBehaviour body is
just a script pointer followed by an untagged blob. The schema comes from the
decompiled C#, where Unity's rule is that public instance fields serialize in
declaration order. So we parse the .cs sources for each class's ordered field
list and replay it against the blob.

Correctness check: the decode must consume each blob exactly. A wrong field
list desynchronises and leaves slack, so zero slack across every instance is
the signal that the schema is right.
"""
import glob
import json
import os
import re
import struct
import sys

import UnityPy

# UnityEngine.Object subclasses serialize as an 8-byte PPtr
UNITY_OBJECT_TYPES = {
    "GameObject", "Transform", "Component", "Behaviour", "MonoBehaviour",
    "AudioClip", "AudioSource", "AudioListener", "TextAsset", "Material",
    "Texture", "Texture2D", "Mesh", "Camera", "Renderer", "MeshRenderer",
    "SkinnedMeshRenderer", "MeshFilter", "Light", "Animation", "AnimationClip",
    "Rigidbody", "Collider", "BoxCollider", "MeshCollider", "CharacterController",
    "Shader", "Font", "GUISkin", "Object", "ScriptableObject",
}

VALUE_SIZES = {"int": 4, "float": 4, "Vector2": 8, "Vector3": 12,
               "Vector4": 16, "Quaternion": 16, "Color": 16, "Rect": 16}

FIELD_RE = re.compile(
    r"^\s*(public|private|protected|internal)\s+"
    r"(?!static|const|readonly|event|delegate|abstract|override|virtual|class|enum)"
    r"([A-Za-z_][A-Za-z0-9_\.]*(?:<[^>]*>)?(?:\[\])?)\s+"
    r"([A-Za-z_][A-Za-z0-9_]*)\s*(?:=[^;]*)?;\s*$")
CLASS_RE = re.compile(r"^\s*public\s+(?:sealed\s+|abstract\s+)?class\s+"
                      r"([A-Za-z_][A-Za-z0-9_]*)\s*(?::\s*([^{]+))?")
ENUM_RE = re.compile(r"^\s*public\s+enum\s+([A-Za-z_][A-Za-z0-9_]*)"
                     r"\s*(?::\s*([A-Za-z]+))?")

# Unity struct types that serialize as a plain int
INT_ALIASES = {"LayerMask"}
ENUM_BASE_SIZE = {"sbyte": 1, "byte": 1, "short": 2, "ushort": 2,
                  "int": 4, "uint": 4, "long": 8, "ulong": 8}


def parse_sources(src_dir):
    """class name -> {base, fields}; plus a registry of (nested) enum sizes.

    ILSpy emits compiler-generated nested classes (iterator state machines named
    _003C_003Ec__*), so fields are only attributed to a class while we are
    directly inside its braces, never inside a nested type.
    """
    classes, enums = {}, {}
    for path in glob.glob(os.path.join(src_dir, "*.cs")):
        cur, depth, class_depth = None, 0, None
        for line in open(path):
            m = ENUM_RE.match(line)
            if m:
                enums[m.group(1)] = ENUM_BASE_SIZE.get(m.group(2) or "int", 4)
            elif CLASS_RE.match(line) and depth == 0:
                m = CLASS_RE.match(line)
                bases = [b.strip() for b in (m.group(2) or "").split(",")
                         if b.strip()]
                cur = m.group(1)
                class_depth = 0
                classes[cur] = {"base": bases[0] if bases else None,
                                "bases": bases, "fields": []}
            elif cur is not None and depth == (class_depth or 0) + 1:
                # directly inside the class body, not inside a nested type
                m = FIELD_RE.match(line)
                if (m and "(" not in m.group(3) and "=>" not in line
                        and not m.group(3).startswith("_003C")):
                    classes[cur]["fields"].append(
                        (m.group(2), m.group(3), m.group(1) == "public"))
            depth += line.count("{") - line.count("}")
    return classes, enums


def field_chain(cls, classes, public_only):
    """Fields for a class, base-class fields first (Unity serialises the
    inherited part of the object before the derived part)."""
    chain, t = [], cls
    while t in classes:
        chain.append(t)
        t = classes[t]["base"]
    out = []
    for t in reversed(chain):
        for ftype, fname, is_public in classes[t]["fields"]:
            if public_only and not is_public:
                continue
            out.append((ftype, fname))
    return out


def is_unity_object(t, classes):
    if t in UNITY_OBJECT_TYPES:
        return True
    seen = set()
    while t in classes and t not in seen:
        seen.add(t)
        base = classes[t]["base"]
        if base in UNITY_OBJECT_TYPES:
            return True
        t = base
    return False


def is_enum(t, src_dir):
    p = os.path.join(src_dir, f"{t}.cs")
    return os.path.exists(p) and "enum " in open(p).read()


class Blob:
    def __init__(self, d, o=0):
        self.d, self.o = d, o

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

    def byte(self):
        v = self.d[self.o]
        self.o += 1
        return v

    def align(self):
        self.o = (self.o + 3) & ~3

    def string(self):
        n = self.u32()
        v = self.d[self.o:self.o + n].decode("utf-8", "replace")
        self.o += n
        self.align()
        return v

    def pptr(self):
        return [self.i32(), self.i32()]

    def left(self):
        return len(self.d) - self.o


SKIP = object()   # field type Unity does not serialise: contributes no bytes


def serialisable(t, classes, enums):
    return (t in VALUE_SIZES or t in INT_ALIASES or t in enums
            or t in ("bool", "string") or is_unity_object(t, classes))


def read_value(b, t, classes, enums, align_bools):
    if t in VALUE_SIZES:
        n = VALUE_SIZES[t] // 4
        return b.f32() if t == "float" else (b.i32() if t == "int"
                                             else b.floats(n))
    if t in INT_ALIASES:
        return b.i32()
    if t == "bool":
        v = bool(b.byte())
        if align_bools:
            b.align()
        return v
    if t == "string":
        return b.string()
    if t in enums:
        size = enums[t]
        if size == 4:
            return b.i32()
        v = int.from_bytes(b.d[b.o:b.o + size], "little", signed=True)
        b.o += size
        if align_bools:
            b.align()
        return v
    if is_unity_object(t, classes):
        return b.pptr()
    # plain C# classes (Sprite, Weapon, SpriteAnimationState, Hashtable, ...)
    # are not serialisable by Unity, so the field is simply absent
    return SKIP


def decode(payload, fields, classes, enums, align_bools):
    b = Blob(payload)
    out = {}
    for ftype, fname in fields:
        if ftype.endswith("[]"):
            inner = ftype[:-2]
            if not serialisable(inner, classes, enums):
                continue
            out[fname] = [read_value(b, inner, classes, enums, align_bools)
                          for _ in range(b.u32())]
            if inner in ("bool",) and not align_bools:
                b.align()
        else:
            v = read_value(b, ftype, classes, enums, align_bools)
            if v is not SKIP:
                out[fname] = v
    return out, b.left()


def main(data_dir, src_dir, index_path, out_path):
    classes, enums = parse_sources(src_dir)
    index = json.load(open(index_path))
    scripts = {f: {o["path_id"]: (o.get("class") or o.get("name"))
                   for o in objs if o["type"] == "MonoScript"}
               for f, objs in index.items()}

    results, stats = {}, {"exact": 0, "slack": 0, "unsupported": 0}
    unsupported = {}

    for path in sorted(glob.glob(os.path.join(data_dir, "*"))):
        if os.path.isdir(path) or path.endswith((".dll", ".config")):
            continue
        base = os.path.basename(path)
        env = UnityPy.load(path)
        sf = list(env.files.values())[0]
        externals = [os.path.basename(e.path) for e in sf.externals]
        entries = []

        for obj in env.objects:
            if obj.type.name != "MonoBehaviour":
                continue
            d = obj.get_raw_data()
            b = Blob(d)
            game_object = b.pptr()
            enabled = b.i32()
            script = b.pptr()
            name = b.string()
            payload = d[b.o:]

            fid, pid = script
            owner = base if fid == 0 else (
                externals[fid - 1] if 0 < fid <= len(externals) else None)
            cls = scripts.get(owner, {}).get(pid)
            entry = {"path_id": obj.path_id, "game_object": game_object,
                     "enabled": enabled, "script_class": cls,
                     "payload_bytes": len(payload)}

            if not cls or cls not in classes:
                entry["error"] = f"no source for script {script}"
                entries.append(entry)
                continue

            best = None
            for public_only in (True, False):
                fields = field_chain(cls, classes, public_only)
                for align_bools in (False, True):
                    try:
                        vals, slack = decode(payload, fields, classes, enums,
                                             align_bools)
                    except Exception:
                        continue
                    if best is None or slack < best[1]:
                        best = (vals, slack, align_bools, public_only)
                    if slack == 0:
                        break
                if best and best[1] == 0:
                    break
            if best is None:
                entry["error"] = "decode failed"
                stats["unsupported"] += 1
                entries.append(entry)
                continue

            vals, slack, align_bools, public_only = best
            entry.update({"fields": vals, "slack": slack,
                          "bool_align": align_bools, "public_only": public_only})
            stats["exact" if slack == 0 else "slack"] += 1
            entries.append(entry)

        if entries:
            results[base] = {"externals": externals, "behaviours": entries}

    with open(out_path, "w") as fh:
        json.dump(results, fh, indent=1)

    total = sum(len(v["behaviours"]) for v in results.values())
    print(f"MonoBehaviours: {total}")
    print(f"  exact decode (0 slack): {stats['exact']}")
    print(f"  leftover bytes:         {stats['slack']}")
    print(f"  failed:                 {stats['unsupported']}")
    for e, n in unsupported.items():
        print(f"    {e} x{n}")

    bad = [(f, e) for f, v in results.items() for e in v["behaviours"]
           if e.get("slack", 0) or e.get("error")]
    if bad:
        print("\nnot exact:")
        seen = set()
        for f, e in bad:
            k = (e.get("script_class"), e.get("error"), e.get("slack"))
            if k in seen:
                continue
            seen.add(k)
            print(f"  {f:12} {str(e.get('script_class')):26} "
                  f"slack={e.get('slack')} {e.get('error', '')}")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4])
