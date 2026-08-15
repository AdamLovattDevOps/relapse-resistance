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
};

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
    float active_radius = 26.0f;      // stand-in for EnemyManager's live window
    // WeaponDropManager.DropNextWeapon
    int handgun_at = 400;
    int rifle_at = 1200;
    float drop_timeout = 15.0f;       // WeaponDropManager.Update
};

static void spawn_enemies(const EnemySpawn &s, const EnemyTuning tuning[3], Rng &rng,
                          std::vector<Enemy> &out, float player_x) {
    out.clear();
    if (s.max_count <= 0 || s.max_x <= s.min_x) return;
    int count = s.min_count;
    if (s.max_count > s.min_count)
        count += (int)(rng.unit() * (float)(s.max_count - s.min_count + 1));
    // the original streams a live population; spread several across the level
    // so walking forward keeps meeting them
    int total = count * 4;
    float total_freq = s.patient_freq + s.orderly_freq + s.doctor_freq;
    for (int i = 0; i < total; i++) {
        Enemy e;
        float pick = rng.unit() * (total_freq > 0 ? total_freq : 1.0f);
        if (total_freq <= 0.0f) e.type = 0;
        else if (pick < s.patient_freq) e.type = 0;
        else if (pick < s.patient_freq + s.doctor_freq) e.type = 1;
        else e.type = 2;
        float x = rng.range(s.min_x, s.max_x);
        for (int guard = 0; guard < 8 && std::fabs(x - player_x) < 9.0f; guard++)
            x = rng.range(s.min_x, s.max_x);
        e.pos = {x, 0.0f, s.z_plane};
        e.health = tuning[e.type < 3 ? e.type : 0].max_health;
        e.state = MS_INITIAL;
        e.anim_time = rng.unit() * 2.0f;
        out.push_back(e);
    }
}

// Advance one enemy. Returns true if it lands an attack on the player this
// frame. `player_moving` feeds the Advancing check, as in the original.
static bool update_enemy(Enemy &e, const EnemyTuning &t, const GameRules &rules,
                         float player_x, bool player_moving, bool player_dead,
                         float dt) {
    e.anim_time += dt;
    e.state_timer += dt;
    if (!e.alive) return false;

    if (e.state == MS_DEAD) return false;   // bodies persist, as in the original

    float dx = player_x - e.pos.x;
    float dist = std::fabs(dx);
    if (dist > rules.active_radius) { e.moving = false; return false; }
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
