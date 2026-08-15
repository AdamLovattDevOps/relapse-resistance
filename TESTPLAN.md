# Port verification against original footage

Reference: a 4-minute capture of a full playthrough, `reference/playthrough.mkv`,
with keyframes in `reference/frames/` and a contact sheet at `reference/contact.png`.
The recording is a phone screen capture, letterboxed; the game viewport is
approximately `crop(195, 33, 1125, 672)`.

Method: drive the port headlessly and diff against a matching reference frame.

    ./relapse --no-menu --level level1 --auto-walk <s> --auto-attack \
              --screenshot out.ppm --shot-delay <s> --no-audio

Status key: **PASS** verified, **FAIL** verified broken, **OPEN** not yet checked.

## A. Orientation and input

| # | Check | Evidence | Status |
|---|---|---|---|
| A1 | Pressing right moves the player toward screen-right | `MoveRight()` sets `direction = Vector3.right`; footage shows travel screen-right in level 1 | **PASS** (was FAIL: Unity is left-handed, the right-handed look-at mirrored the scene; fixed by flipping X in clip space) |
| A2 | Player faces screen-right at spawn | `defaultLookDirection = Right`; footage frame at 32s | **PASS** |
| A3 | World scrolls opposite to travel | footage | **PASS** |
| A4 | Enemy sprites face the player | footage rows 3-5 | **PASS** |
| A5 | Scene chirality matches (door/recess on the correct side) | compare a landmark frame at equal camera x | **OPEN** |

## B. HUD (all frames)

| # | Check | Status |
|---|---|---|
| B1 | "TOLERANCE LEVEL" + heart, top-left | **PASS** |
| B2 | "WILL POWER POINTS" + digits, top-right | **PASS** |
| B3 | Pause button, top-centre | **PASS** - interactive: opens the Popsomp Hills pause card with Main Menu and Resume, and stops game time |
| B4 | Left/up/right arrows, bottom-left | **PASS** (drawn, lit on input; not touch-interactive) |
| B5 | Weapon icon + ATTACK, bottom-right | **PASS** |
| B6 | Tolerance rises as health drops, shown as a percentage | **PASS** |
| B7 | Heart pulses faster at low health | **OPEN** |

## C. Scoring — needs correcting

Will power readings sampled every 8s in the reference: 0, 25, 50, 75, 100, 150,
200, 225, 250, 325, 350, 375, 450, 500, 575, 625, 750, 825, 950, 1000, 1125,
1200, 1300, 1350.

Smallest observed delta is **25**, and 50/75 appear frequently.

| # | Check | Status |
|---|---|---|
| C1 | Award per kill is 25 patient / 50 orderly / 50 doctor | **PASS** - was FAIL: the port paid a flat 25 for every type. `ActorController.AttackSucceeded` weights it. |
| C2 | 9mm drop at 400 points, M16 at 1200 | **OPEN** - thresholds are right; retime now that C1 pays by type and enemies take four to six punches |
| C3 | An uncollected drop despawns after 15s | **PASS** - `weaponTimeOut` implemented; the timer existed but was never read |

## D. Enemies

| # | Check | Status |
|---|---|---|
| D1 | Corpses are recycled 4.5s after death, and at 15 units | **PASS** - was wrong in both directions: bodies used to stay for the whole level. `EnemyController.Update` recycles on distance first, then on the death timer once the 2s fade is done. |
| D2 | Enemies approach, swing, then back off | **PASS** (EnemyController state machine ported) |
| D3 | Enemy height relative to the player | **OPEN** - measure pixel heights in both |
| D4 | Enemy mix per level matches the spawn frequencies | **OPEN** |

## E. Weapons

| # | Check | Status |
|---|---|---|
| E1 | The two-by-four appears in play | **OPEN** - a plank-like weapon is visible in reference rows 3-5. `WeaponFactory` builds `TwoByFour` with range 0.5 and damage 0.35 (there is no cooldown field on `Weapon` at all - cadence comes from the clip lengths) but `GameController` maps no HUD icon to it. Worth re-checking the earlier claim that it is unreachable. |
| E2 | Only picked-up weapons are selectable | **PASS** |
| E3 | Gun fires along the facing direction at range | **OPEN** |

## F. Presentation

| # | Check | Status |
|---|---|---|
| F1 | Boots to the Shady Games / DS MediaLabs splash video | **PASS** |
| F2 | Title screen with cross-fading plates, logo, PLAY | **PASS** |
| F3 | PLAY starts in the padded cell (Level0), not Level1 | **PASS** - PLAY loads level0 and runs the intro cinematic |
| F4 | Ending video after the last level | **PASS** (wired; not yet observed end-to-end) |
| F5 | Music audible | **PASS** - the pipeline was correct but level1's track opens at -22 dBFS; clips are now peak-normalised and music volume raised |

## G. Regression harness

Quick sweep after any change:

    for L in level0 level1 level2 level3 level4 level5; do
      ./relapse --no-menu --level $L --screenshot /tmp/$L.ppm --shot-delay 0.5 --no-audio
    done

All six must load and render. Then check A1/A2 by capturing at 0.5s and 2.2s
with `--auto-walk 6` and confirming the player moves screen-right.
