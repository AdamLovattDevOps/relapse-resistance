# Port coverage audit

Every class in the decompiled `Assembly-CSharp.dll` (33 types), against what the
native port actually implements. Ordered by how visible the gap is in play.

Legend: **done** faithful · **partial** works but simplified · **missing** not implemented ·
**n/a** replaced by the port's own architecture.

## Missing outright

| Class | What it does in the original | Impact |
|---|---|---|
| ~~`IntroCinematic`~~ | **DONE.** Level0 opening: camera flies along the "Take 001" path (`camera1` position, `camera1_aim1` look-at, `camera1_up1` up), baked to a 30 Hz table at pack time; `room0_door` swings from 270° toward 70° after the level's 14 s delay with damping 4; the HUD fades out and the player is hidden, as `GameController` does. | Was the "missing video" after PLAY — it is a scripted camera move, not a movie file. |
| ~~`RoomZeroAnimator`~~ | **DONE.** Pulses the TV material's `_Emission` (0.35 + cos(t*16 % pi) * 0.05) and flickers the cell light - first at 4.5s, then every 7-12s, two 0.15s flickers - driving the point light intensity, the wall colour and the fixture emission together. | - |
| ~~`LoadingLevelController`~~ | **DEAD CODE — nothing to port.** The `LoadingScreen` GameObject exists only in `mainData`, ships **inactive**, and both places that would show it have empty bodies: `MainMenuController`'s PLAY does `if (loadingLevelScreen != null) { }` and `GameController.Awake` does `loadingScreen = GameObject.Find("LoadingScreen"); if (!(loadingScreen == null)) { }`. It never appears in the shipped game. | None. Level changes snapping **is** faithful. |
| ~~`CameraFadeInOut`~~ | **DEAD CODE — nothing to port.** Attached to no GameObject in any of the six levels or `mainData`, and referenced by no other script. | None. Having no transitions **is** faithful. |
| ~~`ElevatorDoorOpener`~~ | **DONE.** Both panels slide 1.9 apart over 2s on `Mathf.SmoothStep` once the player is within `openDistance` (5) of `leftDoor`, closing again past it. One per level, always on the elevator at that level's forward exit. | - |

## Partial

| Class | Implemented | Not implemented |
|---|---|---|
| `EminemAnimationController` | Clip playback, weapon meshes on the wrist joints, footstep/attack audio, **animation layers with upper-body mixing** (attack clips masked to `BackUpper_joint`, 11 of 34 joints, so the legs keep walking), **muzzle flashes** (`M16Blast` / `HandGunBlast`) | Remaining: `CrossFade` blend times (0.3 s / 0.1 s) are instant cuts; the random muzzle-flash roll | The original runs 5 layers: 0 `Standing`, 1 `WalkLoop` (speed = `walkSpeed` 1.5), 2 `Jump`, 3 attacks, 4 hits/death — and registers duplicate `…Upper` clips with `AddMixingTransform(upperBodyTransform)` where `upperBodyTransform = MainControl/RootControl/Root_joint/BackLower_joint/BackMiddle_joint/BackUpper_joint`. So shooting while walking plays the gun clip **on the upper body only** while the legs keep the walk cycle. The port plays one clip at a time. Also missing: `CrossFade` blending (0.3 s / 0.1 s), and the **muzzle flashes** (`M16Blast` / `HandGunBlast` renderers toggled on while firing, with a random roll applied each shot). |
| `EnemyManager` | Per-level frequencies, counts, spawn range, z-plane | Enemy **pooling and streaming** — the original keeps a live population near the player and recycles enemies (`RecycleEnemy`), rather than the port's static spread. `levelProgression` unused. |
| `GameController` | HUD, tolerance/will power, weapon icon, death screen, scene chain | ~~**Pause**~~ **done** - `Time.timeScale = 0`, the pause card, Resume and Main Menu. The pause button only enters the screen; `OnTouchUp` unpauses on it solely while a cinematic runs, so otherwise you leave via a button. **Cinematic hosting** (`PlayCinematic`, hiding player renderers). **PlayerPrefs persistence** — the original carries `PlayerHealth`, `PlayerWillPowerPoints` and `PlayerWeapons` across levels; the port resets on transition. |
| `ActorController` | Walk with acceleration, turn damping, jump, attack, health, facing | Waypoint movement (`MoveToWaypoint`), the moonwalk attack state, `attackTagFilter` targeting, per-weapon `IsAbleToAttack` gating |
| `TargetCameraFollower` | Follows the player, per-level x bounds | `targetDamping` / `maxTargetDamping` easing curve is approximated, not the original formula |
| `WeaponDropManager` | 9mm at 400 points, M16 at 1200, one drop at a time, pickup | The drop **timeout** (`weaponTimeOut`) that despawns an uncollected weapon; billboard rotation toward the camera |
| `MainMenuController` | Title art, cross-fading plates, PLAY | "Buy Relapse" (opens a URL), and the extras/high-score screens in `LoadAndExtrasAtlas` (`btn_highscores`, `btn_unlockables`, `btn_credits`) |
| `Weapon` / `WeaponFactory` | Range and damage per weapon, single-target raycast, `IsJumping` immunity | `automatic` flag, ammunition count (`-1` = infinite in all shipped weapons). There is no cooldown field - an earlier version of this row invented one out of the misread damage value. See FIDELITY.md D1. |
| `EnemyAnimationController` | Frame-sequence sprite animation, death | `spriteHeight` scaling is approximated from a 133 px reference rather than measured per atlas; `ReleaseSprite` pooling |

## Done

`EnemyController` (full micro-state machine), `LevelExitTrigger`, `WeaponType` /
`EnemyType` / `GameState` / `EnemyMacroState` / `EnemyMicroState` enums.

## n/a — replaced by the port's own systems

`Sprite`, `SpriteAnimation`, `SpriteAnimationClip`, `SpriteAnimationState`,
`SpriteManager`, `UISpriteManager`, `UISpriteButton`, `IUIEventReceiver`,
`ICinematic`, `DebugLogger`. These are the original's hand-rolled sprite batcher
and touch-button UI; the port has an equivalent `SpriteBatch`. `UISpriteButton`
becomes relevant again only if touch input is added.

## Lighting and shadows: the complete picture

Swept the binary and every scene. There are **no real-time shadows** in the
original and nothing to port:

- The iPhone player is OpenGL ES 1.1 fixed-function. The shadow keywords in the
  binary (`SHADOWS_OFF`, `SHADOWS_PCF4`, `SHADOWS_SCREEN`, `ShadowSettings`,
  `Shadow-ScreenBlur.shader`) are Unity's stock shader library, carried along
  but unused - 28 of the 75 shipped shaders mention shadows and none of them is
  used by any of this game's 6 materials.
- Zero `Projector` objects in any scene, so no blob shadows either.
- No fog: `m_Fog` is off in all six levels.
- 6 `Light` objects, one per level: level 0 a point light (0.44 grey, range 10,
  flickered by RoomZeroAnimator), levels 1-5 a directional light at 0.35.
- Ambient is 0.2 grey in every level.
- Materials in use: 8 `Lightmap-Unlit`, 9 `Normal-Diffuse`, 5
  `Normal-VertexLit`, plus particle/font shaders for the UI.

So every shadow you see is **baked into the five lightmap textures**
(`room0_LM`, `room1_LM`, `leveltwo_LM`, `levelthree_LM`, `roomexit_LM`). All of
it is now implemented.

## Priority order

1. ~~`IntroCinematic` + start on Level0~~ — **done**, PLAY now opens in the cell.
2. ~~Animation layers + muzzle flashes~~ — **done**.
3. ~~Scoring (25 per kill) and corpse persistence~~ — **done**.
4. PlayerPrefs persistence across levels (health/weapons/points carry over).
5. Pause screen (button is drawn but inert).
6. ~~Loading screen, camera fades~~ - both are dead code in the shipped build;
   ~~elevator door~~, ~~enemy pooling~~ - done. See FIDELITY.md for what is left.
