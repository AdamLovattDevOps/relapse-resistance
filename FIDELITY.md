# Fidelity audit — method-level

`COVERAGE.md` tracks *classes*. Every defect below sits inside a class that
COVERAGE calls **done** or **partial-but-working**, so class granularity is what
hid them. The unit has to be the method, and every ported constant has to cite
the line it came from.

Checked: all 195 methods in the 33 decompiled types, against `port/src/`. The
Unity 2.x scene data (`assets/monobehaviours.json`, `assets/index.json`) is the
authority for per-instance values; `src/AssemblyCSharp/` is the authority for
everything hard-coded.

## Status

`git tag known-good` is the last commit before any of this was acted on.

| | defect | state |
|---|---|---|
| D1 | weapon table transposed | **fixed** — plus `tools/check_constants.py` to stop it recurring |
| D2 | kill award type-weighted | **fixed** |
| D3 | guns hit every enemy in range | **fixed** — single nearest target, all weapons |
| D4 | jumping actors are immune | **fixed** |
| D5 | original's jump has no vertical motion | **fixed** — jump is an animation, a sound and a dodge |
| D6 | wrong acceleration curve | **fixed** — `smooth_damp` in `mathutil.h`, player and camera |
| D7 | no collider data extracted | **fixed for BoxColliders** — `tools/collider_export.py`; MeshCollider baking still open |
| D8 | level 5's second exit | **kept deliberately** — faithful; the test premise was corrected |
| D9 | enemies stream in | **fixed** — pool of 6 per type, viewport-edge spawning, progress-scaled |
| D11 | corpses persist for the level | **fixed** — recycled 4.5 s after death, and at 15 units |
| D12 | Try Again reloaded the level | **fixed** — resets the run and returns to Level0 |
| D13 | ElevatorDoorOpener missing | **fixed** |
| D14 | `CameraFadeInOut` and `LoadingLevelController` "missing" | **nothing to port** — both are dead code in the shipped build |
| D15 | Pause drawn but inert | **fixed** |
| D16 | movement modelled as a signed axis | **fixed** — the four flags, so moonwalking works |
| D17 | camera rotation snapped to the target | **fixed** — slerped at `targetDamping`, capped at `maxTargetDamping` |
| D10 | drop pickup and timeout | **timeout fixed**; tap-to-pick-up is a documented divergence |

**D5** landed after all, on the instruction to go faithful. Jump is now what the
original has: a clip, a sound, and immunity while the button is held. It will
feel broken to anyone who has only played the port, because it is a dodge and
not a traversal move.

**D10**'s pickup is a real divergence, not an oversight: the original wants a
tap on the drop's own collider, and there is no touchscreen on most of the
platforms this ships to. Walking over it stands in.

**D11 and D12** came out of implementing D9, and neither was in the original
sweep. Corpses do not persist — `EnemyController.Update` recycles a body 4.5 s
after death once the 2 s fade is done, and recycles anything 15 units away.
`TESTPLAN.md` D1 had recorded persistence as verified against the footage,
which it cannot have been. And the death screen's Try Again is not a level
reload: it resets health, points and weapons and loads Level0, so relapsing
costs the whole run.

**D14 is a negative result, and the most useful kind.** Two of the three classes
`COVERAGE.md` listed under "Missing outright" are never reached in the shipped
game, so implementing them would have made the port *less* faithful, not more:

- `CameraFadeInOut` is attached to no GameObject in any of the six levels or
  `mainData`, and no other script references it. Nothing can ever call `FadeIn`.
  The port having no transitions is correct.
- `LoadingLevelController` lives on a `LoadingScreen` object that exists only in
  `mainData` and ships **inactive**. Both sites that would show it are gutted:
  `MainMenuController`'s PLAY handler has `if (loadingLevelScreen != null) { }`
  and `GameController.Awake` has `loadingScreen = GameObject.Find("LoadingScreen");
  if (!(loadingScreen == null)) { }` — empty bodies both. Level changes snapping
  instantly is correct.

Sixteen methods of apparent work that should not be done. Worth checking
reachability before implementing anything else on the missing list: a class
existing in the assembly says nothing about it running.

**D16** is the one that looks like a refactor and is not. `ActorController`
keeps `movingLeft`, `movingRight`, `wantsToMoveLeft` and `wantsToMoveRight`, and
they encode behaviour a signed axis cannot: pressing right while already holding
left parks the old input in `wantsToMoveRight` and **leaves `lookDirection`
alone**, so you walk right while still facing left. That is `IsMoonWalking`, and
`EminemAnimationController` responds by running `WalkLoop` at `-walkSpeed` —
the walk cycle plays backwards. The port summed the two keys to zero and stood
still. Reversed clips also meant teaching the sampler to wrap a negative time.

## Still open

- **D7's MeshColliders.** Only BoxColliders are extracted. There is exactly one
  solid box in the game, so the room geometry still does not collide; in
  practice the exit triggers and level 1's LeftBarrier bound the player
  everywhere, but a proper solid-span bake off the room meshes is the real fix.
- **`EminemAnimationController`**'s `CrossFade` blend times (0.3 s / 0.1 s) are
  still instant cuts, and the muzzle-flash random roll is missing. Blending
  needs the skinning path to weight two clips, which it cannot do yet.
- **A black region past the far end of level 1.** Visible from roughly x=155
  onward, with the camera pinned at its `maxPositionX` of 157. What is known:
  it reproduces with the elevator-door code inert so it predates that work;
  `--fullbright` leaves it unchanged, so it is missing **geometry, not
  lighting**; and the elevator's meshes (`room_exit`, `door1_exit`,
  `door2_exit`, `light1-5`) all exist in `meshes/` and are packed as nodes.
  Not yet explained. Note level 1's camera stops at 157 while its exit is at
  166, so the last several units are walked off the right edge of the screen
  either way — that clamp is the original's, so the question is whether the
  original also shows nothing there. The e2e frame check samples once per level
  at entry, which is why this has never been caught; a shot near each level's
  exit would catch it.

---

## D1. The weapon table is transposed — range read as damage

**The single highest-impact defect.** `Weapon`'s constructor is

    Weapon(WeaponType type, bool automatic, float effectiveRange, float damage, int defaultAmmo)
                                                  ^ 3rd arg        ^ 4th arg

`src/AssemblyCSharp/Weapon.cs:38`, and the body assigns them in that order
(`_effectiveRange = effectiveRange; _damage = damage;`). `Weapon.Attack` then
uses `_effectiveRange` as the `Physics.Raycast` distance and `_damage` as the
amount passed to `ApplyDamage`. The semantics are fixed by use, not by the
decompiler's parameter names.

`WeaponFactory.cs:22-26` therefore reads:

| weapon | effectiveRange | damage |
|---|---|---|
| Fist | 1.25 | **0.25** |
| TwoByFour | 0.5 | **0.35** |
| HandGun | 10 | **0.4** |
| Rifle | 20 | **0.5** |
| Syringe | 1.25 | **0.25** |

`port/src/game.h:104-107` has:

    float player_attack_range = 1.6f;    // invented; should be 1.25
    float player_fist_damage  = 1.25f;   // that is the fist's *range*
    float player_gun_damage   = 10.0f;   // the handgun's *range*
    float player_rifle_damage = 20.0f;   // the rifle's *range*

So the fist does **5×** its real damage, the handgun **25×**, the rifle **40×**.
Gun range is hard-coded to 30 (`main.cpp:1293`) instead of 10 / 20.

Enemy health from the scene data — Patient 1.0, Orderly 1.2, Doctor 1.5 — gives
the real punch counts:

| enemy | health | punches at 0.25 | punches at the port's 1.25 |
|---|---|---|---|
| Patient | 1.0 | 4 | 1 |
| Orderly | 1.2 | 5 | 1 |
| Doctor | 1.5 | 6 | 2 |

The same transposition runs the other way. `main.cpp:1349` charges the player
`1.25f * damage_modifier` per enemy hit; it should be `0.25f * damage_modifier`,
i.e. 0.075 / 0.1125 / 0.15 for patient / orderly / doctor against 2.0 health,
not 0.375 / 0.5625 / 0.75.

There is **no cooldown field on `Weapon` at all** — attack cadence comes from the
animation clip lengths in `EminemAnimationController`. `COVERAGE.md`'s "Damage
and cooldown per weapon" row describes a field that does not exist, and
`TESTPLAN.md` E1's "TwoByFour (0.5 damage, 0.35s cooldown)" is the same
transposition again: 0.5 is its range and 0.35 is its damage.

**Downstream:** `tools/e2e_test.py`'s melee scenario is built entirely on the
wrong numbers — "Doctors have 1.5 health against a 1.25 fist, so they must
survive a hit and scream; everything else dies in one punch, so this is the only
place that sound can be proven." With the real 0.25 fist, *every* enemy survives
several hits and screams, and the scream is provable on any level. Fixing D1
will fail this test; the test is what needs changing.

## D2. The kill award is type-weighted, not a flat 25

`ActorController.AttackSucceeded` (`ActorController.cs:354-377`):

    Patient  += 25
    Orderly  += 50
    Doctor   += 50

`main.cpp:1307` awards a flat `+= 25` for every type. This also mis-times both
weapon drops, since `WeaponDropManager` gates on cumulative points (400 / 1200).

`TESTPLAN.md` C1 records this as **PASS — now 25 per kill**; that is wrong. The
sampled reference series is consistent with 25/50/50: the deltas start as runs
of 25 in the patient-heavy opening and drift up to 75–125 later, which is what
type weighting produces and a uniform 25 does not.

## D3. Guns hit every enemy in range

`Weapon.Attack` fires **one** `Physics.Raycast` and damages at most one actor —
the nearest hit. `main.cpp:1295-1327` loops over every enemy within range and
damages all of them; the `break` at line 1327 is guarded by `ps.weapon == 0`, so
only fists are single-target. With the rifle's real 20-unit range this is a
screen-clearing piercing shot that the original never had.

The loop also walks `enemies` in vector order rather than by distance, so even
the fist can hit a farther enemy while a nearer one stands in front.

## D4. Jumping actors are immune to damage

`Weapon.Attack`:

    if (!actorController.IsJumping) { actorController.ApplyDamage(...); }

A jumping actor takes no damage from anything. The port has no equivalent check.
Combined with D5 this is a real mechanic: the jump is a pure invulnerability
frame you can spam, not a traversal move.

## D5. The original's jump has no vertical motion

`ActorController.Update` ends with, unconditionally, every frame:

    transform.position = new Vector3(transform.position.x, 0f, clampedZPlane);

Y is pinned to 0. `ShouldJump(bool)` (`ActorController.cs:234`) sets the
`jumping` flag and plays `jumpAudioClip` — nothing else. The jump is an
animation and a sound; the character never leaves the floor and keeps walking
horizontally throughout.

The port implements a real ballistic arc — `jump_speed = 5.2`, `gravity = -14.0`
(`main.cpp:369-370`), `vertical_velocity`, `ground_y`, landing test. Neither
constant comes from anywhere in the original. This is the largest single
invention in the port, and it is a plausible part of what feels wrong about
collision.

## D6. Movement and camera use the wrong acceleration curve

Both the actor and the camera use `Mathf.SmoothDamp` in the original:

- `ActorController.cs:473` — `SmoothDamp(velocity, target, ref acceleration, 0.15f, ∞, dt)`
- `TargetCameraFollower.LateUpdate` — `SmoothDamp` on each of x, y, z with
  `cameraAccelerationTime`, capped at `maxCameraVelocity`

`SmoothDamp` is a critically-damped spring: an exponential approach that never
quite arrives. The port uses a linear ramp in both places (`main.cpp:1208` for
the player, `main.cpp:1504` for the camera), which reaches the target exactly at
`accel_time` and stops dead. Different response, different stopping distance,
different camera lag — and it is the cheapest large fidelity win available,
because `SmoothDamp` is fully specified:

    omega  = 2 / smoothTime
    x      = omega * dt
    exp    = 1 / (1 + x + 0.48*x*x + 0.235*x*x*x)
    change = clamp(current - target, -maxSpeed*smoothTime, +maxSpeed*smoothTime)
    temp   = (vel + omega*change) * dt
    vel    = (vel - omega*temp) * exp
    out    = (current - change) + (change + temp) * exp

`grep -rn SmoothDamp port/ tools/` returns nothing today.

Player values from the scene data, identical on every level:
`maxWalkVelocity 4.0`, `maxWalkVelocityAccelerationTime 0.15`,
`turnRotationDamping 10.0`, `maxHealth 2.0`. The port's `max_walk`,
`accel_time`, `turn_damping` match; only the curve is wrong.

## D7. No collision geometry is extracted, at all

`tools/unity2_extract.py` has readers for Texture2D, AudioClip, TextAsset,
Shader, Material, AnimationClip, MonoScript, MonoBehaviour, GameObject and
Transform. There is **no BoxCollider, MeshCollider or CharacterController
reader**. The port cannot reproduce collision because the data never leaves the
IPA.

What it substitutes (`main.cpp:1214-1226`) is a scalar clamp on x, derived from
the camera's look-at bounds:

    walk_min = max(follow.min_target_x - 2, level_min_x + 1)
    walk_max = min(follow.max_target_x + 2, level_max_x - 1)
    for each exit: walk_min = min(walk_min, exit.x - 1)
                   walk_max = max(walk_max, exit.x + 1)

Three problems, in order of severity:

1. `minTargetX` / `maxTargetX` bound **what the camera looks at**
   (`TargetCameraFollower.LateUpdate` clamps `position.x` — the target copy —
   before building the look rotation). They were never player bounds. The
   separate `minPositionX` / `maxPositionX` pair bounds the *camera*, and is
   read into the pak but unused.
2. The loop then **widens the clamp to reach every exit**, which throws away
   whatever the approximation was worth and guarantees both ends of every level
   are walkable. See D8.
3. `LeftBarrier` — a `BoxCollider` at `(-4, 3, -5)` in level 1
   (`scenes/level1.tree.txt:85`) — is the original's explicit invisible wall
   stopping you walking back off the start. It is dropped, because colliders are
   not extracted.

A `BoxCollider` reader (centre, size, isTrigger) is a small addition to
`unity2_extract.py` and would cover the barriers and the exit volumes. Room
`MeshCollider`s are a bigger job; a per-level list of solid x-spans baked at
pack time would get most of the value.

## D8. Level 5 has two exits, both "MainMenu" — and the original really does end there

Exact world placement of every `LevelExitTrigger`, rotation applied:

| level | spawn x | exit x | `nextSceneName` | travel |
|---|---|---|---|---|
| 0 | 3.00 | -6.83 | `''` → chain to Level1 | left |
| 1 | 4.75 | 166.00 | `Level2` | right |
| 2 | 148.00 | **154.46** | `MainMenu` | *behind spawn* |
| 2 | | -11.19 | `Level3` | left |
| 3 | -5.00 | **-11.22** | `MainMenu` | *behind spawn* |
| 3 | | 173.16 | `Level4` | right |
| 4 | 136.00 | **142.01** | `MainMenu` | *behind spawn* |
| 4 | | -13.15 | `Level5` | left |
| 5 | -2.00 | **-8.58** | `MainMenu` | *behind spawn* |
| 5 | | 176.60 | `MainMenu` | right |

Levels 2 and 4 run **right to left**; 1, 3 and 5 run left to right. Every
trigger sits within 0.75 of the player's locked z-plane, so the port's x-only
proximity test is not itself the problem.

`GameController.LoadScene` (`GameController.cs:271-274`) ends with:

    if (Application.loadedLevelName == "Level5") PlayerPrefs.SetInt("PlayEndingSequence", 1);

— set on **any** departure from Level5, not just the far one. The port's
`won = (level_name == "level5")` (`main.cpp:1451`) reproduces that exactly. So
walking left for about six units at the start of Level 5 and getting the ending
video is **faithful behaviour**: the bug is in the 2009 game.

Two things follow.

- The `backtrack` e2e scenario's premise is wrong. `README.md` and
  `e2e_test.py:342` say "Level 5 is the control: its only exit is that same
  MainMenu one." It has *two* MainMenu exits, and the near one is 6.58 units
  behind the spawn. The control tests nothing.
- If you want to fix it rather than preserve it, the level data already
  distinguishes the two: **the forward exit is always the child of the elevator
  carrying the `ElevatorDoorOpener` script.** In level 5 the entrance elevator
  is `script:0` — its script reference is null in the shipped build — while the
  far one at x=186.60 has the opener. That invariant holds on every level, and
  is a cleaner discriminator than the scene name.

Whichever you choose, write it down as a decision. This is the class of thing a
port has to be explicit about, because "faithful" and "correct" disagree.

## D9. Enemies stream in; the port spreads them once

`EnemyManager.Update` + `SpawnRandomEnemies`:

- Progress along the level, `value = |(playerX - spawnMinX) / (spawnMaxX - spawnMinX)|`
  clamped to 0..1, scales both the spawn count (`max(1, round(value * min/maxEnemyCount))`)
  and the interval (`Random.Range(1 + (1-value)*1.5, 2 + (1-value)*1.5)`).
- Spawns land just outside the camera viewport — `ViewportToWorldPoint(0,…).x - 1`
  and `…(1,…).x + 1` — alternating sides, stepping 1.5 further out each time.
- `levelProgression` (`LeftToRight` / `RightToLeft`) picks the preferred side,
  flipped by a raycast if an enemy is already there. Levels 2 and 4 are
  right-to-left; the port reads the field and ignores it.
- Pool of 6 per type, recycled via `RecycleEnemy` at 15 units.

`main.cpp:661` calls `spawn_enemies(...)` once at level load and never again.
The pacing this produces is unrelated to the original's.

## D10. Weapon drops are tapped, not walked over — and never expire

`WeaponDropManager.Update` raycasts from the touch point and requires a hit on
the `WeaponDrop` collider: you **tap the gun on the floor** to pick it up. The
port picks it up on proximity (`|drop.x - player.x| < 0.9`, `main.cpp:1365`).

The 15-second despawn (`weaponTimeOut >= 15f`) is unimplemented. `drop.timer` at
`main.cpp:1364` is incremented and never read — dead code that looks like the
feature is there.

Drop position is `position.y + 0.5`, and `SpawnWeaponDrop` refuses to spawn if
one is already out.

---

## Method-level coverage

Method counts below are exact — `195` across all 33 types, of which `122` are
gameplay. The port's own sprite/UI stack legitimately replaces `Sprite*`,
`UISprite*`, `SpriteManager`, `IUIEventReceiver`, `DebugLogger` (the other 73
methods); those stay **n/a**, as COVERAGE has them.

The **defects** column is verified — each entry is a defect proven above. The
per-class status column is the *scaffold*, not a result: this sweep read every
class but only traced individual methods where a defect surfaced, so treat the
statuses as the starting state of the tracker to be filled in method by method,
and the defect column as the audited part.

| class | methods | status | defects |
|---|---|---|---|
| `Weapon` / `WeaponFactory` | 2 | partial | **D1 D3 D4** |
| `ActorController` | 19 | partial | **D2 D5 D6** |
| `EnemyManager` | 5 | partial | **D9** |
| `WeaponDropManager` | 4 | partial | **D10** |
| `TargetCameraFollower` | 2 | partial | **D6** |
| `LevelExitTrigger` | 2 | done | **D8** (decision owed) |
| `GameController` | 19 | partial | **D8** |
| `EnemyController` | 14 | done | — |
| `EminemAnimationController` | 10 | partial | — |
| `EnemyAnimationController` | 9 | partial | — |
| `IntroCinematic` | 6 | done | — |
| `RoomZeroAnimator` | 2 | done | — |
| `MainMenuController` | 8 | partial | — |
| `ElevatorDoorOpener` | 4 | **missing** | — |
| `CameraFadeInOut` | 8 | **missing** | — |
| `LoadingLevelController` | 8 | **missing** | — |

The three fully-missing classes are verified missing — nothing in `port/src/`
implements any of them. `ElevatorDoorOpener` is also fully specified and cheap:
both doors slide 1.9 apart over 2.0 s on `Mathf.SmoothStep(0, 1.9, t/2)` when
the player comes within `openDistance` (5.0) of `leftDoor`, closing again past
it. That is the whole class.

## The rule that would have prevented D1, D2 and most of the rest

Every one of these is a **hand-transcribed constant**. The pipeline already does
the right thing for per-instance values — `pack.py` reads `EnemyManager`,
`ActorController` and `TargetCameraFollower` fields straight out of the scene,
so enemy health and walk speed are correct. The bugs are all in values that live
in *code* rather than scene data, and were retyped into `game.h` by hand.

Fix the class, not the instances: have `pack.py` parse `WeaponFactory`'s
constructor and `ActorController.AttackSucceeded`'s award switch out of
`src/AssemblyCSharp/` and emit them into the pak, the way it already emits
`monobehaviours.json` fields. A constant nobody typed cannot be transposed. Any
constant that must stay in `game.h` should carry a `file:line` citation, and
anything uncited should be treated as suspect — that is exactly what the four
uncited floats in `game.h:104-107` turned out to be.

## Corrections owed to the existing docs

- `COVERAGE.md`: `Weapon`/`WeaponFactory` row describes a cooldown field that
  does not exist; `EnemyManager` "levelProgression unused" understates D9;
  priority list should gain D1 at the top.
- `TESTPLAN.md`: C1 **PASS** → **FAIL** (D2). E1's TwoByFour numbers are
  transposed (D1). Add a row for punch counts per enemy type.
- `tools/e2e_test.py`: the melee scenario's one-punch premise and the backtrack
  scenario's level-5 control both encode defects as expectations.
- `README.md`: "About six minutes for all three scenarios" — there are four now.

---

## How decompilation projects track this

Two distinct disciplines, and this project is in the second.

**Matching decompilations** — the console projects (SM64, Ocarina of Time,
Pokémon, Twilight Princess). The original is native machine code, so the unit is
the **function** and the acceptance test is byte equality: a function counts as
done only when the period-correct compiler, at the original flags, emits the
identical instruction stream. Progress is `matched bytes / total bytes`,
computed by a `progress.py` that diffs built objects against the retail binary's
symbol map, and published as a percentage curve. The tooling around it —
`asm-differ` for terminal diffs, `objdiff` for live side-by-side, `decomp.me`
for shared per-function scratches, `decomp-permuter` for brute-forcing source
variants until the asm matches — all exists to service that one metric.
Functions that behave correctly but don't assemble identically are marked
`NONMATCHING` and counted separately; "it works" is explicitly not the bar.

**Reimplementations** — OpenRCT2, devilutionX, OpenTTD, OpenRA. Byte equality is
impossible or meaningless, so the bar becomes **observable-behaviour parity**,
and the tracking is a feature/function checklist plus a differential test that
can fail loudly. devilutionX validated against original save files; OpenRCT2
tracked "% of functions reimplemented" against a disassembly listing while
literally calling into the original binary for the parts not yet done, so it
could ship a hybrid and shrink the native side function by function.

This port is the second kind, with one large advantage: the original is **IL,
not machine code**. `Assembly - CSharp.dll` decompiles to C# that is
substantially the original source — you have the ground truth in
`src/AssemblyCSharp/`, 5,232 lines of it. Byte matching is meaningless here, but
so is guesswork. Every behavioural question has an exact answer in the repo
already, which is why all ten defects above were provable statically and none of
them needed the video.

That argues for a specific shape:

1. **Method-granular tracker**, one row per method, each citing the decompiled
   `file:line` and the port symbol that implements it. Class granularity hid all
   of D1–D10.
2. **Derive constants, don't retype them** (above).
3. **A drift check in CI**: re-run the extractors and assert the generated
   tables are unchanged. Catches a constant edited in `game.h` that no longer
   matches its source.
4. **Status vocabulary that admits "deliberately different."** D8 needs a state
   that is neither done nor missing: *known divergence, decided*. Without it,
   someone will "fix" it back and forth forever.

## Proving the port

Three separate claims, often conflated. Take them one at a time.

**That it derives from the real game.** Already the strongest part of this repo.
The README pins the source to archive.org `relapse-1.0.0` with md5
`d3ef1baa8a2e15264b3ca62f725adcab` — verified, it matches. Nothing derived is
committed: `.gitignore` covers the IPA, `extracted/`, `assets/`, `meshes/`,
`scenes/`, `media/`, `reference/`, `/src/` and `port/data/`, and the tree is 68
files and 6.5 MB. That is the correct posture, and it is worth two additions:
record the **sha256** as well —

    03bcb663ce96bae4ac7bff9d3f532743f8a12438753c5c6951a193e8524389fb

— and per-file hashes for the seven Unity `Data` files, so a third party can
confirm they extracted from the same bytes without anyone shipping them. Then
make `pack.py` byte-deterministic and publish the expected `.pak` hashes: same
IPA in, same pak out, is a claim anyone can check for themselves and is the
closest thing to a reproducible build available here.

**That it is faithful.** Evidence in descending strength:

1. *Static citation.* The decompiled C# is the ground truth, and it settles far
   more than people expect — it settled all ten defects above. A ported rule
   with a `file:line` citation is proven. An uncited constant is unproven, and
   `game.h:104-107` is the demonstration.
2. *Data-derived values.* Anything read out of the shipped assets at pack time
   cannot drift. Currently true of enemy tuning, camera follow, lights and
   spawn frequencies; should be true of the weapon table and kill awards.
3. *Differential test against the original.* The weak link, and the only place
   the video actually matters.

**On the video.** You have more than a YouTube capture and should stop treating
it as the ceiling. `reference/playthrough.mkv` is a four-minute phone capture
with a known crop; it is genuinely useful for the handful of things the
assembly cannot tell you — what the atlases look like composited, the real HUD
pixel layout, timing feel — and it is where TESTPLAN's scoring series came from,
which is real evidence. But it is coarse: an 8-second sampling interval cannot
resolve individual kill awards, so it can corroborate 25/50/50 and cannot prove
it, whereas `ActorController.cs:354-377` proves it outright. Use the video for
appearance and pacing, the assembly for rules, and say which one each claim
rests on.

Two ways to strengthen the dynamic side without a device:

- *Align on events, not timestamps.* Diffing frame N against second N drifts.
  Detect events in the capture that the port also logs — will-power digits
  changing, the weapon icon changing, a level transition — and compare the
  ordered event series. That survives frame-rate and start-offset differences
  and is a much sharper test than image diffing.
- *Extract series, not stills.* OCR the tolerance percentage and will-power
  digits out of every frame at the known crop, giving two dense time series for
  a four-minute reference run. Then run the bot and compare curves. That would
  have caught D1 and D2 immediately, and it is the single highest-value thing
  you could add to the harness.

**Running the original is not available.** No emulator will run this IPA — that
has been tried, and it is the reason this project exists as a decompilation
rather than a compatibility shim. The Mach-O is armv6 with `cryptid = 0`, so it
disassembles freely, but disassembling is not executing: armv6 left the
toolchain long ago, the IPA carries no x86 simulator slice, and period hardware
is the only path left. Do not plan verification around getting it running, and
do not re-propose touchHLE or similar — the container in this environment is
evidence it was already attempted, not evidence it works.

That is what makes the static tier load-bearing rather than merely convenient.
There is no oracle to fall back on: the decompiled C# *is* the ground truth, the
video is the only dynamic evidence there will ever be, and anything neither
settles has to be recorded as an open question rather than quietly guessed. All
ten defects above were settled statically, which is the argument for spending
effort on citations and drift checks over anything else.

**Legally.** Distinct from technical fidelity, and currently handled correctly:
no game content in the repo, tools that require the user to supply their own
IPA. The one item to keep an eye on is `/src/` — decompiled proprietary
assembly is the most exposed artifact in a project like this, and it is already
gitignored. Keep it that way.
