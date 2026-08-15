// Player character: skeleton, skinned mesh, weapon attachments and animation
// clips, loaded from the .ppak produced by tools/pack_player.py.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "mathutil.h"

struct SkinVertex {
    float px, py, pz, nx, ny, nz, u, v;
    float w[4];
    int32_t b[4];
};

struct AnimKey {
    float time;
    float value[4], in[4], out[4];
};

struct AnimCurve {
    int32_t node = 0;
    int32_t channel = 0;      // 0 rotation, 1 position, 2 scale
    std::vector<AnimKey> keys;
};

struct AnimClip {
    std::string name;
    float duration = 0.0f;
    std::vector<AnimCurve> curves;
};

struct BoneNode {
    std::string name;
    int32_t parent = -1;
    Vec3 pos{};
    float rot[4] = {0, 0, 0, 1};
    Vec3 scale{1, 1, 1};
};

struct Attachment {
    std::string name;
    int32_t node = -1;
    int32_t texture = -1;
    bool visible = true;
    std::vector<Vertex> verts;
    std::vector<uint32_t> indices;
    GLuint vao = 0, vbo = 0, ibo = 0;
};

struct PlayerAsset {
    std::vector<BoneNode> nodes;
    std::vector<int32_t> bone_node;      // skin bone -> skeleton node
    std::vector<Mat4> bindpose;
    int32_t texture = -1;
    std::vector<SkinVertex> verts;
    std::vector<uint32_t> indices;
    std::vector<Texture> textures;
    std::vector<Attachment> attachments;
    std::vector<AnimClip> clips;
    GLuint vao = 0, vbo = 0, ibo = 0;

    const AnimClip *find(const std::string &n) const {
        for (auto &c : clips)
            if (c.name == n) return &c;
        return nullptr;
    }
};

static bool load_player(const char *path, PlayerAsset &out) {
    SDL_RWops *f = SDL_RWFromFile(path, "rb");
    if (!f) { SDL_Log("cannot open %s", path); return false; }
    Sint64 size = SDL_RWsize(f);
    std::vector<uint8_t> data((size_t)size);
    SDL_RWread(f, data.data(), 1, (size_t)size);
    SDL_RWclose(f);

    Cursor c{data.data(), data.data() + data.size()};
    char magic[4];
    c.read_bytes(magic, 4);
    if (std::memcmp(magic, "RRPL", 4) != 0) { SDL_Log("%s: bad magic", path); return false; }
    if (c.read<uint32_t>() != 1) { SDL_Log("%s: bad version", path); return false; }

    uint32_t n = c.read<uint32_t>();
    out.nodes.resize(n);
    for (auto &nd : out.nodes) {
        nd.name = c.read_name();
        nd.parent = c.read<int32_t>();
        nd.pos = {c.read<float>(), c.read<float>(), c.read<float>()};
        for (int i = 0; i < 4; i++) nd.rot[i] = c.read<float>();
        nd.scale = {c.read<float>(), c.read<float>(), c.read<float>()};
    }

    n = c.read<uint32_t>();
    out.bone_node.resize(n);
    out.bindpose.resize(n);
    for (uint32_t i = 0; i < n; i++) {
        out.bone_node[i] = c.read<int32_t>();
        // Unity serialises Matrix4x4 row-major (e00 e01 e02 e03 e10 ...);
        // everything here is column-major, so transpose on the way in.
        float raw[16];
        for (int k = 0; k < 16; k++) raw[k] = c.read<float>();
        for (int r = 0; r < 4; r++)
            for (int col = 0; col < 4; col++)
                out.bindpose[i].m[col * 4 + r] = raw[r * 4 + col];
    }

    out.texture = c.read<int32_t>();
    n = c.read<uint32_t>();
    out.verts.resize(n);
    c.read_bytes(out.verts.data(), (size_t)n * sizeof(SkinVertex));
    n = c.read<uint32_t>();
    out.indices.resize(n);
    c.read_bytes(out.indices.data(), (size_t)n * 4);

    n = c.read<uint32_t>();
    out.textures.resize(n);
    for (auto &t : out.textures) {
        t.name = c.read_name();
        t.w = c.read<uint32_t>();
        t.h = c.read<uint32_t>();
        t.rgba.resize((size_t)t.w * t.h * 4);
        c.read_bytes(t.rgba.data(), t.rgba.size());
    }

    n = c.read<uint32_t>();
    out.attachments.resize(n);
    for (auto &a : out.attachments) {
        a.name = c.read_name();
        a.node = c.read<int32_t>();
        a.texture = c.read<int32_t>();
        a.visible = c.read<uint32_t>() != 0;
        uint32_t nv = c.read<uint32_t>();
        a.verts.resize(nv);
        c.read_bytes(a.verts.data(), (size_t)nv * sizeof(Vertex));
        uint32_t ni = c.read<uint32_t>();
        a.indices.resize(ni);
        c.read_bytes(a.indices.data(), (size_t)ni * 4);
    }

    n = c.read<uint32_t>();
    out.clips.resize(n);
    for (auto &cl : out.clips) {
        cl.name = c.read_name();
        cl.duration = c.read<float>();
        uint32_t nc = c.read<uint32_t>();
        cl.curves.resize(nc);
        for (auto &cu : cl.curves) {
            cu.node = c.read<int32_t>();
            cu.channel = c.read<int32_t>();
            uint32_t nk = c.read<uint32_t>();
            int width = cu.channel == 0 ? 4 : 3;
            cu.keys.resize(nk);
            for (auto &k : cu.keys) {
                k.time = c.read<float>();
                for (int i = 0; i < width; i++) k.value[i] = c.read<float>();
                for (int i = 0; i < width; i++) k.in[i] = c.read<float>();
                for (int i = 0; i < width; i++) k.out[i] = c.read<float>();
            }
        }
    }
    return true;
}

// ---------------------------------------------------------------- sampling

// Unity stores Hermite tangents per component; interpolate each component and
// renormalise afterwards for rotations.
static float hermite(float t0, float v0, float out0, float t1, float v1,
                     float in1, float t) {
    float dt = t1 - t0;
    if (dt <= 0.0f) return v0;
    float s = (t - t0) / dt, s2 = s * s, s3 = s2 * s;
    return (2 * s3 - 3 * s2 + 1) * v0 + (s3 - 2 * s2 + s) * dt * out0 +
           (-2 * s3 + 3 * s2) * v1 + (s3 - s2) * dt * in1;
}

static void sample_curve(const AnimCurve &cu, float t, float *dst, int width) {
    const auto &keys = cu.keys;
    if (keys.empty()) return;
    if (t <= keys.front().time || keys.size() == 1) {
        for (int i = 0; i < width; i++) dst[i] = keys.front().value[i];
        return;
    }
    if (t >= keys.back().time) {
        for (int i = 0; i < width; i++) dst[i] = keys.back().value[i];
        return;
    }
    size_t lo = 0, hi = keys.size() - 1;
    while (hi - lo > 1) {
        size_t mid = (lo + hi) / 2;
        if (keys[mid].time <= t) lo = mid; else hi = mid;
    }
    for (int i = 0; i < width; i++)
        dst[i] = hermite(keys[lo].time, keys[lo].value[i], keys[lo].out[i],
                         keys[hi].time, keys[hi].value[i], keys[hi].in[i], t);
}

// Evaluate a clip into per-node local transforms, then compose skinning
// matrices. Nodes are stored parents-first, so one forward pass suffices.
// Sample one clip into local TRS arrays, optionally restricted to a subtree.
static void apply_clip(const PlayerAsset &p, const AnimClip *clip, float time,
                       const std::vector<uint8_t> &mask,
                       std::vector<Vec3> &pos, std::vector<std::array<float, 4>> &rot,
                       std::vector<Vec3> &scale) {
    if (!clip) return;
    size_t nn = p.nodes.size();
    // A clip can run backwards - WalkLoop does, at -walkSpeed, while
    // moonwalking - so clip_time goes negative and fmod keeps that sign.
    // Unity wraps a reversed clip round to the end; do the same.
    float t = 0.0f;
    if (clip->duration > 0.0f) {
        t = std::fmod(time, clip->duration);
        if (t < 0.0f) t += clip->duration;
    }
    for (const auto &cu : clip->curves) {
        if (cu.node < 0 || (size_t)cu.node >= nn) continue;
        if (!mask.empty() && !mask[cu.node]) continue;
        if (cu.channel == 0) {
            float v[4];
            sample_curve(cu, t, v, 4);
            float len = std::sqrt(v[0]*v[0] + v[1]*v[1] + v[2]*v[2] + v[3]*v[3]);
            if (len > 1e-6f) for (int i = 0; i < 4; i++) v[i] /= len;
            for (int i = 0; i < 4; i++) rot[cu.node][i] = v[i];
        } else {
            float v[3];
            sample_curve(cu, t, v, 3);
            if (cu.channel == 1) pos[cu.node] = {v[0], v[1], v[2]};
            else scale[cu.node] = {v[0], v[1], v[2]};
        }
    }
}

// Build a mask of a node and all of its descendants. The original masks the
// attack clips to upperBodyTransform (BackUpper_joint) via AddMixingTransform,
// so the legs keep walking while the arms aim.
static std::vector<uint8_t> subtree_mask(const PlayerAsset &p, int root) {
    std::vector<uint8_t> mask(p.nodes.size(), 0);
    if (root < 0 || (size_t)root >= p.nodes.size()) return mask;
    mask[root] = 1;
    for (size_t i = 0; i < p.nodes.size(); i++) {
        int parent = p.nodes[i].parent;
        if (parent >= 0 && (size_t)parent < i && mask[parent]) mask[i] = 1;
    }
    return mask;
}

static int find_node(const PlayerAsset &p, const std::string &name) {
    for (size_t i = 0; i < p.nodes.size(); i++)
        if (p.nodes[i].name == name) return (int)i;
    return -1;
}

static void pose_skeleton(const PlayerAsset &p, const AnimClip *clip, float time,
                          std::vector<Mat4> &node_world, std::vector<Mat4> &skin,
                          const AnimClip *upper_clip = nullptr,
                          float upper_time = 0.0f,
                          const std::vector<uint8_t> *upper_mask = nullptr) {
    size_t nn = p.nodes.size();
    std::vector<Vec3> pos(nn), scale(nn);
    std::vector<std::array<float, 4>> rot(nn);
    for (size_t i = 0; i < nn; i++) {
        pos[i] = p.nodes[i].pos;
        scale[i] = p.nodes[i].scale;
        for (int k = 0; k < 4; k++) rot[i][k] = p.nodes[i].rot[k];
    }

    static const std::vector<uint8_t> no_mask;
    apply_clip(p, clip, time, no_mask, pos, rot, scale);
    if (upper_clip && upper_mask)
        apply_clip(p, upper_clip, upper_time, *upper_mask, pos, rot, scale);

    node_world.resize(nn);
    for (size_t i = 0; i < nn; i++) {
        Mat4 local = mat_trs(pos[i], rot[i].data(), scale[i]);
        // node 0 is the character root: the runtime supplies its transform
        int parent = p.nodes[i].parent;
        node_world[i] = (i == 0 || parent < 0) ? (i == 0 ? mat_identity() : local)
                                               : mat_mul(node_world[parent], local);
    }

    skin.resize(p.bone_node.size());
    for (size_t i = 0; i < p.bone_node.size(); i++) {
        int32_t ni = p.bone_node[i];
        skin[i] = ni >= 0 ? mat_mul(node_world[ni], p.bindpose[i]) : mat_identity();
    }
}
