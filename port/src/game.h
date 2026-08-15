// Gameplay: enemy spawning, the EnemyController state machine, weapon drops.
//
// The state machine mirrors EnemyController.UpdateNormalMicroState exactly:
//   Initial -> WalkingTowards -> (in spot range) SpottedPlayer
//   SpottedPlayer -> (after playerSpottedDelay) Advancing
//   Advancing -> (in attack range) Attacking, attacksRemaining = attacksPerAdvance
//   Attacking -> (attacks spent) Retreating
//   Retreating -> (out of spot range or maxRetreatTime) SpottedPlayer
// Tuning values are per level, decoded from the shipped components.
#pragma once

#include "gamepak.h"

#include <cmath>
#include <string>
#include <vector>

struct EnemySpawn {
    float patient_freq = 0, orderly_freq = 0, doctor_freq = 0;
    int32_t min_count = 0, max_count = 0;
    float min_x = 0, max_x = 0, z_plane = -6.0f;
    int32_t progression = 0;   // 0 LeftToRight, 1 RightToLeft
};

// EnemyManager keeps six of each type and recycles them; nothing is ever
// created mid-level. inUseEnemyCount is what the spawn logic throttles on, so
// the pool size is a real gameplay constant and not an implementation detail.
static const int POOL_PER_TYPE = 6;
static const int ENEMY_POOL = POOL_PER_TYPE * 3;

struct EnemyTuning {
    float spot_distance = 4.0f;
    float spotted_delay = 0.5f;
    float attack_distance = 1.15f;
    float max_retreat_time = 1.0f;
    int32_t attacks_per_advance = 1;
    float walk_speed = 1.5f;
    float max_health = 1.5f;
    float damage_modifier = 0.6f;
};

enum MicroState {
    MS_INITIAL, MS_WALK_TOWARDS, MS_SPOTTED, MS_ADVANCING,
    MS_ATTACKING, MS_RETREATING, MS_DEAD, MS_HIT
};

struct Enemy {
    bool in_use = false;     // GameObject.active: a free pool slot when false
    float death_timer = 0.0f;   // EnemyController.deathRecycleTimer
    int type = 0;            // 0 patient, 1 doctor, 2 orderly
    Vec3 pos{};
    float facing = -1.0f;
    float health = 1.5f;
    MicroState state = MS_INITIAL;
    MicroState resume_state = MS_ADVANCING;
    float anim_time = 0.0f;
    float state_timer = 0.0f;
    float attack_phase = 0.0f;
    int attacks_remaining = 0;
    bool moving = false;
    bool alive = true;
    bool hit_from_front = true;
    float fade = 1.0f;
};

struct WeaponDrop {
    bool active = false;
    int weapon = 0;          // 1 handgun, 2 rifle
    Vec3 pos{};
    float timer = 0.0f;
};

// deterministic RNG so a level always spawns the same way
struct Rng {
    uint32_t s = 0x13579bdf;
    uint32_t next() {
        s = s * 1664525u + 1013904223u;
        return s;
    }
    float unit() { return (next() >> 8) / 16777216.0f; }
    float range(float a, float b) { return a + (b - a) * unit(); }
};

// EminemAnimationController.walkSpeed, the playback rate of WalkLoop.
static const float PLAYER_WALK_CLIP_SPEED = 1.5f;

static const char *ENEMY_ATLAS[3] = {"MalePatientAtlas", "FemaleDoctorAtlas",
                                     "MaleOrderlyAtlas"};

static const char *ANIM_IDLE = "Breath";
static const char *ANIM_WALK = "Walk";
static const char *ANIM_ATTACK = "Attack";
static const char *ANIM_FHIT = "FHit";
static const char *ANIM_BHIT = "BHit";
static const char *ANIM_FDEATH = "FDeath";
static const char *ANIM_BDEATH = "BDeath";

static int count_frames(const Atlas &a, const char *prefix) {
    int n = 0;
    for (int i = 1; i <= 40; i++) {
        char buf[80];
        std::snprintf(buf, sizeof(buf), "%s_%02d", prefix, i);
        if (!a.find(buf)) break;
        n++;
    }
    return n;
}

struct EnemyAnimSet {
    int idle = 0, walk = 0, attack = 0, fhit = 0, bhit = 0, fdeath = 0, bdeath = 0;
};

// Everything here is transcribed from the decompiled C#, and every field cites
// the line it came from. tools/check_constants.py re-parses those sources and
// fails if this struct has drifted - the weapon table below was wrong for
// months because nothing checked it.
struct GameRules {
    float player_max_health = 2.0f;   // ActorController.maxHealth, per scene
    float player_walk = 4.0f;         // ActorController.maxWalkVelocity, per scene

    // WeaponFactory.cs:22-26. The constructor is
    //   Weapon(type, automatic, effectiveRange, damage, defaultAmmo)
    // so the 3rd argument is the raycast distance and the 4th is the damage.
    // Reading those two the wrong way round is what gave the fist 1.25 damage
    // (its range) and the rifle 20 (likewise).
    float fist_range = 1.25f,  fist_damage = 0.25f;
    float gun_range = 10.0f,   gun_damage = 0.4f;
    float rifle_range = 20.0f, rifle_damage = 0.5f;
    // Enemies carry the Fist too, scaled by their weaponDamageModifier.
    float enemy_fist_damage = 0.25f;

    // ActorController.AttackSucceeded, ActorController.cs:354-377
    int award_patient = 25;
    int award_doctor = 50;
    int award_orderly = 50;

    float sprite_height = 2.8f;       // EnemyAnimationController.spriteHeight
    float sprite_ref_pixels = 133.0f;
    // EnemyController.Update recycles at 15 units, and a corpse 4.5 s after
    // death once EnemyAnimationController.DoneDying (a 2 s fade) is true.
    float recycle_distance = 15.0f;
    float corpse_recycle_time = 4.5f;
    float corpse_fade_time = 2.0f;
    // WeaponDropManager.DropNextWeapon
    int handgun_at = 400;
    int rifle_at = 1200;
    float drop_timeout = 15.0f;       // WeaponDropManager.Update
};

// EnemyManager.Awake: six of each type, parented and left inactive. Slot i
// belongs to type i / POOL_PER_TYPE for the whole level, exactly as the
// original's three fixed-size arrays do.
static void init_enemy_pool(std::vector<Enemy> &pool) {
    pool.assign(ENEMY_POOL, Enemy{});
    for (int i = 0; i < ENEMY_POOL; i++) {
        pool[i].type = i / POOL_PER_TYPE;
        pool[i].in_use = false;
    }
}

// EnemyManager.SpawnEnemy: start at a random slot of the right type and take
// the first free one, wrapping. All six in use means no spawn - the original
// logs "enemies of specified type are all in use" and returns null.
static Enemy *spawn_enemy(std::vector<Enemy> &pool, int type, Rng &rng,
                          const EnemyTuning tuning[3], float x, float facing,
                          float z_plane) {
    if (type < 0 || type > 2) return nullptr;
    int base = type * POOL_PER_TYPE;
    int start = (int)(rng.unit() * (float)(POOL_PER_TYPE - 1));
    if (start < 0) start = 0;
    if (start >= POOL_PER_TYPE) start = POOL_PER_TYPE - 1;
    for (int n = 0; n < POOL_PER_TYPE; n++) {
        Enemy &e = pool[base + (start + n) % POOL_PER_TYPE];
        if (e.in_use) continue;
        int t = e.type;
        e = Enemy{};                       // SendMessage("Reset")
        e.type = t;
        e.in_use = true;
        e.pos = {x, 0.0f, z_plane};
        e.facing = facing;
        e.health = tuning[t].max_health;
        e.state = MS_INITIAL;
        return &e;
    }
    return nullptr;
}

// EnemyManager.SpawnRandomEnemy: one draw against the cumulative frequency
// ranges built in Start. The bands are patient, orderly, doctor; the port's
// type indices are patient 0, doctor 1, orderly 2.
static int pick_enemy_type(const EnemySpawn &s, Rng &rng) {
    float total = s.patient_freq + s.orderly_freq + s.doctor_freq;
    if (total <= 0.0f) return 0;
    float v = rng.unit();
    float patient = s.patient_freq / total;
    float orderly = patient + s.orderly_freq / total;
    if (v <= patient) return 0;
    if (v <= orderly) return 2;
    return 1;
}

// EnemyManager.SpawnRandomEnemies: fill from just outside the viewport,
// alternating sides and stepping 1.5 further out each time. `half_width` is
// the camera's half extent at the enemy z-plane, so the two edges are
// ViewportToWorldPoint(0|1, 0.5, depth).x -/+ 1.
static void spawn_wave(const EnemySpawn &s, const EnemyTuning tuning[3], Rng &rng,
                       std::vector<Enemy> &pool, int count, float cam_x,
                       float half_width, float player_x) {
    float left = cam_x - half_width - 1.0f;
    float right = cam_x + half_width + 1.0f;
    bool from_left = s.progression != 0;         // RightToLeft fills from the left
    // The original raycasts from the player along that direction and flips if
    // it hits an enemy first, so a wave does not pile up on a side that is
    // already occupied.
    for (const auto &e : pool) {
        if (!e.in_use || !e.alive || e.state == MS_DEAD) continue;
        if ((from_left && e.pos.x < player_x) || (!from_left && e.pos.x > player_x)) {
            from_left = !from_left;
            break;
        }
    }
    for (int i = 0; i < count; i++) {
        float x, facing;
        if (from_left) { x = left;  left -= 1.5f;  facing = 1.0f; }
        else           { x = right; right += 1.5f; facing = -1.0f; }
        spawn_enemy(pool, pick_enemy_type(s, rng), rng, tuning, x, facing, s.z_plane);
        from_left = !from_left;
    }
}

// EnemyManager.Update. The live population is throttled against how far along
// the level the player is, and respawns speed up as that approaches 1.
static void update_enemy_manager(const EnemySpawn &s, const EnemyTuning tuning[3],
                                 Rng &rng, std::vector<Enemy> &pool, float player_x,
                                 float cam_x, float half_width,
                                 float &spawn_timer, float &next_spawn_time,
                                 float dt) {
    if (player_x < s.min_x || player_x > s.max_x) return;
    if (s.max_x == s.min_x) return;
    float value = s.progression == 0
                      ? std::fabs((player_x - s.min_x) / (s.max_x - s.min_x))
                      : std::fabs((player_x - s.max_x) / (s.min_x - s.max_x));
    value = std::fmax(0.0f, std::fmin(1.0f, value));

    int in_use = 0;
    for (const auto &e : pool) if (e.in_use) in_use++;

    int lo = std::max(1, (int)std::lround(value * (float)s.min_count));
    int hi = std::max(1, (int)std::lround(value * (float)s.max_count));
    if (in_use >= hi) return;

    spawn_timer += dt;
    if (spawn_timer < next_spawn_time) return;
    // Random.Range(int, int) is exclusive of the upper bound.
    int a = lo;
    if (hi > lo) a = lo + (int)(rng.unit() * (float)(hi - lo));
    int room = s.max_count - in_use;
    if (a > room) a = room;
    if (a > 0) spawn_wave(s, tuning, rng, pool, a, cam_x, half_width, player_x);
    next_spawn_time = rng.range(1.0f + (1.0f - value) * 1.5f,
                                2.0f + (1.0f - value) * 1.5f);
    spawn_timer = 0.0f;
}

// Advance one enemy. Returns true if it lands an attack on the player this
// frame. `player_moving` feeds the Advancing check, as in the original.
static bool update_enemy(Enemy &e, const EnemyTuning &t, const GameRules &rules,
                         float player_x, bool player_moving, bool player_dead,
                         float dt) {
    if (!e.in_use) return false;
    e.anim_time += dt;
    e.state_timer += dt;
    if (!e.alive) return false;

    float dx = player_x - e.pos.x;
    float dist = std::fabs(dx);

    // EnemyController.Update, in its own order: distance recycle first, then
    // the death timer, and only then the state machine.
    if (dist >= rules.recycle_distance) { e.in_use = false; e.moving = false; return false; }

    if (e.state == MS_DEAD) {
        // Corpses do not persist for the level. deathRecycleTimer runs to 4.5 s
        // and the slot goes back to the pool once DoneDying - a 2 s fade - is
        // also true, so a body is visible for a few seconds and then gone.
        e.death_timer += dt;
        e.fade = std::fmax(0.0f, 1.0f - e.death_timer / rules.corpse_fade_time);
        if (e.death_timer >= rules.corpse_recycle_time
            && e.death_timer >= rules.corpse_fade_time)
            e.in_use = false;
        e.moving = false;
        return false;
    }
    if (player_dead) { e.moving = false; return false; }

    if (e.state == MS_HIT) {
        e.moving = false;
        if (e.state_timer > 0.35f) {
            e.state = e.resume_state;
            e.state_timer = 0.0f;
            e.anim_time = 0.0f;
        }
        return false;
    }

    bool landed = false;
    switch (e.state) {
        case MS_INITIAL:
            e.state = MS_WALK_TOWARDS;
            e.state_timer = 0.0f;
            break;
        case MS_WALK_TOWARDS:
            e.facing = dx > 0 ? 1.0f : -1.0f;
            e.moving = true;
            e.pos.x += e.facing * t.walk_speed * dt;
            if (dist <= t.spot_distance) {
                e.moving = false;
                e.state = MS_SPOTTED;
                e.state_timer = 0.0f;
                e.anim_time = 0.0f;
            }
            break;
        case MS_SPOTTED:
            e.moving = false;
            e.facing = dx > 0 ? 1.0f : -1.0f;
            if (e.state_timer > t.spotted_delay) {
                e.state = MS_ADVANCING;
                e.state_timer = 0.0f;
                e.anim_time = 0.0f;
            }
            break;
        case MS_ADVANCING: {
            e.facing = dx > 0 ? 1.0f : -1.0f;
            e.moving = true;
            e.pos.x += e.facing * t.walk_speed * dt;
            bool in_range = dist <= t.attack_distance ||
                            (player_moving && dist <= t.attack_distance + 0.75f);
            if (in_range) {
                e.moving = false;
                e.state = MS_ATTACKING;
                e.state_timer = 0.0f;
                e.anim_time = 0.0f;
                e.attack_phase = 0.0f;
                e.attacks_remaining = t.attacks_per_advance;
            }
            break;
        }
        case MS_ATTACKING:
            e.moving = false;
            e.facing = dx > 0 ? 1.0f : -1.0f;
            e.attack_phase += dt;
            if (e.attack_phase >= 0.75f) {
                e.attack_phase = 0.0f;
                e.anim_time = 0.0f;
                e.attacks_remaining--;
                if (dist <= t.attack_distance + 0.5f) landed = true;
            }
            if (e.attacks_remaining <= 0) {
                e.state = MS_RETREATING;
                e.state_timer = 0.0f;
                e.anim_time = 0.0f;
            }
            break;
        case MS_RETREATING:
            e.facing = dx > 0 ? 1.0f : -1.0f;
            e.moving = true;
            e.pos.x -= e.facing * t.walk_speed * dt;
            if (dist >= t.spot_distance || e.state_timer >= t.max_retreat_time) {
                e.moving = false;
                e.state = MS_SPOTTED;
                e.state_timer = 0.0f;
                e.anim_time = 0.0f;
            }
            break;
        default:
            break;
    }
    return landed;
}

static std::string enemy_frame(const Enemy &e, const EnemyAnimSet &set, float fps) {
    const char *prefix = ANIM_IDLE;
    int frames = set.idle;
    bool loop = true;
    switch (e.state) {
        case MS_WALK_TOWARDS:
        case MS_ADVANCING:
        case MS_RETREATING:
            prefix = ANIM_WALK; frames = set.walk; break;
        case MS_ATTACKING:
            prefix = ANIM_ATTACK; frames = set.attack; loop = false; break;
        case MS_HIT:
            prefix = e.hit_from_front ? ANIM_FHIT : ANIM_BHIT;
            frames = e.hit_from_front ? set.fhit : set.bhit;
            loop = false;
            break;
        case MS_DEAD:
            prefix = e.hit_from_front ? ANIM_FDEATH : ANIM_BDEATH;
            frames = e.hit_from_front ? set.fdeath : set.bdeath;
            loop = false;
            break;
        default: break;
    }
    if (frames <= 0) { prefix = ANIM_IDLE; frames = set.idle; loop = true; }
    if (frames <= 0) return "";
    float t = e.state == MS_ATTACKING ? e.attack_phase : e.anim_time;
    int f = (int)(t * fps);
    f = loop ? (f % frames) : (f >= frames ? frames - 1 : f);
    char buf[80];
    std::snprintf(buf, sizeof(buf), "%s_%02d", prefix, f + 1);
    return buf;
}
