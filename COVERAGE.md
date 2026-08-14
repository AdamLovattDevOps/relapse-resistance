# Port coverage audit

Every class in the decompiled `Assembly-CSharp.dll` (33 types), against what the
native port actually implements. Ordered by how visible the gap is in play.

Legend: **done** faithful · **partial** works but simplified · **missing** not implemented ·
**n/a** replaced by the port's own architecture.

## Missing outright

| Class | What it does in the original | Impact |
|---|---|---|
| ~~`IntroCinematic`~~ | **DONE.** Level0 opening: camera flies along the "Take 001" path (`camera1` position, `camera1_aim1` look-at, `camera1_up1` up), baked to a 30 Hz table at pack time; `room0_door` swings from 270° toward 70° after the level's 14 s delay with damping 4; the HUD fades out and the player is hidden, as `GameController` does. | Was the "missing video" after PLAY — it is a scripted camera move, not a movie file. |
| `RoomZeroAnimator` | Drives the `Room0` Animator (the cell's own animation) during the intro. | Cell is static. |
| `LoadingLevelController` | The loading screen between levels: `loading_bg`, `loading_text`, and 16 `loading_dot` sprites cycling. All assets are extracted in `LoadAndExtrasAtlas`. | Level changes snap instantly. |
| `CameraFadeInOut` | Fades the screen in/out over a duration (used on level entry/exit and death). | No transitions. |
| `ElevatorDoorOpener` | Opens the elevator door when the player approaches (level 5 has the ivy-covered elevator). | Door never opens. |

## Partial

| Class | Implemented | Not implemented |
|---|---|---|
| `EminemAnimationController` | Clip playback, weapon meshes on the wrist joints, footstep/attack audio, **animation layers with upper-body mixing** (attack clips masked to `BackUpper_joint`, 11 of 34 joints, so the legs keep walking), **muzzle flashes** (`M16Blast` / `HandGunBlast`) | Remaining: `CrossFade` blend times (0.3 s / 0.1 s) are instant cuts; the random muzzle-flash roll | The original runs 5 layers: 0 `Standing`, 1 `WalkLoop` (speed = `walkSpeed` 1.5), 2 `Jump`, 3 attacks, 4 hits/death — and registers duplicate `…Upper` clips with `AddMixingTransform(upperBodyTransform)` where `upperBodyTransform = MainControl/RootControl/Root_joint/BackLower_joint/BackMiddle_joint/BackUpper_joint`. So shooting while walking plays the gun clip **on the upper body only** while the legs keep the walk cycle. The port plays one clip at a time. Also missing: `CrossFade` blending (0.3 s / 0.1 s), and the **muzzle flashes** (`M16Blast` / `HandGunBlast` renderers toggled on while firing, with a random roll applied each shot). |
| `EnemyManager` | Per-level frequencies, counts, spawn range, z-plane | Enemy **pooling and streaming** — the original keeps a live population near the player and recycles enemies (`RecycleEnemy`), rather than the port's static spread. `levelProgression` unused. |
| `GameController` | HUD, tolerance/will power, weapon icon, death screen, scene chain | **Pause** (button is drawn but inert; `Time.timeScale = 0`, pause background, Resume / Main Menu buttons). **Cinematic hosting** (`PlayCinematic`, hiding player renderers). **PlayerPrefs persistence** — the original carries `PlayerHealth`, `PlayerWillPowerPoints` and `PlayerWeapons` across levels; the port resets on transition. |
| `ActorController` | Walk with acceleration, turn damping, jump, attack, health, facing | Waypoint movement (`MoveToWaypoint`), the moonwalk attack state, `attackTagFilter` targeting, per-weapon `IsAbleToAttack` gating |
| `TargetCameraFollower` | Follows the player, per-level x bounds | `targetDamping` / `maxTargetDamping` easing curve is approximated, not the original formula |
| `WeaponDropManager` | 9mm at 400 points, M16 at 1200, one drop at a time, pickup | The drop **timeout** (`weaponTimeOut`) that despawns an uncollected weapon; billboard rotation toward the camera |
| `MainMenuController` | Title art, cross-fading plates, PLAY | "Buy Relapse" (opens a URL), and the extras/high-score screens in `LoadAndExtrasAtlas` (`btn_highscores`, `btn_unlockables`, `btn_credits`) |
| `Weapon` / `WeaponFactory` | Damage and cooldown per weapon | `automatic` flag, ammunition count (`-1` = infinite in all shipped weapons), `IsAbleToAttack` timing |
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

## Priority order

1. ~~`IntroCinematic` + start on Level0~~ — **done**, PLAY now opens in the cell.
2. ~~Animation layers + muzzle flashes~~ — **done**.
3. ~~Scoring (25 per kill) and corpse persistence~~ — **done**.
4. PlayerPrefs persistence across levels (health/weapons/points carry over).
5. Pause screen (button is drawn but inert).
6. Loading screen, camera fades, elevator door, enemy pooling.
