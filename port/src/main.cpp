// Relapse: Resistance - native PC port.
//
// The original is a Unity 1.0.2 iPhone game. This reimplements it against
// SDL2 + OpenGL 3.3 and consumes only the flat formats produced by
// tools/pack.py, tools/pack_player.py and tools/pack_game.py. Gameplay
// constants are the decompiled originals, baked into the paks.

#include "mathutil.h"
#include "player.h"
#include "gamepak.h"
#include "game.h"
#include "video.h"

#include <cstdio>
#include <cstdlib>
#include <map>

// ---------------------------------------------------------------- level pak

// Level geometry carries the lightmap UV channel (texcoord1) alongside the
// base UVs, so it needs a wider vertex than the shared one.
struct LevelVertex {
    float px, py, pz, nx, ny, nz, u, v, lu, lv;
};

struct Mesh {
    std::string name;
    std::vector<LevelVertex> verts;
    std::vector<uint32_t> indices;
    GLuint vao = 0, vbo = 0, ibo = 0;
};

struct Material {
    std::string name;
    int texture = -1;
    float color[4] = {1, 1, 1, 1};
    int lightmap = -1;      // "Lightmapped/Unlit" second texture
};

struct Node {
    std::string name;
    int mesh = -1, material = -1;
    bool visible = true;
    Mat4 world{};
};

struct Follow {
    float accel_time = 0.2f, max_velocity = 24.0f;
    float target_damping = 1.0f, max_target_damping = 0.1f;
    float min_x = -1e30f, max_x = 1e30f;
    float min_target_x = -1e30f, max_target_x = 1e30f;
};

struct Pak {
    std::vector<Texture> textures;
    std::vector<Mesh> meshes;
    std::vector<Material> materials;
    std::vector<Node> nodes;
    Vec3 player_start{};
    Vec3 camera_offset{};
    Mat4 camera_world{};
    Follow follow;
    EnemySpawn spawn;
    float level_min_x = -1e30f, level_max_x = 1e30f;
    float ambient[4] = {0.2f, 0.2f, 0.2f, 1.0f};   // RenderSettings.m_AmbientLight
    struct SceneLight {
        float pos[3];
        float dir[3];        // Unity lights shine along their local +Z
        float color[3];
        float intensity, range;
        int type;            // 0 spot, 1 directional, 2 point
    };
    std::vector<SceneLight> lights;
    // half_x is the trigger box's real half-extent along world x. The volumes
    // are 10 x 6 x 2 and the elevators they sit on are rotated a quarter turn,
    // so the long side runs down z and this is 1.0, not 5.0.
    struct LevelExit { Vec3 pos; float half_x; std::string scene; };
    std::vector<LevelExit> exits;
    // Solid BoxColliders: world-space x spans the player cannot cross.
    struct Barrier { float lo, hi; };
    std::vector<Barrier> barriers;
    // ElevatorDoorOpener. Node indices rather than names: level 2 has two
    // elevators and both call their doors door1_exit / door2_exit.
    struct Elevator { int32_t left_node, right_node; Vec3 left_pos;
                      float open_distance; Vec3 axis; };
    std::vector<Elevator> elevators;
    EnemyTuning tuning[3];      // patient, doctor, orderly
    // IntroCinematic: baked camera table (position, look-at, up per sample)
    std::vector<float> cine;
    uint32_t cine_rate = 30;
    std::string door_name;
    float door_angle = 70.0f, door_delay = 10.0f, door_damping = 4.0f;

    float cine_duration() const {
        return cine.empty() ? 0.0f : (float)(cine.size() / 9) / (float)cine_rate;
    }
    void cine_at(float t, Vec3 &pos, Vec3 &aim, Vec3 &up) const {
        size_t n = cine.size() / 9;
        if (!n) return;
        float f = t * (float)cine_rate;
        size_t i = (size_t)f;
        if (i >= n - 1) i = n ? n - 1 : 0;
        size_t j = i + 1 < n ? i + 1 : i;
        float a = f - (float)i;
        const float *p0 = &cine[i * 9], *p1 = &cine[j * 9];
        auto mix = [&](int k) {
            return Vec3{p0[k] + (p1[k] - p0[k]) * a,
                        p0[k + 1] + (p1[k + 1] - p0[k + 1]) * a,
                        p0[k + 2] + (p1[k + 2] - p0[k + 2]) * a};
        };
        pos = mix(0); aim = mix(3); up = mix(6);
    }
};

static bool load_pak(const char *path, Pak &out) {
    SDL_RWops *f = SDL_RWFromFile(path, "rb");
    if (!f) { SDL_Log("cannot open %s", path); return false; }
    Sint64 size = SDL_RWsize(f);
    std::vector<uint8_t> data((size_t)size);
    SDL_RWread(f, data.data(), 1, (size_t)size);
    SDL_RWclose(f);

    Cursor c{data.data(), data.data() + data.size()};
    char magic[4];
    c.read_bytes(magic, 4);
    if (std::memcmp(magic, "RRPK", 4) != 0) { SDL_Log("%s: bad magic", path); return false; }
    uint32_t version = c.read<uint32_t>();
    if (version != 15) { SDL_Log("%s: unsupported version %u", path, version); return false; }

    uint32_t n = c.read<uint32_t>();
    out.textures.resize(n);
    for (auto &t : out.textures) {
        t.name = c.read_name();
        t.w = c.read<uint32_t>();
        t.h = c.read<uint32_t>();
        t.rgba.resize((size_t)t.w * t.h * 4);
        c.read_bytes(t.rgba.data(), t.rgba.size());
    }

    n = c.read<uint32_t>();
    out.meshes.resize(n);
    for (auto &m : out.meshes) {
        m.name = c.read_name();
        uint32_t nv = c.read<uint32_t>(), ni = c.read<uint32_t>();
        m.verts.resize(nv);
        c.read_bytes(m.verts.data(), (size_t)nv * sizeof(LevelVertex));
        m.indices.resize(ni);
        c.read_bytes(m.indices.data(), (size_t)ni * 4);
    }

    n = c.read<uint32_t>();
    out.materials.resize(n);
    for (auto &mt : out.materials) {
        mt.name = c.read_name();
        mt.texture = c.read<int32_t>();
        for (int i = 0; i < 4; i++) mt.color[i] = c.read<float>();
        mt.lightmap = c.read<int32_t>();
    }

    n = c.read<uint32_t>();
    out.nodes.resize(n);
    for (auto &nd : out.nodes) {
        nd.name = c.read_name();
        nd.mesh = c.read<int32_t>();
        nd.material = c.read<int32_t>();
        nd.visible = c.read<uint32_t>() != 0;
        for (int i = 0; i < 16; i++) nd.world.m[i] = c.read<float>();
    }

    out.player_start = {c.read<float>(), c.read<float>(), c.read<float>()};
    out.camera_offset = {c.read<float>(), c.read<float>(), c.read<float>()};
    for (int i = 0; i < 16; i++) out.camera_world.m[i] = c.read<float>();
    out.follow.accel_time = c.read<float>();
    out.follow.max_velocity = c.read<float>();
    out.follow.target_damping = c.read<float>();
    out.follow.max_target_damping = c.read<float>();
    out.follow.min_x = c.read<float>();
    out.follow.max_x = c.read<float>();
    out.follow.min_target_x = c.read<float>();
    out.follow.max_target_x = c.read<float>();
    out.spawn.patient_freq = c.read<float>();
    out.spawn.orderly_freq = c.read<float>();
    out.spawn.doctor_freq = c.read<float>();
    out.spawn.min_count = c.read<int32_t>();
    out.spawn.max_count = c.read<int32_t>();
    out.spawn.min_x = c.read<float>();
    out.spawn.max_x = c.read<float>();
    out.spawn.z_plane = c.read<float>();
    out.spawn.progression = c.read<int32_t>();
    out.level_min_x = c.read<float>();
    out.level_max_x = c.read<float>();
    uint32_t nexits = c.read<uint32_t>();
    out.exits.resize(nexits);
    for (auto &e : out.exits) {
        e.pos = {c.read<float>(), c.read<float>(), c.read<float>()};
        e.half_x = c.read<float>();
        e.scene = c.read_name();
    }
    uint32_t nbar = c.read<uint32_t>();
    out.barriers.resize(nbar);
    for (auto &b : out.barriers) { b.lo = c.read<float>(); b.hi = c.read<float>(); }
    uint32_t nelev = c.read<uint32_t>();
    out.elevators.resize(nelev);
    for (auto &el : out.elevators) {
        el.left_node = c.read<int32_t>();
        el.right_node = c.read<int32_t>();
        el.left_pos = {c.read<float>(), c.read<float>(), c.read<float>()};
        el.open_distance = c.read<float>();
        el.axis = {c.read<float>(), c.read<float>(), c.read<float>()};
    }
    for (int i = 0; i < 4; i++) out.ambient[i] = c.read<float>();
    uint32_t nlights = c.read<uint32_t>();
    out.lights.resize(nlights);
    for (auto &L : out.lights) {
        for (int i = 0; i < 3; i++) L.pos[i] = c.read<float>();
        for (int i = 0; i < 3; i++) L.dir[i] = c.read<float>();
        for (int i = 0; i < 3; i++) L.color[i] = c.read<float>();
        L.intensity = c.read<float>();
        L.range = c.read<float>();
        L.type = c.read<int32_t>();
    }
    for (int t = 0; t < 3; t++) {
        out.tuning[t].spot_distance = c.read<float>();
        out.tuning[t].spotted_delay = c.read<float>();
        out.tuning[t].attack_distance = c.read<float>();
        out.tuning[t].max_retreat_time = c.read<float>();
        out.tuning[t].attacks_per_advance = c.read<int32_t>();
        out.tuning[t].walk_speed = c.read<float>();
        out.tuning[t].max_health = c.read<float>();
        out.tuning[t].damage_modifier = c.read<float>();
    }
    out.cine_rate = c.read<uint32_t>();
    uint32_t cine_count = c.read<uint32_t>();
    out.cine.resize((size_t)cine_count * 9);
    if (cine_count) c.read_bytes(out.cine.data(), out.cine.size() * 4);
    out.door_name = c.read_name();
    out.door_angle = c.read<float>();
    out.door_delay = c.read<float>();
    out.door_damping = c.read<float>();
    return true;
}

static void upload_pak(Pak &pak) {
    for (auto &t : pak.textures) upload_texture(t);
    for (auto &m : pak.meshes) {
        glGenVertexArrays(1, &m.vao);
        glBindVertexArray(m.vao);
        glGenBuffers(1, &m.vbo);
        glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
        glBufferData(GL_ARRAY_BUFFER, (ptrdiff_t)(m.verts.size() * sizeof(LevelVertex)),
                     m.verts.data(), GL_STATIC_DRAW);
        glGenBuffers(1, &m.ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (ptrdiff_t)(m.indices.size() * 4),
                     m.indices.data(), GL_STATIC_DRAW);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(LevelVertex), (void *)0);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(LevelVertex), (void *)12);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(LevelVertex), (void *)24);
        glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(LevelVertex), (void *)32);
        for (int i = 0; i < 4; i++) glEnableVertexAttribArray(i);
    }
    glBindVertexArray(0);
}

// ---------------------------------------------------------------- shaders

static const char *STATIC_VS = R"(layout(location=0) in vec3 a_pos;
layout(location=1) in vec3 a_normal;
layout(location=2) in vec2 a_uv;
layout(location=3) in vec2 a_uv1;
uniform mat4 u_viewproj;
uniform mat4 u_model;
out vec3 v_normal;
out vec2 v_uv;
out vec2 v_uv1;
out vec3 v_world;
void main() {
    v_normal = mat3(u_model) * a_normal;
    v_uv = a_uv;
    v_uv1 = a_uv1;
    v_world = (u_model * vec4(a_pos, 1.0)).xyz;
    gl_Position = u_viewproj * u_model * vec4(a_pos, 1.0);
}
)";

static const char *SKIN_VS = R"(layout(location=0) in vec3 a_pos;
layout(location=1) in vec3 a_normal;
layout(location=2) in vec2 a_uv;
layout(location=3) in vec4 a_weights;
layout(location=4) in ivec4 a_bones;
uniform mat4 u_viewproj;
uniform mat4 u_model;
uniform mat4 u_bones[24];
out vec3 v_normal;
out vec2 v_uv;
out vec2 v_uv1;
out vec3 v_world;
void main() {
    mat4 skin = mat4(0.0);
    float total = 0.0;
    for (int i = 0; i < 4; i++) {
        if (a_bones[i] >= 0 && a_weights[i] > 0.0) {
            skin += u_bones[a_bones[i]] * a_weights[i];
            total += a_weights[i];
        }
    }
    if (total <= 0.0) skin = mat4(1.0); else skin /= total;
    v_normal = mat3(u_model) * mat3(skin) * a_normal;
    v_uv = a_uv;
    v_uv1 = a_uv;
    vec4 world = u_model * skin * vec4(a_pos, 1.0);
    v_world = world.xyz;
    gl_Position = u_viewproj * world;
}
)";

// "Lightmapped/Unlit": Lighting Off, lightmap on texcoord1,
//   SetTexture[_LightMap] combine texture * constant
//   SetTexture[_MainTex]  combine texture * previous
// so the result is mainTex * lightmap * colour with no dynamic term at all.
static const char *LIT_FS = R"(in vec3 v_normal;
in vec2 v_uv;
in vec2 v_uv1;
in vec3 v_world;
uniform sampler2D u_tex;
uniform sampler2D u_lightmap;
uniform vec4 u_color;
uniform int u_has_tex;
uniform int u_has_lightmap;
uniform vec4 u_ambient;
uniform int u_light_count;
uniform vec3 u_light_pos[4];
uniform vec3 u_light_dir[4];
uniform int u_light_type[4];
uniform vec3 u_light_color[4];
uniform float u_light_range[4];
uniform float u_exposure;
uniform int u_fullbright;
uniform vec3 u_emission;
out vec4 frag;
void main() {
    vec4 base = u_has_tex != 0 ? texture(u_tex, v_uv) : vec4(0.8, 0.8, 0.8, 1.0);
    base *= u_color;
    if (base.a < 0.02) discard;
    if (u_fullbright != 0) {
        frag = vec4(base.rgb * u_exposure + u_emission, base.a);
    } else if (u_has_lightmap != 0) {
        // Lightmapped/Unlit: mainTex * lightmap, no dynamic lighting.
        // UV1 needs no flip - the extraction flip and the pack flip cancel, so
        // the packed texture is in Unity's own orientation. Confirmed by
        // rendering the lightmap channel alone: unflipped is smooth and
        // coherent, flipped is blotchy with black charts.
        vec3 lm = texture(u_lightmap, v_uv1).rgb;
        frag = vec4(base.rgb * lm * u_exposure + u_emission, base.a);
    } else {
        // Normal-Diffuse / Normal-VertexLit: RenderSettings ambient plus the
        // scene's own lights, rather than an invented hemispheric term.
        vec3 n = normalize(v_normal);
        vec3 lit = u_ambient.rgb;
        for (int i = 0; i < u_light_count; i++) {
            vec3 L;
            float atten = 1.0;
            if (u_light_type[i] == 1) {
                L = -normalize(u_light_dir[i]);       // directional: no falloff
            } else {
                vec3 d = u_light_pos[i] - v_world;
                float dist = length(d);
                L = d / max(dist, 0.0001);
                atten = 1.0 / (1.0 + 25.0 * (dist * dist) /
                               max(u_light_range[i] * u_light_range[i], 0.0001));
                if (dist > u_light_range[i]) atten = 0.0;
            }
            lit += u_light_color[i] * max(dot(n, L), 0.0) * atten;
        }
        frag = vec4(base.rgb * lit * u_exposure + u_emission, base.a);
    }
}
)";

// ---------------------------------------------------------------- player

struct PlayerState {
    Vec3 pos{};
    float velocity_x = 0.0f;   // derived: move_dir * walk_speed
    // ActorController splits movement into an unsigned magnitude and a
    // direction. Only the magnitude is smoothed; direction changes are instant.
    float walk_speed = 0.0f;   // ActorController.velocity
    float walk_accel = 0.0f;   // its SmoothDamp `ref acceleration` state
    float move_dir = 0.0f;     // ActorController.direction, as -1 / 0 / +1
    // MoveLeft/MoveRight/StopMovingLeft/StopMovingRight keep four booleans, and
    // they are not redundant with a signed axis. Pressing right while already
    // holding left parks the old input in wantsToMoveRight and leaves
    // lookDirection alone, so you walk one way while still facing the other -
    // IsMoonWalking - and the walk clip plays in reverse.
    bool moving_left = false, moving_right = false;
    bool wants_left = false, wants_right = false;
    float facing = 1.0f;
    float yaw = 0.0f;
    float ground_y = 0.0f;
    // ActorController.jumping is simply "the up button is down": ShouldJump(true)
    // on touch-down, ShouldJump(false) on touch-up or cancel, and nothing else
    // clears it. Weapon.Attack skips any target whose IsJumping is set, so
    // holding jump is a hold-to-dodge, not a one-shot.
    bool jumping = false;

    float max_walk = 4.0f;
    float accel_time = 0.15f;
    float turn_damping = 10.0f;

    float health = 2.0f;
    int will_power = 0;
    bool dead = false;

    const AnimClip *clip = nullptr;
    float clip_time = 0.0f;
    float clip_speed = 1.0f;   // the punch loop runs at 0.8 in the original
    const AnimClip *upper_clip = nullptr;   // attack overlay, upper body only
    float upper_time = 0.0f;
    bool attacking = false;
    float attack_timer = 0.0f;
    bool attack_applied = false;
    float step_timer = 0.0f;
    int step_side = 0;
    float hurt_flash = 0.0f;
    int weapon = 0;      // 0 fist, 1 handgun, 2 rifle
};

static const char *weapon_suffix(int w) {
    return w == 1 ? "HandGun" : (w == 2 ? "M16" : "");
}

static std::string clip_for(int weapon, const char *base) {
    std::string b = base, suffix = weapon_suffix(weapon);
    if (suffix.empty()) return b;
    size_t at = b.find("Loop");
    if (at == std::string::npos) at = b.find("Start");
    if (at == std::string::npos) at = b.find("End");
    if (at == std::string::npos) at = b.size();
    return b.substr(0, at) + suffix + b.substr(at);
}

static void set_anim(const PlayerAsset &asset, PlayerState &p, const char *base,
                     bool restart = false) {
    const AnimClip *c = asset.find(clip_for(p.weapon, base));
    if (!c) c = asset.find(base);
    if (!c) return;
    if (p.clip != c || restart) {
        p.clip = c;
        p.clip_time = 0.0f;
    }
}

int main(int argc, char **argv) {
    std::string data_dir = "data";
    std::string level_name = "level1";
    const char *shot_path = nullptr;
    float shot_delay = 0.0f;
    int width = 1280, height = 720;
    bool fullscreen = false, free_cam = false, no_audio = false;
    const char *force_anim = nullptr;
    float auto_walk = 0.0f;   // debug: drive the stick right for N seconds
    bool backtrack = false;   // test: walk away from the forward exit
    bool log_input = false;   // name unmapped keys and pad buttons
    float pause_at = -1.0f;   // debug: open the pause screen at this time
    bool auto_attack = false; // debug: swing continuously
    bool skip_menu = false;
    float start_x = 1e30f;   // debug: override the spawn
    bool bot = false;        // --bot: play the game automatically
    bool pacifist = false;   // --pacifist: bot never attacks, to test dying
    bool log_audio = false;  // --log-audio: name every sound as it plays
    float max_time = 0.0f;   // --max-time: give up after N seconds
    const char *shot_dir = nullptr;  // --shot-each: one screenshot per level
    float auto_start = 0.0f; // debug: press PLAY automatically after N seconds
    float master_volume = 1.0f;
    float exposure = 1.0f;    // display calibration knob, not fidelity
    bool fullbright = false;  // L toggles the shipped lighting on/off
    bool widescreen = false;  // the original renders 480x320, i.e. 3:2

    // --exit-guard: what the "MainMenu" exit triggers do. Levels 2-4 carry one
    // at the entrance, so on the original, stepping back into the arrival lift
    // ends the run instantly - and since nothing stores your progress, Play
    // restarts at Level0. This is faithful but easy to do by accident.
    //   off    - original behaviour, leave immediately
    //   prompt - pause and ask first, reusing ShowPauseScreen's own buttons
    //   block  - the trigger becomes a wall; only forward exits work
    enum ExitGuard { EG_OFF, EG_PROMPT, EG_BLOCK };
    ExitGuard exit_guard = EG_PROMPT;
    bool exit_armed = true;   // re-arms once the player steps off the trigger

    for (int i = 1; i < argc; i++) {
        if (!std::strcmp(argv[i], "--screenshot") && i + 1 < argc) shot_path = argv[++i];
        else if (!std::strcmp(argv[i], "--shot-delay") && i + 1 < argc) shot_delay = (float)atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--data") && i + 1 < argc) data_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--level") && i + 1 < argc) level_name = argv[++i];
        else if (!std::strcmp(argv[i], "--fullscreen")) fullscreen = true;
        else if (!std::strcmp(argv[i], "--free-cam")) free_cam = true;
        else if (!std::strcmp(argv[i], "--no-audio")) no_audio = true;
        else if (!std::strcmp(argv[i], "--volume") && i + 1 < argc) master_volume = (float)atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--brightness") && i + 1 < argc) exposure = (float)atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--lighting")) fullbright = false;
        else if (!std::strcmp(argv[i], "--fullbright")) fullbright = true;
        else if (!std::strcmp(argv[i], "--widescreen")) widescreen = true;
        else if (!std::strcmp(argv[i], "--exit-guard") && i + 1 < argc) {
            const char *m = argv[++i];
            exit_guard = !std::strcmp(m, "off")   ? EG_OFF
                       : !std::strcmp(m, "block") ? EG_BLOCK
                                                  : EG_PROMPT;
        }
        else if (!std::strcmp(argv[i], "--anim") && i + 1 < argc) force_anim = argv[++i];
        else if (!std::strcmp(argv[i], "--auto-walk") && i + 1 < argc) auto_walk = (float)atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--auto-attack")) auto_attack = true;
        else if (!std::strcmp(argv[i], "--backtrack")) backtrack = true;
        else if (!std::strcmp(argv[i], "--log-input")) log_input = true;
        else if (!std::strcmp(argv[i], "--pause-at") && i + 1 < argc)
            pause_at = (float)atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--no-menu")) skip_menu = true;
        else if (!std::strcmp(argv[i], "--auto-start") && i + 1 < argc) auto_start = (float)atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--start-x") && i + 1 < argc) start_x = (float)atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--bot")) bot = true;
        else if (!std::strcmp(argv[i], "--pacifist")) { bot = true; pacifist = true; }
        else if (!std::strcmp(argv[i], "--log-audio")) log_audio = true;
        else if (!std::strcmp(argv[i], "--max-time") && i + 1 < argc) max_time = (float)atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--shot-each") && i + 1 < argc) shot_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--width") && i + 1 < argc) width = atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--height") && i + 1 < argc) height = atoi(argv[++i]);
    }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        SDL_Log("SDL_Init: %s", SDL_GetError());
        return 1;
    }
#ifdef RR_GLES
    // GLES 3.0 is the mobile equivalent of the desktop 3.3 core feature set
    // this port uses: VAOs, integer vertex attributes, uniform arrays.
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

#ifdef RR_IOS
    // The panel is the window on a tablet. HIGHDPI asks for the real pixel
    // count rather than 2x-scaled points; SDL_GL_GetDrawableSize reports it
    // either way, and the 3:2 letterbox is computed from that, so this only
    // decides whether the game renders at the panel's resolution or half it.
    fullscreen = true;
    const Uint32 platform_flags = SDL_WINDOW_ALLOW_HIGHDPI;
#else
    const Uint32 platform_flags = 0;
#endif
    Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | platform_flags |
                   (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    SDL_Window *win = SDL_CreateWindow("Relapse: Resistance", SDL_WINDOWPOS_CENTERED,
                                       SDL_WINDOWPOS_CENTERED, width, height, flags);
    if (!win) { SDL_Log("CreateWindow: %s", SDL_GetError()); return 1; }
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx) { SDL_Log("GL context: %s", SDL_GetError()); return 1; }
    if (!load_gl()) return 1;
    SDL_GL_SetSwapInterval(1);
    SDL_GameController *pad = nullptr;
    bool pad_has_x = false;   // false on a TV remote: no separate attack button
#ifdef __ANDROID__
    // an Android TV box reports itself, and it has no touchscreen at all
    const bool tv_mode = SDL_IsAndroidTV() == SDL_TRUE;
#else
    const bool tv_mode = false;
#endif
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i) && !pad) pad = SDL_GameControllerOpen(i);
    if (pad) SDL_Log("gamepad: %s", SDL_GameControllerName(pad));

    GLuint prog_static = link_program(STATIC_VS, LIT_FS);
    GLuint prog_skin = link_program(SKIN_VS, LIT_FS);
    if (!prog_static || !prog_skin) return 1;

    GamePak game;
    bool have_game = load_gamepak((data_dir + "/game.gpak").c_str(), game);
    if (have_game)
        for (auto &a : game.atlases) {
            upload_texture(a.texture);
            // Sprite atlases are drawn screen-aligned and never need mipmaps.
            // Asking for them cost nothing on desktop but left the 1024px
            // atlases sampling black under the emulator's GLES driver.
            glBindTexture(GL_TEXTURE_2D, a.texture.id);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        }

    SpriteBatch sprites;
    sprites.init();

    VideoPak videos;
    bool have_video = load_videopak((data_dir + "/video.vpak").c_str(), videos);
    VideoPlayer player_video;

    Mixer mixer;
    mixer.log_plays = log_audio;
    if (have_game && !no_audio) mixer.init(game.rate);

    PlayerAsset player;
    bool have_player = load_player((data_dir + "/player.ppak").c_str(), player);
    if (have_player) {
        for (auto &t : player.textures) upload_texture(t);
        glGenVertexArrays(1, &player.vao);
        glBindVertexArray(player.vao);
        glGenBuffers(1, &player.vbo);
        glBindBuffer(GL_ARRAY_BUFFER, player.vbo);
        glBufferData(GL_ARRAY_BUFFER, (ptrdiff_t)(player.verts.size() * sizeof(SkinVertex)),
                     player.verts.data(), GL_STATIC_DRAW);
        glGenBuffers(1, &player.ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, player.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (ptrdiff_t)(player.indices.size() * 4),
                     player.indices.data(), GL_STATIC_DRAW);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(SkinVertex), (void *)0);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(SkinVertex), (void *)12);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(SkinVertex), (void *)24);
        glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(SkinVertex), (void *)32);
        glVertexAttribIPointer(4, 4, GL_INT, sizeof(SkinVertex), (void *)48);
        for (int i = 0; i < 5; i++) glEnableVertexAttribArray(i);
        for (auto &a : player.attachments) {
            glGenVertexArrays(1, &a.vao);
            glBindVertexArray(a.vao);
            glGenBuffers(1, &a.vbo);
            glBindBuffer(GL_ARRAY_BUFFER, a.vbo);
            glBufferData(GL_ARRAY_BUFFER, (ptrdiff_t)(a.verts.size() * sizeof(Vertex)),
                         a.verts.data(), GL_STATIC_DRAW);
            glGenBuffers(1, &a.ibo);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, a.ibo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, (ptrdiff_t)(a.indices.size() * 4),
                         a.indices.data(), GL_STATIC_DRAW);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)0);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)12);
            glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)24);
            for (int i = 0; i < 3; i++) glEnableVertexAttribArray(i);
        }
    }
    glBindVertexArray(0);

    // EminemAnimationController masks attack clips to this joint
    std::vector<uint8_t> upper_mask;
    if (have_player) {
        int upper = find_node(player, "BackUpper_joint");
        upper_mask = subtree_mask(player, upper);
        int masked = 0;
        for (auto v : upper_mask) masked += v;
        SDL_Log("upper-body mixing root: node %d (%d of %lu joints)", upper,
                masked, (unsigned long)player.nodes.size());
    }

    float follow_height = 1.77f;   // CameraFollowPoint local y
    if (have_player) {
        int fp = find_node(player, "CameraFollowPoint");
        if (fp >= 0) follow_height = player.nodes[fp].pos.y;
    }

    GameRules rules;
    Rng rng;
    bool in_menu = true;   // set false by --no-menu below
    float menu_time = 0.0f;
    Pak pak;
    PlayerState ps;
    std::vector<Enemy> enemies;        // the pool, 6 per type
    float enemy_spawn_timer = 0.0f;
    float next_enemy_spawn_time = 2.0f;
    WeaponDrop drop;
    bool has_handgun = false, has_rifle = false;
    EnemyAnimSet anim_set[3];
    Vec3 cam{};
    float cam_vel_x = 0.0f;
    Vec3 cam_look{0, 0, 0};      // the follower's rotation, slerped toward the target
    int music_voice = -1;
    bool in_cinematic = false;
    float cine_time = 0.0f;
    // ActorController.MoveToWaypoint: after the cinematic the player walks
    // himself into the room and input is locked until he arrives
    bool walking_to_waypoint = false;
    Vec3 waypoint{0.0f, 0.0f, -3.0f};
    float waypoint_speed = 2.0f;
    float door_angle = 270.0f;      // IntroCinematic resets the door to 270 deg
    // ElevatorDoorOpener, one per elevator that carries the script.
    struct DoorState { bool is_open = false, is_moving = false; float timer = 0.0f;
                       Mat4 left_base{}, right_base{}; };
    std::vector<DoorState> door_states;
    bool pad_skip_prev = false;
    float elapsed = 0.0f;
    float real_elapsed = 0.0f;   // wall clock, for the harness flags
    float forward_dir = 1.0f;     // which way this level progresses
    float level_shot_at = -1.0f;  // when to grab this level's screenshot
    std::string level_shot_name;
    bool bot_finishing = false;
    float bot_finish_at = 0.0f;
    int bot_deaths = 0;
    float bot_death_timer = 0.0f;
    // The bot must not out-press a human: taps are rate limited to roughly
    // what a finger or key can manage, and direction is simply held.
    float bot_attack_cooldown = 0.0f;
    float bot_tap_cooldown = 0.0f;
    float bot_jump_timer = 0.0f;
    // RoomZeroAnimator: the cell's light flickers and the TV screen pulses
    struct RoomZero {
        int room = -1, lights = -1, tv = -1;
        float wait_timer = 0.0f, wait_duration = 4.5f;   // firstFlickerTime
        float flicker_timer = 0.0f;
        int flickers_remaining = 0;
        float skin = 1.0f, light_glow = 1.0f, tv_glow = 0.35f;
        bool active = false;
    } room_zero;
    int door_node = -1;
    Mat4 door_base = mat_identity();

    auto music_for = [](const std::string &lvl) -> const char * {
        if (lvl == "level1") return "level1";
        if (lvl == "level2" || lvl == "level4") return "level2";
        if (lvl == "level3" || lvl == "level5") return "level3";
        return "ambience";
    };

    auto load_level = [&](const std::string &name) -> bool {
        Pak fresh;
        if (!load_pak((data_dir + "/" + name + ".pak").c_str(), fresh)) return false;
        pak = std::move(fresh);
        upload_pak(pak);
        level_name = name;
        ps.pos = pak.player_start;
        if (start_x < 1e29f) ps.pos.x = start_x;
        ps.ground_y = pak.player_start.y;
        ps.velocity_x = 0.0f;
        ps.walk_speed = 0.0f;
        ps.walk_accel = 0.0f;
        ps.move_dir = 0.0f;
        ps.moving_left = ps.moving_right = false;
        ps.wants_left = ps.wants_right = false;
        ps.dead = false;
        ps.jumping = false;               // ResetMovementState
        ps.attacking = false;
        if (have_player) set_anim(player, ps, "Standing", true);
        init_enemy_pool(enemies);          // EnemyManager.Awake, all inactive
        enemy_spawn_timer = 0.0f;
        next_enemy_spawn_time = 2.0f;      // EnemyManager.nextEnemySpawnTime
        drop = WeaponDrop{};
        cam = {pak.camera_world.m[12], pak.camera_world.m[13], pak.camera_world.m[14]};
        cam_vel_x = 0.0f;
        cam_look = {0, 0, 0};
        // levels alternate direction; face whichever exit continues the game
        {
            // Prefer an exit that continues the chain. The last level's exits
            // both return to the menu, so fall back to the one furthest from
            // the spawn - that is the far end of the level, not the way in.
            const Pak::LevelExit *fwd = nullptr;
            for (const auto &e : pak.exits) {
                std::string sc = e.scene;
                for (auto &ch : sc) ch = (char)tolower(ch);
                if (sc.rfind("level", 0) == 0 || sc.empty()) { fwd = &e; break; }
            }
            if (!fwd) {
                float best = -1.0f;
                for (const auto &e : pak.exits) {
                    float d = std::fabs(e.pos.x - ps.pos.x);
                    if (d > best) { best = d; fwd = &e; }
                }
            }
            if (fwd) {
                ps.facing = (fwd->pos.x >= ps.pos.x) ? 1.0f : -1.0f;
                forward_dir = ps.facing;
                ps.yaw = ps.facing > 0 ? 90.0f : -90.0f;
                SDL_Log("  forward exit x=%.1f -> %s (facing %s)", fwd->pos.x,
                        fwd->scene.empty() ? "<next>" : fwd->scene.c_str(),
                        ps.facing > 0 ? "right" : "left");
            }
        }

        in_cinematic = !pak.cine.empty();
        cine_time = 0.0f;
        walking_to_waypoint = false;
        door_angle = 270.0f;
        door_node = -1;
        door_states.assign(pak.elevators.size(), DoorState{});
        for (size_t i = 0; i < pak.elevators.size(); i++) {
            const auto &el = pak.elevators[i];
            if (el.left_node >= 0 && el.left_node < (int)pak.nodes.size())
                door_states[i].left_base = pak.nodes[el.left_node].world;
            if (el.right_node >= 0 && el.right_node < (int)pak.nodes.size())
                door_states[i].right_base = pak.nodes[el.right_node].world;
        }
        for (size_t i = 0; i < pak.nodes.size(); i++)
            if (!pak.door_name.empty() && pak.nodes[i].name == pak.door_name) {
                door_node = (int)i;
                door_base = pak.nodes[i].world;
                break;
            }
        if (shot_dir) {
            level_shot_at = elapsed + 2.0f;
            level_shot_name = name;
        }
        room_zero = RoomZero{};
        for (size_t i = 0; i < pak.nodes.size(); i++) {
            const std::string &n = pak.nodes[i].name;
            if (n == "room0") room_zero.room = (int)i;
            else if (n == "room0_lights") room_zero.lights = (int)i;
            else if (n == "tv_screen1") room_zero.tv = (int)i;
        }
        room_zero.active = room_zero.room >= 0 && room_zero.tv >= 0;
        if (in_cinematic)
            SDL_Log("intro cinematic: %.1fs, door node %d%s", pak.cine_duration(),
                    door_node, room_zero.active ? ", room-zero flicker active" : "");
        if (have_game) {
            for (int i = 0; i < 3; i++) {
                Atlas *a = game.atlas(ENEMY_ATLAS[i]);
                if (!a) continue;
                anim_set[i].idle = count_frames(*a, ANIM_IDLE);
                anim_set[i].walk = count_frames(*a, ANIM_WALK);
                anim_set[i].attack = count_frames(*a, ANIM_ATTACK);
                anim_set[i].fhit = count_frames(*a, ANIM_FHIT);
                anim_set[i].bhit = count_frames(*a, ANIM_BHIT);
                anim_set[i].fdeath = count_frames(*a, ANIM_FDEATH);
                anim_set[i].bdeath = count_frames(*a, ANIM_BDEATH);
            }
            if (music_voice >= 0) mixer.stop(music_voice);
            const Sound *track = game.sound(music_for(name));
            music_voice = mixer.play(track, 0.7f * master_volume, true);
            SDL_Log("music: %s -> %s (voice %d)", music_for(name),
                    track ? "loaded" : "MISSING", music_voice);
        }
        SDL_Log("LEVEL %s at %.1fs: %lu nodes, %lu enemies, %lu exits",
                name.c_str(), elapsed, (unsigned long)pak.nodes.size(),
                (unsigned long)enemies.size(), (unsigned long)pak.exits.size());
        SDL_Log("  spawn x[%.0f, %.0f] %d-%d live, %s",
                pak.spawn.min_x, pak.spawn.max_x, pak.spawn.min_count,
                pak.spawn.max_count,
                pak.spawn.progression == 0 ? "left-to-right" : "right-to-left");
        return true;
    };

    if (skip_menu) in_menu = false;
    if (!load_level(level_name)) return 1;
    // the original opens on the Shady Games splash, then the title screen
    if (have_video && in_menu) {
        SDL_Log("VIDEO shadysplash");
        player_video.start(videos.find("shadysplash"), mixer, 0.9f * master_volume);
    }
    if (have_game && in_menu && !player_video.playing()) {
        if (music_voice >= 0) mixer.stop(music_voice);
        music_voice = mixer.play(game.sound("menu-music-loop"), 0.7f * master_volume, true);
    }

    GLint su_viewproj = glGetUniformLocation(prog_static, "u_viewproj");
    GLint su_model = glGetUniformLocation(prog_static, "u_model");
    GLint su_color = glGetUniformLocation(prog_static, "u_color");
    GLint su_tex = glGetUniformLocation(prog_static, "u_tex");
    GLint su_has_tex = glGetUniformLocation(prog_static, "u_has_tex");
    GLint su_lightmap = glGetUniformLocation(prog_static, "u_lightmap");
    GLint su_has_lm = glGetUniformLocation(prog_static, "u_has_lightmap");
    GLint su_ambient = glGetUniformLocation(prog_static, "u_ambient");
    GLint su_lcount = glGetUniformLocation(prog_static, "u_light_count");
    GLint su_lpos = glGetUniformLocation(prog_static, "u_light_pos");
    GLint su_lcol = glGetUniformLocation(prog_static, "u_light_color");
    GLint su_lrange = glGetUniformLocation(prog_static, "u_light_range");
    GLint su_ldir = glGetUniformLocation(prog_static, "u_light_dir");
    GLint su_ltype = glGetUniformLocation(prog_static, "u_light_type");
    GLint su_exposure = glGetUniformLocation(prog_static, "u_exposure");
    GLint su_fullbright = glGetUniformLocation(prog_static, "u_fullbright");
    GLint su_emission = glGetUniformLocation(prog_static, "u_emission");
    GLint ku_viewproj = glGetUniformLocation(prog_skin, "u_viewproj");
    GLint ku_model = glGetUniformLocation(prog_skin, "u_model");
    GLint ku_color = glGetUniformLocation(prog_skin, "u_color");
    GLint ku_tex = glGetUniformLocation(prog_skin, "u_tex");
    GLint ku_has_tex = glGetUniformLocation(prog_skin, "u_has_tex");
    GLint ku_bones = glGetUniformLocation(prog_skin, "u_bones");
    GLint ku_ambient = glGetUniformLocation(prog_skin, "u_ambient");
    GLint ku_lcount = glGetUniformLocation(prog_skin, "u_light_count");
    GLint ku_lpos = glGetUniformLocation(prog_skin, "u_light_pos");
    GLint ku_lcol = glGetUniformLocation(prog_skin, "u_light_color");
    GLint ku_lrange = glGetUniformLocation(prog_skin, "u_light_range");
    GLint ku_ldir = glGetUniformLocation(prog_skin, "u_light_dir");
    GLint ku_ltype = glGetUniformLocation(prog_skin, "u_light_type");
    GLint ku_exposure = glGetUniformLocation(prog_skin, "u_exposure");
    GLint ku_fullbright = glGetUniformLocation(prog_skin, "u_fullbright");
    GLint ku_emission = glGetUniformLocation(prog_skin, "u_emission");
    GLint ku_has_lm2 = glGetUniformLocation(prog_skin, "u_has_lightmap");

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    // Backface culling matters: the follow camera legitimately sits outside the
    // room, and the original relies on the near wall being culled away. The
    // clip-space X flip that corrects Unity's handedness reverses winding, so
    // front faces are clockwise here.
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CW);

    // Touch input: the original is a touch game, and its button rects are the
    // ones GameController lays out. Fingers are tracked individually so
    // releasing one does not cancel another.
    enum TouchButton { TB_NONE, TB_LEFT, TB_RIGHT, TB_UP, TB_ATTACK, TB_PAUSE,
                       TB_PLAY, TB_RESUME, TB_MAIN_MENU };
    struct HudRect { TouchButton id; float x, y, w, h; };
    static const HudRect HUD_BUTTONS[] = {
        {TB_LEFT,   10.25f, 266.25f,  44.0f, 44.0f},
        {TB_UP,     75.25f, 266.50f,  44.0f, 44.0f},
        {TB_RIGHT, 140.25f, 266.25f,  44.0f, 44.0f},
        {TB_ATTACK,367.25f, 266.25f, 103.0f, 41.0f},
        {TB_PAUSE, 196.00f,  -0.25f,  89.0f, 31.0f},
    };
    // ShowPauseScreen's own layout, at GameController's coordinates.
    static const HudRect PAUSE_BUTTONS[] = {
        {TB_MAIN_MENU, 204.25f, 150.25f, 72.0f, 16.0f},
        {TB_RESUME,    214.25f, 200.25f, 52.0f, 16.0f},
    };
    bool paused = false;
    std::map<SDL_FingerID, TouchButton> fingers;
    int viewport[4] = {0, 0, width, height};

    std::vector<Mat4> node_world, skin;
    bool running = true, mouse_look = false;
    float free_yaw = 90.0f, free_pitch = 0.0f;
    Uint64 prev = SDL_GetPerformanceCounter();
    float heart_timer = 0.0f, hud_alpha = 1.0f;
    bool heart_big = false;

    while (running) {
        Uint64 now = SDL_GetPerformanceCounter();
        float dt = (float)((now - prev) / (double)SDL_GetPerformanceFrequency());
        prev = now;
        if (dt > 0.1f) dt = 0.1f;
        // Time.time does not advance while timeScale is 0, so `elapsed` is game
        // time and freezes with the pause screen up. The harness clocks have to
        // be wall time or a paused run would never time out or take its shot.
        real_elapsed += dt;
        if (paused) dt = 0.0f;      // Time.timeScale = 0
        elapsed += dt;
        if (max_time > 0.0f && real_elapsed > max_time) {
            SDL_Log("BOT: TIMEOUT after %.1fs", elapsed);
            running = false;
        }

        SDL_GL_GetDrawableSize(win, &width, &height);
        {
            int vx = 0, vy = 0, vw = width, vh = height;
            if (!widescreen) {
                const float target = 480.0f / 320.0f;
                float a = (float)width / (float)(height ? height : 1);
                if (a > target) { vw = (int)(height * target); vx = (width - vw) / 2; }
                else { vh = (int)(width / target); vy = (height - vh) / 2; }
            }
            viewport[0] = vx; viewport[1] = vy; viewport[2] = vw; viewport[3] = vh;
        }

        // window-normalised finger position -> HUD space, or TB_NONE
        auto touch_hit = [&](float nx, float ny, bool menu) {
            float px = nx * (float)width - (float)viewport[0];
            float py = ny * (float)height - (float)viewport[1];
            float hx = px / (float)viewport[2] * 480.0f;
            float hy = py / (float)viewport[3] * 320.0f;
            if (menu) {
                if (hx >= 191.0f && hx <= 191.0f + 98.0f &&
                    hy >= 210.0f && hy <= 210.0f + 58.0f) return TB_PLAY;
                return TB_NONE;
            }
            if (paused) {
                for (const auto &b : PAUSE_BUTTONS)
                    if (hx >= b.x - 8.0f && hx <= b.x + b.w + 8.0f &&
                        hy >= b.y - 8.0f && hy <= b.y + b.h + 8.0f) return b.id;
            }
            for (const auto &b : HUD_BUTTONS) {
                // a little slop, since fingers are bigger than 44 px
                if (hx >= b.x - 8.0f && hx <= b.x + b.w + 8.0f &&
                    hy >= b.y - 8.0f && hy <= b.y + b.h + 8.0f) return b.id;
            }
            return TB_NONE;
        };

        SDL_Event e;
        bool attack_pressed = false, restart = false, start_pressed = false;
        bool relapsed = false;      // the death screen's Try Again, not a reload
        bool pause_pressed = false, resume_pressed = false, to_main_menu = false;
        bool jump_pressed = false;   // edge-triggered, for tapped Up on a remote
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = false;
            else if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                SDL_Keycode k = e.key.keysym.sym;
                // --log-input: name what a device actually sends, so an
                // unfamiliar remote or pad can be mapped from its own log
                if (log_input)
                    SDL_Log("INPUT key %s (scancode %d)", SDL_GetKeyName(k),
                            (int)e.key.keysym.scancode);
                if (k == SDLK_ESCAPE) running = false;
                else if (k == SDLK_F1) free_cam = !free_cam;
                else if (k == SDLK_l) {
                    fullbright = !fullbright;
                    SDL_Log("lighting: %s", fullbright ? "OFF (fullbright)"
                                                       : "ON (lightmaps + scene lights)");
                }
                else if (k == SDLK_TAB) {
                    for (int step = 0; step < 3; step++) {
                        ps.weapon = (ps.weapon + 1) % 3;
                        if (ps.weapon == 0 || (ps.weapon == 1 && has_handgun) ||
                            (ps.weapon == 2 && has_rifle)) break;
                    }
                }
                else if (k == SDLK_1) ps.weapon = 0;
                else if (k == SDLK_2 && has_handgun) ps.weapon = 1;
                else if (k == SDLK_3 && has_rifle) ps.weapon = 2;
                else if (k == SDLK_LCTRL || k == SDLK_f) attack_pressed = true;
                // A TV remote is a direction ring and a centre click, so the
                // two buttons it can spare are Down and OK. Both punch; OK also
                // confirms at the title and skips a video. SDL reports a centre
                // press as SELECT on the key path and as A on the pad path, and
                // the Shield can use either, so both are mapped.
                else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SELECT) {
                    start_pressed = true;
                    attack_pressed = true;
                }
                else if (k == SDLK_DOWN) attack_pressed = true;
                // Up is polled as a held direction for a keyboard, but on a
                // remote it gets tapped, and a tap can begin and end inside one
                // frame - so honour the keypress itself as well.
                else if (k == SDLK_UP) jump_pressed = true;
                else if (k == SDLK_AC_BACK) running = false;
                else if (k == SDLK_r) restart = true;   // debug: this level again
                else if (k == SDLK_p) pause_pressed = true;
                else if (k == SDLK_n) {          // debug: skip to the next level
                    for (const auto &ex : pak.exits) {
                        std::string next = ex.scene;
                        for (auto &ch : next) ch = (char)tolower(ch);
                        if (next.rfind("level", 0) == 0) { load_level(next); break; }
                    }
                }
            } else if (log_input && e.type == SDL_JOYBUTTONDOWN) {
                SDL_Log("INPUT joystick %d button %d",
                        (int)e.jbutton.which, (int)e.jbutton.button);
            } else if (log_input && e.type == SDL_JOYHATMOTION) {
                SDL_Log("INPUT joystick %d hat %d value %d", (int)e.jhat.which,
                        (int)e.jhat.hat, (int)e.jhat.value);
            } else if (e.type == SDL_JOYDEVICEADDED) {
                SDL_Log("INPUT joystick added: %s (%s a game controller)",
                        SDL_JoystickNameForIndex(e.jdevice.which)
                            ? SDL_JoystickNameForIndex(e.jdevice.which) : "?",
                        SDL_IsGameController(e.jdevice.which) ? "is" : "is NOT");
            } else if (e.type == SDL_CONTROLLERDEVICEADDED) {
                // An Android TV box enumerates several "controllers" that are
                // really remotes and service endpoints, so first-come is the
                // wrong pick: prefer one with a full face-button set, and let a
                // real pad plugged in later take over from a remote.
                SDL_GameController *cand = SDL_GameControllerOpen(e.cdevice.which);
                bool cand_has_x = cand && SDL_GameControllerHasButton(
                                              cand, SDL_CONTROLLER_BUTTON_X);
                if (cand && pad && (pad_has_x || !cand_has_x)) {
                    SDL_GameControllerClose(cand);      // keep what we have
                    cand = nullptr;
                }
                if (cand) {
                    if (pad) SDL_GameControllerClose(pad);
                    pad = cand;
                    pad_has_x = cand_has_x;
                    {
                        SDL_Log("gamepad connected: %s", SDL_GameControllerName(pad));
                        // a TV remote arrives as a controller too, but with far
                        // fewer buttons - which ones decide how it can be played
                        static const struct { SDL_GameControllerButton b; const char *n; }
                            probe[] = {{SDL_CONTROLLER_BUTTON_A, "A"},
                                       {SDL_CONTROLLER_BUTTON_B, "B"},
                                       {SDL_CONTROLLER_BUTTON_X, "X"},
                                       {SDL_CONTROLLER_BUTTON_Y, "Y"},
                                       {SDL_CONTROLLER_BUTTON_START, "START"},
                                       {SDL_CONTROLLER_BUTTON_BACK, "BACK"},
                                       {SDL_CONTROLLER_BUTTON_DPAD_LEFT, "DPAD_LEFT"},
                                       {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, "DPAD_RIGHT"},
                                       {SDL_CONTROLLER_BUTTON_DPAD_UP, "DPAD_UP"}};
                        std::string have;
                        for (const auto &p : probe)
                            if (SDL_GameControllerHasButton(pad, p.b))
                                have += std::string(have.empty() ? "" : " ") + p.n;
                        SDL_Log("gamepad buttons: %s",
                                have.empty() ? "(none)" : have.c_str());
                    }
                }
            } else if (e.type == SDL_CONTROLLERDEVICEREMOVED) {
                if (pad && e.cdevice.which ==
                        SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad))) {
                    SDL_GameControllerClose(pad);
                    pad = nullptr;
                    pad_has_x = false;
                }
            } else if (e.type == SDL_CONTROLLERBUTTONDOWN) {
                Uint8 b = e.cbutton.button;
                if (log_input)
                    SDL_Log("INPUT pad button %s", SDL_GameControllerGetStringForButton(
                                (SDL_GameControllerButton)b));
                if (b == SDL_CONTROLLER_BUTTON_X) attack_pressed = true;
                else if (b == SDL_CONTROLLER_BUTTON_DPAD_DOWN) attack_pressed = true;
                else if (b == SDL_CONTROLLER_BUTTON_A) {
                    if (in_menu) start_pressed = true;
                    // On a pad, A is jump and X is the punch. A remote has no X
                    // at all, so there A has to be the punch instead - it is the
                    // only action button the device has.
                    else if (!pad_has_x) attack_pressed = true;
                }
                else if (b == SDL_CONTROLLER_BUTTON_Y) {
                    for (int step = 0; step < 3; step++) {
                        ps.weapon = (ps.weapon + 1) % 3;
                        if (ps.weapon == 0 || (ps.weapon == 1 && has_handgun) ||
                            (ps.weapon == 2 && has_rifle)) break;
                    }
                }
                else if (b == SDL_CONTROLLER_BUTTON_START) running = false;
                else if (b == SDL_CONTROLLER_BUTTON_BACK) restart = true;
                else if (b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) {
                    fullbright = !fullbright;
                    SDL_Log("lighting: %s", fullbright ? "OFF (fullbright)"
                                                       : "ON (lightmaps + scene lights)");
                }
            } else if (e.type == SDL_FINGERDOWN || e.type == SDL_FINGERMOTION) {
                TouchButton b = touch_hit(e.tfinger.x, e.tfinger.y, in_menu);
                fingers[e.tfinger.fingerId] = b;
                if (e.type == SDL_FINGERDOWN) {
                    if (in_menu && b == TB_PLAY) start_pressed = true;
                    else if (!in_menu && b == TB_ATTACK) attack_pressed = true;
                    if (player_video.playing()) start_pressed = true;   // tap skips
                }
            } else if (e.type == SDL_FINGERUP) {
                // OnTouchUp is where the pause screen's buttons act
                auto it = fingers.find(e.tfinger.fingerId);
                if (it != fingers.end() && !in_menu) {
                    if (it->second == TB_PAUSE) pause_pressed = true;
                    else if (it->second == TB_RESUME) resume_pressed = true;
                    else if (it->second == TB_MAIN_MENU) to_main_menu = true;
                }
                fingers.erase(e.tfinger.fingerId);
            } else if (e.type == SDL_MOUSEBUTTONDOWN && free_cam) {
                mouse_look = true;
                SDL_SetRelativeMouseMode(SDL_TRUE);
            } else if (e.type == SDL_MOUSEBUTTONUP) {
                mouse_look = false;
                SDL_SetRelativeMouseMode(SDL_FALSE);
            } else if (e.type == SDL_MOUSEMOTION && mouse_look) {
                free_yaw += e.motion.xrel * 0.15f;
                free_pitch = std::fmax(-89.0f, std::fmin(89.0f,
                                       free_pitch - e.motion.yrel * 0.15f));
            }
        }

        // --bot: decide intent before the video/menu/restart handlers read it
        if (bot && bot_finishing) {
            // the run is over: let the ending video play out, then stop
            if (!player_video.playing() && elapsed > bot_finish_at) {
                SDL_Log("BOT: ending watched, stopping");
                running = false;
            }
            if (bot_finish_at <= 0.0f) bot_finish_at = elapsed + 3.0f;
        } else if (bot) {
            bot_attack_cooldown -= dt;
            bot_tap_cooldown -= dt;
            if (player_video.playing() || in_menu) {
                if (bot_tap_cooldown <= 0.0f) {       // one tap, not a hold
                    start_pressed = true;
                    bot_tap_cooldown = 0.6f;
                }
            } else if (ps.dead) {
                bot_death_timer += dt;
                if (bot_death_timer > 1.5f) {
                    bot_deaths++;
                    bot_death_timer = 0.0f;
                    relapsed = true;          // taps Try Again
                    SDL_Log("BOT: died, restarting (%d)", bot_deaths);
                }
            } else if (!pacifist && !in_cinematic && !walking_to_waypoint
                       && !ps.attacking && bot_attack_cooldown <= 0.0f) {
                for (const auto &en : enemies) {
                    if (!en.in_use || !en.alive || en.state == MS_DEAD) continue;
                    float d = (en.pos.x - ps.pos.x) * forward_dir;
                    if (d > 0.0f && d < 2.0f) {
                        attack_pressed = true;
                        bot_attack_cooldown = 0.35f;  // ~3 presses a second
                        break;
                    }
                }
            }
        }

        // The death screen's Try Again is not a level restart. It does
        //   PlayerPrefs PlayerHealth = 2, PlayerWillPowerPoints = 0,
        //   PlayerWeapons = 0; Application.LoadLevel("Level0")
        // so relapsing costs the whole run, weapons included, and drops you
        // back in the cell. R still just reloads the level you are on.
        if (relapsed) {
            ps.health = rules.player_max_health;
            ps.will_power = 0;
            has_handgun = has_rifle = false;
            ps.weapon = 0;
            SDL_Log("RELAPSED: back to level0 with nothing");
            start_x = 1e30f;
            load_level("level0");
        } else if (restart) {
            ps.health = rules.player_max_health;
            ps.will_power = 0;
            load_level(level_name);
        }

        // Pause, as GameController does it. The pause button only *enters* the
        // pause screen: OnTouchUp unpauses on it solely when a cinematic is
        // running, so otherwise you leave via Resume or Main Menu. Death
        // suppresses the button entirely.
        if (pause_at > 0.0f && real_elapsed >= pause_at && !paused && !in_menu) {
            pause_at = -1.0f;
            pause_pressed = true;
        }
        if (pause_pressed && !in_menu && !ps.dead) {
            if (!paused) paused = true;
            else if (in_cinematic) paused = false;
        }
        if (paused && resume_pressed) paused = false;
        if (paused && to_main_menu) {
            paused = false;
            in_menu = true;
            menu_time = 0.0f;
            if (music_voice >= 0) mixer.stop(music_voice);
            if (have_game)
                music_voice = mixer.play(game.sound("menu-music-loop"),
                                         0.7f * master_volume, true);
        }
        if (in_menu || ps.dead) paused = false;

        const Uint8 *keys = SDL_GetKeyboardState(nullptr);

        float axis = 0.0f;
        bool jump_held = false;
        if (keys[SDL_SCANCODE_LEFT] || keys[SDL_SCANCODE_A]) axis -= 1.0f;
        if (keys[SDL_SCANCODE_RIGHT] || keys[SDL_SCANCODE_D]) axis += 1.0f;
        if (jump_pressed || keys[SDL_SCANCODE_SPACE] || keys[SDL_SCANCODE_UP] ||
            keys[SDL_SCANCODE_W])
            jump_held = true;
        bool touch_left = false, touch_right = false, touch_up = false, touch_attack = false;
        for (const auto &f : fingers) {
            if (f.second == TB_LEFT) touch_left = true;
            else if (f.second == TB_RIGHT) touch_right = true;
            else if (f.second == TB_UP) touch_up = true;
            else if (f.second == TB_ATTACK) touch_attack = true;
        }
        if (touch_left) axis -= 1.0f;
        if (touch_right) axis += 1.0f;
        if (touch_up) jump_held = true;
        if (touch_attack && !ps.attacking) attack_pressed = true;

        if (pad) {
            float ax = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX) / 32767.0f;
            if (std::fabs(ax) > 0.25f) axis += ax;
            if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) axis -= 1.0f;
            if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) axis += 1.0f;
            if (pad_has_x && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A))
                jump_held = true;
            if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP))
                jump_held = true;
        }
        if (player_video.playing()) {
            bool skip = start_pressed || attack_pressed || keys[SDL_SCANCODE_SPACE] ||
                        keys[SDL_SCANCODE_RETURN] || keys[SDL_SCANCODE_ESCAPE] ||
                        (pad && (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A) ||
                                 SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START)));
            if (!player_video.update(dt) || skip) {
                player_video.stop(mixer);
                if (have_game && in_menu) {
                    if (music_voice >= 0) mixer.stop(music_voice);
                    music_voice = mixer.play(game.sound("menu-music-loop"),
                                             0.7f * master_volume, true);
                }
            }
            start_pressed = attack_pressed = false;
        }

        if (in_cinematic) {
            cine_time += dt;
            // Only a deliberate, fresh press skips: level-triggered pad reads
            // meant a button still held from the menu killed the cinematic
            // immediately, and a short guard stops carried-over input too.
            bool pad_skip_now = pad && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START);
            bool pad_skip_edge = pad_skip_now && !pad_skip_prev;
            pad_skip_prev = pad_skip_now;
            bool skip = cine_time > 0.75f &&
                        (start_pressed || attack_pressed || pad_skip_edge);
            // door swings from 270 toward doorOpenAngle once the delay elapses
            if (cine_time >= pak.door_delay) {
                float target = pak.door_angle, delta = target - door_angle;
                while (delta > 180.0f) delta -= 360.0f;
                while (delta < -180.0f) delta += 360.0f;
                door_angle += delta * std::fmin(1.0f, pak.door_damping * dt);
            }
            if (skip)
                SDL_Log("cinematic skipped at %.2fs (start=%d attack=%d)",
                        cine_time, (int)start_pressed, (int)attack_pressed);
            if (cine_time >= pak.cine_duration() || skip) {
                // hand over where the camera ended, facing its target
                Vec3 p{}, aim{}, up{};
                pak.cine_at(pak.cine_duration(), p, aim, up);
                ps.pos.x = p.x;
                ps.pos.z = p.z;
                ps.facing = (waypoint.x - p.x) >= 0.0f ? 1.0f : -1.0f;
                ps.yaw = ps.facing > 0 ? 90.0f : -90.0f;
                cam.x = p.x;
                in_cinematic = false;
                walking_to_waypoint = true;   // scripted walk-in
                start_pressed = attack_pressed = false;
            }
            axis = 0.0f;
        }

        if (in_menu) {
            menu_time += dt;
            bool pad_start = !player_video.playing() && pad &&
                             (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A) ||
                                     SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START));
            bool auto_go = auto_start > 0.0f && elapsed >= auto_start;
            if (!player_video.playing() &&
                (auto_go || start_pressed || attack_pressed || pad_start ||
                 keys[SDL_SCANCODE_SPACE] || keys[SDL_SCANCODE_RETURN])) {
                SDL_Log("PLAY pressed at %.1fs", elapsed);
                in_menu = false;
                ps.health = rules.player_max_health;
                ps.will_power = 0;
                has_handgun = has_rifle = false;
                ps.weapon = 0;
                load_level("level0");
                if (have_game) mixer.play(game.sound("select1"), 0.7f);
            }
            axis = 0.0f;
        }
        if (bot && !in_menu && !in_cinematic && !walking_to_waypoint && !ps.dead) {
            axis = forward_dir;                       // advance by default
            // Stand and fight while something is in reach. The player walks at
            // 4.0 and enemies at 1.25-1.5, so a bot that only ever advances
            // trades one or two punches with each enemy and leaves it alive.
            // That was survivable while the fist wrongly did 1.25 and killed
            // in one hit; against the real 0.25 it means nothing ever dies.
            // A person stops to fight, so the bot has to as well - otherwise
            // "a pass means a person can do the same" stops being true.
            for (const auto &en : enemies) {
                if (!en.in_use || !en.alive || en.state == MS_DEAD) continue;
                float d = (en.pos.x - ps.pos.x) * forward_dir;
                if (d > 0.0f && d < rules.fist_range) { axis = 0.0f; break; }
            }
            // jumping does not help you win; it is here purely so the jump
            // path and its sound get exercised a couple of times per level
            bot_jump_timer += dt;
            if (bot_jump_timer > 18.0f) {
                bot_jump_timer = 0.0f;
                jump_held = true;
            }
        }
        if (auto_walk > 0.0f && elapsed < auto_walk) axis = ps.facing;
        // walk back out the way we came in, to reach the entrance trigger
        if (backtrack && !in_menu && !in_cinematic) axis = -forward_dir;
        if (auto_attack && !in_menu && std::fmod(elapsed, 0.6f) < 0.02f)
            attack_pressed = true;
        axis = std::fmax(-1.0f, std::fmin(1.0f, axis));
        if (free_cam || ps.dead || in_menu || in_cinematic) axis = 0.0f;

        if (walking_to_waypoint) {
            axis = 0.0f;                       // MoveLeft/MoveRight are refused
            Vec3 d{waypoint.x - ps.pos.x, 0.0f, waypoint.z - ps.pos.z};
            float len = std::sqrt(d.x * d.x + d.z * d.z);
            if (len < 0.15f) {
                walking_to_waypoint = false;
                ps.velocity_x = 0.0f;
            } else {
                float step = waypoint_speed * dt;
                ps.pos.x += d.x / len * step;
                ps.pos.z += d.z / len * step;
                ps.velocity_x = (d.x / len) * waypoint_speed;
                ps.facing = d.x >= 0.0f ? 1.0f : -1.0f;
            }
        }

        // ---- player
        // ActorController keeps an unsigned speed and a separate direction
        // vector, and smooths only the speed. MoveLeft/MoveRight set direction
        // instantly, so a reversal happens at whatever speed is already built
        // up; StopMovingLeft/Right set it to zero, so releasing the key stops
        // you dead however fast you were going. The smoothing is
        // Mathf.SmoothDamp with maxWalkVelocityAccelerationTime and no speed
        // cap - an exponential approach, not the linear ramp this used to be.
        if (!walking_to_waypoint) {
            // ActorController's four entry points, driven off held inputs.
            bool want_left = axis < -0.1f, want_right = axis > 0.1f;
            if (ps.dead) want_left = want_right = false;
            if (want_left && !ps.moving_left) {              // MoveLeft
                ps.move_dir = -1.0f;
                ps.moving_left = true;
                if (ps.moving_right) { ps.wants_right = true; ps.moving_right = false; }
                else ps.facing = -1.0f;
            }
            if (want_right && !ps.moving_right) {            // MoveRight
                ps.move_dir = 1.0f;
                ps.moving_right = true;
                if (ps.moving_left) { ps.wants_left = true; ps.moving_left = false; }
                else ps.facing = 1.0f;
            }
            if (!want_left && ps.moving_left) {              // StopMovingLeft
                if (ps.wants_right) {
                    ps.move_dir = 1.0f; ps.facing = 1.0f;
                    ps.wants_right = false; ps.moving_right = true;
                } else ps.move_dir = 0.0f;
                ps.moving_left = false;
            }
            if (!want_left) ps.wants_left = false;
            if (!want_right && ps.moving_right) {            // StopMovingRight
                if (ps.wants_left) {
                    ps.move_dir = -1.0f; ps.facing = -1.0f;
                    ps.wants_left = false; ps.moving_left = true;
                } else ps.move_dir = 0.0f;
                ps.moving_right = false;
            }
            if (!want_right) ps.wants_right = false;

            bool is_moving = ps.moving_left || ps.moving_right;
            ps.walk_speed = smooth_damp(ps.walk_speed,
                                        is_moving ? ps.max_walk : 0.0f,
                                        ps.walk_accel, ps.accel_time, 1e30f, dt);
            ps.velocity_x = ps.move_dir * ps.walk_speed;
            ps.pos.x += ps.velocity_x * dt;
        }
        // What confines the player is collision, and it is never the camera:
        // minTargetX/maxTargetX bound the follower's look-at and are narrower
        // than the level exits on every level, so using them here meant the
        // clamp had to be re-widened to reach each exit, which then let you
        // walk to both ends of everything. The level's geometry extent is the
        // backstop; the real bounds are the solid BoxColliders and, in
        // practice, the exit triggers themselves - which is why level 1, the
        // only level without an exit behind the spawn, is also the only one
        // carrying a LeftBarrier.
        float walk_min = pak.level_min_x + 1.0f;
        float walk_max = pak.level_max_x - 1.0f;
        for (const auto &b : pak.barriers) {
            if (b.hi <= ps.pos.x) walk_min = std::fmax(walk_min, b.hi);
            if (b.lo >= ps.pos.x) walk_max = std::fmin(walk_max, b.lo);
        }
        if (walk_max < walk_min) walk_max = walk_min;
        ps.pos.x = std::fmax(walk_min, std::fmin(walk_max, ps.pos.x));

        float want_yaw = ps.facing > 0 ? 90.0f : -90.0f;
        float dyaw = want_yaw - ps.yaw;
        while (dyaw > 180.0f) dyaw -= 360.0f;
        while (dyaw < -180.0f) dyaw += 360.0f;
        ps.yaw += dyaw * std::fmin(1.0f, ps.turn_damping * dt);

        // ShouldJump(true) on the way down plays the clip once and raises the
        // flag; ShouldJump(false) on release lowers it. So the sound fires per
        // press, not per landing, and the flag tracks the button.
        bool want_jump = jump_held && !ps.dead;
        if (want_jump && !ps.jumping) {
            SDL_Log("JUMP");
            if (have_game) mixer.play(game.sound("jump"), 0.6f);
        }
        ps.jumping = want_jump;
        // There is no vertical motion to apply. ActorController.Update ends
        // with, unconditionally and every frame,
        //     transform.position = new Vector3(position.x, 0f, clampedZPlane)
        // so the actor is pinned to the floor, and ShouldJump does nothing but
        // raise the flag and play the clip. The jump is an animation and a
        // sound; what it is *for* is Weapon.Attack skipping a target that
        // IsJumping. The port used to fly a 5.2/-14.0 ballistic arc here, which
        // was invented whole.
        ps.pos.y = ps.ground_y;

        // footsteps track walking speed
        if (std::fabs(ps.velocity_x) > 0.5f && have_game && !ps.dead) {
            ps.step_timer -= dt * std::fabs(ps.velocity_x) / ps.max_walk;
            if (ps.step_timer <= 0.0f) {
                ps.step_timer = 0.32f;
                ps.step_side ^= 1;
                mixer.play(game.sound(ps.step_side ? "em-walk-left-step"
                                                   : "em-walk-right-step"), 0.5f);
            }
        }

        if (attack_pressed && !ps.attacking && !ps.dead && !in_menu && !in_cinematic) {
            ps.attacking = true;
            ps.attack_timer = 0.0f;
            ps.attack_applied = false;
            // EminemAnimationController.Attack() cross-fades straight to the
            // *loop* clip. The matching Start clip is never played at all: it
            // is assigned only so its length can be read as the ready time.
            // Playing it instead shows the wind-up pose, which reads as a
            // guard rather than a punch.
            if (have_player)
                set_anim(player, ps, ps.weapon == 0 ? "PunchLoopRight" : "M16Loop", true);
            if (have_game) {
                const char *s = ps.weapon == 0 ? "punch1"
                              : (ps.weapon == 1 ? "9mm-single" : "m16-single");
                if (ps.weapon == 0) {
                    const char *set[3] = {"punch1", "punch2", "punch3"};
                    s = set[rng.next() % 3];
                }
                mixer.play(game.sound(s), 0.8f);
            }
        }
        if (ps.attacking) {
            ps.attack_timer += dt;
            // case 0 falls straight through to case 1, so a fresh attack lands
            // at once; only a follow-up waits currentAttackReadyTime first
            if (!ps.attack_applied && ps.attack_timer >= 0.0f) {
                ps.attack_applied = true;
                float dmg, range;
                switch (ps.weapon) {
                    case 1:  dmg = rules.gun_damage;   range = rules.gun_range;   break;
                    case 2:  dmg = rules.rifle_damage; range = rules.rifle_range; break;
                    default: dmg = rules.fist_damage;  range = rules.fist_range;  break;
                }
                // Weapon.Attack is a single Physics.Raycast down the facing
                // direction: it damages the nearest actor within the weapon's
                // effectiveRange and nothing behind it. Guns do not pierce.
                Enemy *target = nullptr;
                float best = range;
                for (auto &en : enemies) {
                    if (!en.in_use || !en.alive || en.state == MS_DEAD) continue;
                    float d = en.pos.x - ps.pos.x;
                    if (d * ps.facing < 0.0f) continue;         // behind us
                    if (std::fabs(d) > best) continue;
                    best = std::fabs(d);
                    target = &en;
                }
                if (target) {
                    Enemy &en = *target;
                    float d = en.pos.x - ps.pos.x;
                    en.health -= dmg;
                    en.hit_from_front = (en.facing * d) < 0.0f;
                    if (en.health <= 0.0f) {
                        en.state = MS_DEAD;
                        en.anim_time = 0.0f;
                        en.state_timer = 0.0f;
                        // AttackSucceeded awards by type: patient 25, the other
                        // two 50 apiece. 0 patient, 1 doctor, 2 orderly.
                        ps.will_power += en.type == 0 ? rules.award_patient
                                       : (en.type == 1 ? rules.award_doctor
                                                       : rules.award_orderly);
                        if (have_game)
                            mixer.play(game.sound(en.type == 1 ? "death-female"
                                                               : "death-male"), 0.7f);
                        // WeaponDropManager: 9mm at 400 points, M16 at 1200
                        if (!drop.active) {
                            if (ps.will_power >= rules.handgun_at && !has_handgun) {
                                drop = {true, 1, en.pos, 0.0f};
                            } else if (ps.will_power >= rules.rifle_at && !has_rifle) {
                                drop = {true, 2, en.pos, 0.0f};
                            }
                        }
                    } else {
                        if (en.state != MS_HIT) en.resume_state = MS_ADVANCING;
                        en.state = MS_HIT;
                        en.anim_time = 0.0f;
                        en.state_timer = 0.0f;
                        if (have_game)
                            mixer.play(game.sound(en.type == 1 ? "scream-female"
                                                               : "scream-male"), 0.5f);
                    }
                } else if (ps.weapon == 0 && have_game) {
                    mixer.play(game.sound("hit-miss"), 0.4f);
                }
            }
            // WaitForSeconds(currentAttackRecoilTime * 0.45f) where recoil is
            // the loop clip's length, then Blend(..., 0f, 0.1f) to unwind it
            const float loop_len = ps.weapon == 0 ? 0.333f
                                 : (ps.weapon == 1 ? 0.292f : 0.375f);
            if (ps.attack_timer > loop_len * 0.45f + 0.1f) ps.attacking = false;
        }

        // ---- enemies (EnemyController state machine)
        // EnemyController's Advancing check reads playerController.IsMoving,
        // which is the movingLeft/movingRight flags, not a speed threshold.
        bool player_moving = ps.moving_left || ps.moving_right || walking_to_waypoint;
        if (!in_menu && !in_cinematic) {
            // ViewportToWorldPoint(0|1, 0.5, depth): the camera's half extent at
            // the enemy z-plane, which is where SpawnRandomEnemies measures the
            // screen edges it drops enemies just outside of.
            float depth = std::fabs(pak.spawn.z_plane - cam.z);
            float vfov = 60.0f * 3.14159265f / 180.0f;
            float spawn_aspect = widescreen
                                     ? (float)width / (float)(height ? height : 1)
                                     : 480.0f / 320.0f;
            float half_width = std::tan(vfov * 0.5f) * depth * spawn_aspect;
            update_enemy_manager(pak.spawn, pak.tuning, rng, enemies, ps.pos.x,
                                 cam.x, half_width, enemy_spawn_timer,
                                 next_enemy_spawn_time, dt);
        }
        for (auto &en : enemies) {
            if (!en.in_use || !en.alive) continue;
            const EnemyTuning &et = pak.tuning[en.type < 3 ? en.type : 0];
            bool landed = update_enemy(en, et, rules, ps.pos.x,
                                       player_moving, ps.dead, dt);
            if (landed && !ps.dead && !ps.jumping) {
                // Enemies swing the Fist, whose damage is 0.25, scaled by their
                // own weaponDamageModifier (0.30 patient, 0.45 orderly, 0.60
                // doctor). Weapon.Attack skips a target that IsJumping.
                ps.health -= rules.enemy_fist_damage * et.damage_modifier;
                ps.hurt_flash = 0.35f;
                if (have_game) mixer.play(game.sound("hit-miss"), 0.35f);
                if (ps.health <= 0.0f) {
                    ps.health = 0.0f;
                    ps.dead = true;
                    SDL_Log("PLAYER DIED at %.1fs in %s with %d will power",
                            elapsed, level_name.c_str(), ps.will_power);
                    if (have_player) set_anim(player, ps, "Death", true);
                }
            }
        }

        // ---- weapon drop pickup (WeaponDropManager)
        // The original wants a tap on the drop's own collider; with no
        // touchscreen to tap, walking over it stands in. The 15 s despawn is
        // the original's, and it was the reason `drop.timer` existed - it was
        // being counted up and never read.
        if (drop.active) {
            drop.timer += dt;
            if (std::fabs(drop.pos.x - ps.pos.x) < 0.9f) {
                if (drop.weapon == 1) { has_handgun = true; ps.weapon = 1; }
                else { has_rifle = true; ps.weapon = 2; }
                SDL_Log("PICKUP %s at %d will power", drop.weapon == 1 ? "9mm" : "m16",
                        ps.will_power);
                drop.active = false;
                if (have_game)
                    mixer.play(game.sound(drop.weapon == 1 ? "small-gun-holster"
                                                           : "large-gun-holster"), 0.8f);
            } else if (drop.timer >= rules.drop_timeout) {
                SDL_Log("DROP %s expired uncollected after %.0fs",
                        drop.weapon == 1 ? "9mm" : "m16", rules.drop_timeout);
                drop.active = false;
            }
        }

        // ---- animation selection
        if (have_player) {
            bool moving = ps.moving_left || ps.moving_right || walking_to_waypoint;  // IsMoving
            if (force_anim) {
                set_anim(player, ps, force_anim);
                ps.upper_clip = nullptr;
            } else if (ps.dead) {
                set_anim(player, ps, "Death");
                ps.upper_clip = nullptr;
            } else {
                // base layer: 0 Standing / 1 WalkLoop / 2 Jump.
                // Skipped while a standing attack owns the whole body: those
                // set_anim calls see a different clip and zero clip_time, and
                // the attack below then swaps the clip back - which pinned the
                // punch to its first frame, so it read as a raised guard.
                bool full_body_attack = ps.attacking && !moving;
                if (!full_body_attack) {
                    if (ps.jumping) set_anim(player, ps, "Jump");
                    else if (moving) set_anim(player, ps, "WalkLoop");
                    else set_anim(player, ps, "Standing");
                }

                // layer 3: the attack. Standing still it drives the whole body;
                // moving, the original mixes only the upper body over the walk.
                if (ps.attacking) {
                    // animation["PunchLoopRight"].speed = 0.8f
                    ps.clip_speed = ps.weapon == 0 ? 0.8f : 1.0f;
                    const char *base = ps.weapon == 0 ? "PunchLoopRight"
                                     : (ps.weapon == 1 ? "HandGunLoop" : "M16Loop");
                    const AnimClip *atk = player.find(base);
                    if (atk) {
                        if (moving) {
                            ps.upper_clip = atk;
                            ps.upper_time += dt * ps.clip_speed;
                        } else {
                            ps.clip = atk;
                            ps.upper_clip = nullptr;
                        }
                    }
                } else {
                    ps.clip_speed = 1.0f;
                    ps.upper_clip = nullptr;
                    ps.upper_time = 0.0f;
                }
                // EminemAnimationController.LateUpdate:
                //   animation["WalkLoop"].speed = IsMoonWalking ? -walkSpeed
                //                                               : walkSpeed
                // so walking against your facing runs the cycle backwards.
                bool moonwalk = (ps.moving_left && ps.facing > 0.0f) ||
                                (ps.moving_right && ps.facing < 0.0f);
                if (moving && !ps.attacking)
                    ps.clip_speed = moonwalk ? -PLAYER_WALK_CLIP_SPEED
                                             : PLAYER_WALK_CLIP_SPEED;
            }
            ps.clip_time += dt * ps.clip_speed;
        }
        if (ps.hurt_flash > 0.0f) ps.hurt_flash -= dt;

        // ---- level exit
        const Pak::LevelExit *hit = nullptr;
        if (!in_menu && !ps.dead && !in_cinematic && !walking_to_waypoint) {
            for (const auto &e : pak.exits)
                if (std::fabs(ps.pos.x - e.pos.x) < e.half_x) { hit = &e; break; }
        }
        if (!hit) exit_armed = true;   // stepped off: the prompt may ask again
        if (hit) {
            std::string next = hit->scene;
            for (auto &ch : next) ch = (char)tolower(ch);
            if (next.empty()) {
                // GameController.LoadScene(null) walks the level chain
                static const char *chain[] = {"level0", "level1", "level2",
                                              "level3", "level4", "level5"};
                next = "mainmenu";
                for (int i = 0; i < 5; i++)
                    if (level_name == chain[i]) { next = chain[i + 1]; break; }
            }
            if (next.rfind("level", 0) == 0) {
                start_x = 1e30f;          // spawn where the next level says
                load_level(next);
            } else if (exit_guard == EG_BLOCK) {
                // Treat the menu trigger as solid: push back to the edge the
                // player came in from, so the lift simply refuses to take them.
                float dx = ps.pos.x - hit->pos.x;
                ps.pos.x = hit->pos.x + (dx >= 0.0f ? hit->half_x + 0.05f
                                                    : -(hit->half_x + 0.05f));
            } else if (exit_guard == EG_PROMPT && exit_armed) {
                // Ask instead of quitting. ShowPauseScreen already offers
                // exactly the two answers, so no new UI is needed: MAIN MENU
                // leaves (the original behaviour), RESUME stays. Disarm so the
                // prompt does not reopen while still standing in the trigger.
                paused = true;
                exit_armed = false;
                SDL_Log("exit prompt: %s -> %s (asking first)",
                        level_name.c_str(), next.c_str());
            } else if (exit_guard == EG_OFF) {
                // Every level from 2 on also has a "MainMenu" trigger back at
                // the entrance, so leaving for the menu is not the same thing
                // as finishing. GameController.LoadScene only ever raises the
                // ending flag when the level being left is Level5.
                bool won = (level_name == "level5");
                SDL_Log("%s: %s -> title at %.1fs, %d will power",
                        won ? "RUN COMPLETE" : "QUIT TO TITLE",
                        level_name.c_str(), elapsed, ps.will_power);
                // --backtrack is one-shot: leaving the level is the whole test,
                // and level0/level1 have no entrance trigger to walk back to,
                // so a restarting bot would just lean on a wall until timeout.
                if (bot && (won || backtrack)) bot_finishing = true;
                in_menu = true;           // either way we are back at the title
                menu_time = 0.0f;
                if (music_voice >= 0) mixer.stop(music_voice);
                if (won && have_video) {
                    SDL_Log("VIDEO end");
                    player_video.start(videos.find("end"), mixer, 0.9f * master_volume);
                }
                else if (have_game)
                    music_voice = mixer.play(game.sound("menu-music-loop"),
                                             0.7f * master_volume, true);
            }
        }

        // ---- RoomZeroAnimator
        if (room_zero.active) {
            float f = 1.0f;
            if (room_zero.flickers_remaining <= 0) {
                room_zero.wait_timer += dt;
                if (room_zero.wait_timer >= room_zero.wait_duration) {
                    room_zero.flickers_remaining = 2;      // flickerCount
                    room_zero.flicker_timer = 0.0f;
                }
            } else {
                room_zero.flicker_timer += dt;
                if (room_zero.flicker_timer >= 0.15f) {    // flickerDuration
                    if (--room_zero.flickers_remaining == 0) {
                        room_zero.wait_timer = 0.0f;
                        room_zero.wait_duration = 7.0f + rng.unit() * 5.0f;
                    }
                    room_zero.flicker_timer = 0.0f;
                }
                float u = room_zero.flicker_timer / (0.15f / 2.0f);
                if (u > 1.0f) u = 1.0f - u;
                f = std::sin(u * 3.14159265f / 2.0f);
            }
            room_zero.skin = 0.8f + f / 5.0f;
            room_zero.light_glow = 0.5f + f / 2.0f;
            room_zero.tv_glow = 0.35f + std::cos(std::fmod(elapsed * 16.0f,
                                                           3.14159265f)) * 0.05f;
        }

        // ---- elevator doors (ElevatorDoorOpener.Update)
        // Closed -> opening once the player is within openDistance of leftDoor,
        // open -> closing once they are back outside it, each taking 2s on a
        // SmoothStep between 0 and 1.9. Distance is to the door's own position,
        // which does not move with the doors: the original measures against
        // leftDoor.position while it slides, but the panel travels along its
        // own axis and the player is on the other side of it, so the 5-unit
        // gate behaves as a fixed trigger either way.
        for (size_t i = 0; i < door_states.size(); i++) {
            const auto &el = pak.elevators[i];
            DoorState &d = door_states[i];
            float dx = ps.pos.x - el.left_pos.x;
            float dy = ps.pos.y - el.left_pos.y;
            float dz = ps.pos.z - el.left_pos.z;
            float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (d.is_moving) {
                d.timer += dt;
                if (d.timer >= 2.0f) {
                    d.timer = 2.0f;
                    d.is_open = !d.is_open;
                    d.is_moving = false;
                }
            } else if (d.is_open ? (dist > el.open_distance)
                                 : (dist <= el.open_distance)) {
                d.is_moving = true;
                d.timer = 0.0f;
            }
            // how far apart the panels are right now
            float open_amount;
            if (d.is_moving)
                open_amount = d.is_open ? smooth_step(1.9f, 0.0f, d.timer / 2.0f)
                                        : smooth_step(0.0f, 1.9f, d.timer / 2.0f);
            else
                open_amount = d.is_open ? 1.9f : 0.0f;
            if (el.left_node >= 0 && el.left_node < (int)pak.nodes.size()) {
                Mat4 m = d.left_base;
                m.m[12] -= el.axis.x * open_amount;
                m.m[13] -= el.axis.y * open_amount;
                m.m[14] -= el.axis.z * open_amount;
                pak.nodes[el.left_node].world = m;
            }
            if (el.right_node >= 0 && el.right_node < (int)pak.nodes.size()) {
                Mat4 m = d.right_base;
                m.m[12] += el.axis.x * open_amount;
                m.m[13] += el.axis.y * open_amount;
                m.m[14] += el.axis.z * open_amount;
                pak.nodes[el.right_node].world = m;
            }
        }

        // ---- camera
        // TargetCameraFollower.LateUpdate: SmoothDamp toward target + offset at
        // cameraAccelerationTime, capped at maxCameraVelocity, and only then
        // clamped to minPositionX/maxPositionX. The desired position is built
        // from the *unclamped* target - min/maxTargetX bound the look-at, which
        // is a separate thing (and not what bounds the player, either).
        float desired = ps.pos.x + pak.camera_offset.x;
        cam.x = smooth_damp(cam.x, desired, cam_vel_x, pak.follow.accel_time,
                            pak.follow.max_velocity, dt);
        cam.x = std::fmax(pak.follow.min_x, std::fmin(pak.follow.max_x, cam.x));

        Vec3 eye, look_dir;
        Vec3 cine_up{0, 1, 0};
        bool use_cine_up = false;
        if (in_cinematic) {
            Vec3 p{}, aim{}, up{};
            pak.cine_at(cine_time, p, aim, up);
            eye = p;
            look_dir = normalize(aim - p);
            cine_up = normalize(up - p);
            use_cine_up = true;
        } else if (free_cam) {
            float ry = free_yaw * 3.14159265f / 180.0f, rp = free_pitch * 3.14159265f / 180.0f;
            look_dir = normalize({std::cos(ry) * std::cos(rp), std::sin(rp),
                                  std::sin(ry) * std::cos(rp)});
            Vec3 right = normalize(cross(look_dir, {0, 1, 0}));
            float speed = 12.0f * dt * (keys[SDL_SCANCODE_LSHIFT] ? 3.0f : 1.0f);
            if (keys[SDL_SCANCODE_W]) cam = cam + look_dir * speed;
            if (keys[SDL_SCANCODE_S]) cam = cam - look_dir * speed;
            if (keys[SDL_SCANCODE_A]) cam = cam - right * speed;
            if (keys[SDL_SCANCODE_D]) cam = cam + right * speed;
            if (keys[SDL_SCANCODE_E]) cam.y += speed;
            if (keys[SDL_SCANCODE_Q]) cam.y -= speed;
            eye = cam;
        } else {
            eye = {cam.x,
                   ps.pos.y + follow_height + pak.camera_offset.y,
                   ps.pos.z + pak.camera_offset.z};
            // minTargetX/maxTargetX clamp what the follower looks at - this is
            // the one thing they are for.
            float focus_x = std::fmax(pak.follow.min_target_x,
                                      std::fmin(pak.follow.max_target_x, ps.pos.x));
            Vec3 want = normalize(Vec3{focus_x, ps.pos.y + 1.2f, ps.pos.z} - eye);
            // Slerp(rotation, LookRotation(want), Clamp(targetDamping * dt, 0,
            // maxTargetDamping)). With maxTargetDamping at 0.1 the camera takes
            // about ten frames to come round, so it visibly trails the player
            // instead of snapping. Interpolating the direction rather than the
            // quaternion: over angles this small the two are indistinguishable,
            // and it avoids carrying a quaternion for one call site.
            float k = std::fmax(0.0f, std::fmin(pak.follow.max_target_damping,
                                                pak.follow.target_damping * dt));
            if (cam_look.x == 0.0f && cam_look.y == 0.0f && cam_look.z == 0.0f)
                cam_look = want;                       // first frame of a level
            cam_look = normalize(cam_look + (want - cam_look) * k);
            look_dir = cam_look;
        }

        int vx = viewport[0], vy = viewport[1], vw = viewport[2], vh = viewport[3];
        float aspect = widescreen ? (float)width / (float)(height ? height : 1)
                                  : 480.0f / 320.0f;
        glViewport(0, 0, width, height);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glViewport(vx, vy, vw, vh);
        glClearColor(0.04f, 0.04f, 0.05f, 1.0f);

        Mat4 proj = mat_perspective(60.0f, aspect, 0.05f, 400.0f);
        Mat4 view = mat_look_at(eye, eye + look_dir, use_cine_up ? cine_up : Vec3{0, 1, 0});
        // Unity is left-handed (+X is screen-right for a camera looking down
        // +Z); the standard right-handed look-at puts +X on the left, which
        // mirrors the whole scene. Flip X in clip space to match the original.
        Mat4 handedness = mat_identity();
        handedness.m[0] = -1.0f;
        Mat4 viewproj = mat_mul(handedness, mat_mul(proj, view));

        // world
        glUseProgram(prog_static);
        glUniformMatrix4fv(su_viewproj, 1, GL_FALSE, viewproj.m);
        glUniform1i(su_tex, 0);
        glUniform1i(su_lightmap, 1);
        glUniform4fv(su_ambient, 1, pak.ambient);
        glUniform1f(su_exposure, exposure);
        glUniform1i(su_fullbright, fullbright ? 1 : 0);
        int nl = (int)(pak.lights.size() < 4 ? pak.lights.size() : 4);
        glUniform1i(su_lcount, nl);
        for (int i = 0; i < nl; i++) {
            float li = pak.lights[i].intensity;
            if (room_zero.active && pak.lights[i].type == 2) li = room_zero.light_glow;
            float col[3] = {pak.lights[i].color[0] * li,
                            pak.lights[i].color[1] * li,
                            pak.lights[i].color[2] * li};
            glUniform3fv(su_lpos + i, 1, pak.lights[i].pos);
            glUniform3fv(su_ldir + i, 1, pak.lights[i].dir);
            glUniform1i(su_ltype + i, pak.lights[i].type);
            glUniform3fv(su_lcol + i, 1, col);
            glUniform1f(su_lrange + i, pak.lights[i].range);
        }
        for (size_t ni = 0; ni < pak.nodes.size(); ni++) {
            Node &nd = pak.nodes[ni];
            if (!nd.visible || nd.mesh < 0) continue;
            if ((int)ni == door_node) {
                // rebuild the door's transform with its animated Y rotation
                Vec3 t{door_base.m[12], door_base.m[13], door_base.m[14]};
                Mat4 r = mat_rotate_y(door_angle * 3.14159265f / 180.0f);
                r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z;
                nd.world = r;
            }
            const Mesh &m = pak.meshes[nd.mesh];
            float color[4] = {1, 1, 1, 1};
            int has_tex = 0, has_lm = 0;
            if (nd.material >= 0) {
                const Material &mat = pak.materials[nd.material];
                std::memcpy(color, mat.color, sizeof(color));
                if (mat.texture >= 0) {
                    glActiveTexture(GL_TEXTURE0);
                    glBindTexture(GL_TEXTURE_2D, pak.textures[mat.texture].id);
                    has_tex = 1;
                }
                if (mat.lightmap >= 0) {
                    glActiveTexture(GL_TEXTURE1);
                    glBindTexture(GL_TEXTURE_2D, pak.textures[mat.lightmap].id);
                    glActiveTexture(GL_TEXTURE0);
                    has_lm = 1;
                }
            }
            float emission[3] = {0.0f, 0.0f, 0.0f};
            if (room_zero.active) {
                if ((int)ni == room_zero.room) {
                    for (int k = 0; k < 3; k++) color[k] *= room_zero.skin;
                } else if ((int)ni == room_zero.lights) {
                    for (int k = 0; k < 3; k++) emission[k] = room_zero.light_glow * 0.5f;
                } else if ((int)ni == room_zero.tv) {
                    for (int k = 0; k < 3; k++) emission[k] = room_zero.tv_glow;
                }
            }
            glUniformMatrix4fv(su_model, 1, GL_FALSE, nd.world.m);
            glUniform4fv(su_color, 1, color);
            glUniform3fv(su_emission, 1, emission);
            glUniform1i(su_has_tex, has_tex);
            glUniform1i(su_has_lm, has_lm);
            glBindVertexArray(m.vao);
            glDrawElements(GL_TRIANGLES, (GLsizei)m.indices.size(), GL_UNSIGNED_INT, nullptr);
        }

        // player
        if (have_player && !in_cinematic) {
            pose_skeleton(player, ps.clip, ps.clip_time, node_world, skin,
                          ps.upper_clip, ps.upper_time,
                          upper_mask.empty() ? nullptr : &upper_mask);
            Mat4 model = mat_mul(mat_translate(ps.pos),
                                 mat_rotate_y(ps.yaw * 3.14159265f / 180.0f));
            float tint[4] = {1, 1, 1, 1};
            if (ps.hurt_flash > 0.0f) { tint[1] = 0.4f; tint[2] = 0.4f; }

            glUseProgram(prog_skin);
            glUniform4fv(ku_ambient, 1, pak.ambient);
            glUniform1f(ku_exposure, exposure);
            glUniform1i(ku_fullbright, fullbright ? 1 : 0);
            { float noem[3] = {0.0f, 0.0f, 0.0f}; glUniform3fv(ku_emission, 1, noem); }
            glUniform1i(ku_has_lm2, 0);
            {
                int knl = (int)(pak.lights.size() < 4 ? pak.lights.size() : 4);
                glUniform1i(ku_lcount, knl);
                for (int i = 0; i < knl; i++) {
                    float col[3] = {pak.lights[i].color[0] * pak.lights[i].intensity,
                                    pak.lights[i].color[1] * pak.lights[i].intensity,
                                    pak.lights[i].color[2] * pak.lights[i].intensity};
                    glUniform3fv(ku_lpos + i, 1, pak.lights[i].pos);
                    glUniform3fv(ku_ldir + i, 1, pak.lights[i].dir);
                    glUniform1i(ku_ltype + i, pak.lights[i].type);
                    glUniform3fv(ku_lcol + i, 1, col);
                    glUniform1f(ku_lrange + i, pak.lights[i].range);
                }
            }
            glUniformMatrix4fv(ku_viewproj, 1, GL_FALSE, viewproj.m);
            glUniformMatrix4fv(ku_model, 1, GL_FALSE, model.m);
            glUniform1i(ku_tex, 0);
            glUniform4fv(ku_color, 1, tint);
            size_t nb = skin.size() < 24 ? skin.size() : 24;
            glUniformMatrix4fv(ku_bones, (GLsizei)nb, GL_FALSE, (const float *)skin.data());
            int has_tex = 0;
            if (player.texture >= 0 && (size_t)player.texture < player.textures.size()) {
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, player.textures[player.texture].id);
                has_tex = 1;
            }
            glUniform1i(ku_has_tex, has_tex);
            glBindVertexArray(player.vao);
            glDrawElements(GL_TRIANGLES, (GLsizei)player.indices.size(),
                           GL_UNSIGNED_INT, nullptr);

            glUseProgram(prog_static);
            glUniformMatrix4fv(su_viewproj, 1, GL_FALSE, viewproj.m);
            float white[4] = {1, 1, 1, 1};
            bool firing = ps.attacking && ps.weapon != 0 && ps.attack_timer < 0.14f;
            for (auto &at : player.attachments) {
                bool show = (at.name == "mm" && ps.weapon == 1) ||
                            (at.name == "m17" && ps.weapon == 2) ||
                            (at.name == "HandGunBlast" && firing && ps.weapon == 1) ||
                            (at.name == "M16Blast" && firing && ps.weapon == 2);
                if (!show || at.node < 0) continue;
                Mat4 world = mat_mul(model, node_world[at.node]);
                glUniformMatrix4fv(su_model, 1, GL_FALSE, world.m);
                glUniform4fv(su_color, 1, white);
                int t = 0;
                if (at.texture >= 0 && (size_t)at.texture < player.textures.size()) {
                    glActiveTexture(GL_TEXTURE0);
                    glBindTexture(GL_TEXTURE_2D, player.textures[at.texture].id);
                    t = 1;
                }
                glUniform1i(su_has_tex, t);
                glBindVertexArray(at.vao);
                glDrawElements(GL_TRIANGLES, (GLsizei)at.indices.size(),
                               GL_UNSIGNED_INT, nullptr);
            }
        }

        // enemies (billboards in the level's z plane)
        if (have_game) {
            float k = rules.sprite_height / rules.sprite_ref_pixels;
            for (int type = 0; type < 3; type++) {
                Atlas *atlas = game.atlas(ENEMY_ATLAS[type]);
                if (!atlas) continue;
                bool any = false;
                for (auto &en : enemies)
                    if (en.in_use && en.alive && en.type == type) { any = true; break; }
                if (!any) continue;
                sprites.begin(viewproj, atlas->texture.id);
                for (auto &en : enemies) {
                    if (!en.in_use || !en.alive || en.type != type) continue;
                    std::string frame = enemy_frame(en, anim_set[type], 14.0f);
                    const SpriteRect *r = atlas->find(frame);
                    if (!r) continue;
                    float w = r->w * k, h = r->h * k;
                    sprites.quad(en.pos.x - w * 0.5f, en.pos.y, en.pos.x + w * 0.5f,
                                 en.pos.y + h, en.pos.z, *r, en.facing > 0.0f,
                                 1, 1, 1, en.fade);
                }
                sprites.flush();
            }
        }

        // weapon drop (WeaponDropManager scales it to 0.85 world units tall)
        if (have_game && drop.active) {
            Atlas *hud = game.atlas("HudAtlas");
            const SpriteRect *r = hud ? hud->find(drop.weapon == 1 ? "9mm" : "m16") : nullptr;
            if (r) {
                float k = 0.85f / (float)r->h;
                float w = r->w * k, h = r->h * k;
                float bob = 0.08f * std::sin(elapsed * 3.0f);
                sprites.begin(viewproj, hud->texture.id);
                sprites.quad(drop.pos.x - w * 0.5f, drop.pos.y + 0.5f + bob,
                             drop.pos.x + w * 0.5f, drop.pos.y + 0.5f + h + bob,
                             drop.pos.z, *r);
                sprites.flush();
            }
        }

        // HUD in the original's 480x320 screen space. GameController fades the
        // whole HUD out while a cinematic is playing.
        if (have_game && !in_menu) {
            Atlas *hud = game.atlas("HudAtlas");
            hud_alpha += ((in_cinematic ? 0.0f : 1.0f) - hud_alpha) *
                         std::fmin(1.0f, dt * 4.0f);
            if (hud && hud_alpha > 0.01f) {
                glDisable(GL_DEPTH_TEST);
                Mat4 ortho = mat_ortho(0.0f, 480.0f, 320.0f, 0.0f);
                sprites.begin(ortho, hud->texture.id);
                auto draw = [&](const char *n, float x, float y, float w = -1, float h = -1) {
                    const SpriteRect *r = hud->find(n);
                    if (!r) return;
                    if (w < 0) w = (float)r->w;
                    if (h < 0) h = (float)r->h;
                    sprites.quad(x, y + h, x + w, y, 0.0f, *r, false,
                                 1.0f, 1.0f, 1.0f, hud_alpha);
                };
                draw("nav_shadow", 0, 290, 480, 40);
                heart_timer += dt;
                float beat = ps.health > 0.0f
                                 ? 0.2f + 0.7f * (ps.health / rules.player_max_health)
                                 : 0.2f;
                if (heart_timer >= (heart_big ? 0.15f : beat)) {
                    heart_big = !heart_big;
                    heart_timer = 0.0f;
                }
                draw(heart_big ? "heart_2" : "heart_1", -0.25f, -0.25f);
                draw("tolerance_lvl", 15.25f, 5.25f);
                int tolerance = (int)((rules.player_max_health - ps.health) * 50.0f);
                tolerance = tolerance < 0 ? 0 : (tolerance > 100 ? 100 : tolerance);
                char buf[32];
                int digits[3] = {tolerance / 100 % 10, tolerance / 10 % 10, tolerance % 10};
                float dx[3] = {37.25f, 56.25f, 75.25f};
                for (int i = 0; i < 3; i++) {
                    if (i == 0 && digits[0] == 0) continue;
                    if (i == 1 && digits[0] == 0 && digits[1] == 0) continue;
                    std::snprintf(buf, sizeof(buf), "red_%d", digits[i]);
                    draw(buf, dx[i], 20.25f);
                }
                draw("red_percent", 94.25f, 19.25f);
                draw("willpower_pts", 375.25f, 5.25f);
                int wp = ps.will_power;
                float bx[5] = {374.25f, 393.25f, 412.25f, 432.25f, 451.25f};
                int wd[5] = {wp / 10000 % 10, wp / 1000 % 10, wp / 100 % 10,
                             wp / 10 % 10, wp % 10};
                bool leading = true;
                for (int i = 0; i < 5; i++) {
                    if (leading && wd[i] == 0 && i < 4) continue;
                    leading = false;
                    std::snprintf(buf, sizeof(buf), "blue_%d", wd[i]);
                    draw(buf, bx[i], 20.25f);
                }
                // the shipped touch controls, at GameController's coordinates.
                // A TV has no touchscreen, so drawing buttons nobody can press
                // is just clutter over the game - the remote does this instead.
                if (!tv_mode) {
                    bool held_left = axis < -0.1f || touch_left;
                    bool held_right = axis > 0.1f || touch_right;
                    draw(held_left ? "arrow_left_on" : "arrow_left", 10.25f, 266.25f, 44, 44);
                    draw(held_right ? "arrow_right_on" : "arrow_right", 140.25f, 266.25f, 44, 44);
                    draw(jump_held ? "arrow_up_on" : "arrow_up", 75.25f, 266.5f, 44, 44);
                    draw(ps.attacking ? "btn_attack" : "btn_attack_on", 367.25f, 266.25f, 103, 41);
                    draw("btn_pause", 196.0f, -0.25f, 89, 31);
                }

                const char *wicon = ps.weapon == 0 ? "fist" : (ps.weapon == 1 ? "9mm" : "m16");
                const SpriteRect *wr = hud->find(wicon);
                if (wr)
                    draw(wicon, 367.25f - (10.0f + wr->w), 288.25f - wr->h / 2.0f);
                if (ps.dead) draw("you_relapsed", 0, 64, 480, 196);
                // ShowPauseScreen, at its own coordinates. Drawn over the HUD
                // and, like the original, only ever while Playing - the death
                // screen and the pause screen never coexist.
                if (paused) {
                    draw("paused_bg", 114.25f, 60.25f, 252, 199);
                    draw("pbtn_main_menu", 204.25f, 150.25f, 72, 16);
                    draw("pbtn_resume", 214.25f, 200.25f, 52, 16);
                }
                sprites.flush();
                glEnable(GL_DEPTH_TEST);
            }
        }

        if (in_menu && have_game) {
            Atlas *menu = game.atlas("MenuAtlas");
            if (menu) {
                glDisable(GL_DEPTH_TEST);
                glClearColor(0, 0, 0, 1);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                Mat4 ortho = mat_ortho(0.0f, 480.0f, 320.0f, 0.0f);
                sprites.begin(ortho, menu->texture.id);
                auto put = [&](const char *n, float x, float y, float w, float h,
                               float alpha) {
                    const SpriteRect *r = menu->find(n);
                    if (!r || alpha <= 0.001f) return;
                    sprites.quad(x, y + h, x + w, y, 0.0f, *r, false, 1, 1, 1, alpha);
                };
                // the three intro plates cross-fade, as MainMenuController does
                float cycle = std::fmod(menu_time, 9.0f);
                float f1 = 1.0f, f2 = 0.0f, f3 = 0.0f;
                if (cycle < 3.0f) { f2 = std::fmax(0.0f, cycle - 2.0f); f1 = 1.0f - f2; }
                else if (cycle < 6.0f) { f2 = 1.0f; f3 = std::fmax(0.0f, cycle - 5.0f); f2 = 1.0f - f3; }
                else { f3 = 1.0f; f1 = std::fmax(0.0f, cycle - 8.0f); f3 = 1.0f - f1; }
                put("intro_bg_1", 0, 0, 480, 320, f1);
                put("intro_bg_2", 0, 0, 480, 320, f2);
                put("intro_bg_3", 0, 0, 480, 320, f3);
                put("scratched_overlay", 0, 0, 480, 320,
                    0.25f + 0.2f * std::sin(menu_time * 5.0f));
                put("logo", 147.25f, 135.25f, 185, 50, 1.0f);
                bool glow = std::fmod(menu_time, 1.2f) < 0.6f;
                put(glow ? "intro_btn_play_on" : "intro_btn_play", 191, 210, 98, 58, 1.0f);
                put("intro_btn_buy_relapse", 175.25f, 285.25f, 130, 14, 0.85f);
                sprites.flush();
                glEnable(GL_DEPTH_TEST);
            }
        }

        if (player_video.playing()) {
            glDisable(GL_DEPTH_TEST);
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            player_video.draw(sprites, mat_ortho(0.0f, 480.0f, 320.0f, 0.0f));
            glEnable(GL_DEPTH_TEST);
        }

        if (shot_dir && level_shot_at > 0.0f && elapsed >= level_shot_at) {
            level_shot_at = -1.0f;
            int sw = 0, sh = 0;
            SDL_GL_GetDrawableSize(win, &sw, &sh);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            // GLES only guarantees RGBA readback, so read RGBA and drop alpha
            std::vector<uint8_t> px((size_t)sw * sh * 4);
            glReadPixels(0, 0, sw, sh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
            std::vector<uint8_t> rgb((size_t)sw * sh * 3);
            for (size_t i = 0; i < (size_t)sw * sh; i++) {
                rgb[i * 3 + 0] = px[i * 4 + 0];
                rgb[i * 3 + 1] = px[i * 4 + 1];
                rgb[i * 3 + 2] = px[i * 4 + 2];
            }
            std::string out = std::string(shot_dir) + "/" + level_shot_name + ".ppm";
            FILE *lf = std::fopen(out.c_str(), "wb");
            if (lf) {
                std::fprintf(lf, "P6\n%d %d\n255\n", sw, sh);
                for (int y = sh - 1; y >= 0; y--)
                    std::fwrite(&rgb[(size_t)y * sw * 3], 1, (size_t)sw * 3, lf);
                std::fclose(lf);
                SDL_Log("SHOT %s", out.c_str());
            }
        }

        if (shot_path && real_elapsed >= shot_delay) {
            int sw = 0, sh = 0;
            SDL_GL_GetDrawableSize(win, &sw, &sh);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            std::vector<uint8_t> px((size_t)sw * sh * 4);
            glReadPixels(0, 0, sw, sh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
            std::vector<uint8_t> rgb((size_t)sw * sh * 3);
            for (size_t i = 0; i < (size_t)sw * sh; i++) {
                rgb[i * 3 + 0] = px[i * 4 + 0];
                rgb[i * 3 + 1] = px[i * 4 + 1];
                rgb[i * 3 + 2] = px[i * 4 + 2];
            }
            FILE *f = std::fopen(shot_path, "wb");
            if (f) {
                std::fprintf(f, "P6\n%d %d\n255\n", sw, sh);
                for (int y = sh - 1; y >= 0; y--)
                    std::fwrite(&rgb[(size_t)y * sw * 3], 1, (size_t)sw * 3, f);
                std::fclose(f);
                SDL_Log("wrote %s (%dx%d)", shot_path, sw, sh);
            }
            running = false;
        }

        SDL_GL_SwapWindow(win);
    }

    if (mixer.device) SDL_CloseAudioDevice(mixer.device);
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
