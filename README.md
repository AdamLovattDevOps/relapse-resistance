# Relapse: Resistance — teardown

> **Status: alpha / experimental.** The port plays start to finish and passes
> its automated end-to-end suite, but it is a young reimplementation: known
> gaps are listed under "Not yet", the fidelity audit in `FIDELITY.md` is
> ongoing, and formats, flags and pak layouts may still change between
> versions. Expect rough edges.

Full extraction of the delisted 2009 Eminem iPhone game (`com.shadygames.Relapse`,
DS Media Labs, Unity iPhone 1.0.2f4), from the archive.org upload `relapse-1.0.0`.

Source IPA: `com.shadygames.Relapse.ipa` — 41.7 MB, md5 `d3ef1baa8a2e15264b3ca62f725adcab`
(verified against archive.org).

## Layout

    extracted/       unzipped IPA (Payload/Relapse.app)
    src/             decompiled C#
      AssemblyCSharp/  33 game classes, 5,232 lines — the whole game
      UnityEngine/     253 files, the 2009 UnityEngine API surface (reference)
    assets/          Textures/ (59 PNG) Audio/ (23) Shaders/ (75) TextAssets/ (6)
                     index.json — every parsed object, typed
    meshes/          47 OBJ + meshes.json
    scenes/          rebuilt hierarchy for each level + mainData
    media/           splash/ending video, icons, extracted frames
    tools/           the extractors (see below)
    venv/            python env (UnityPy, Pillow, texture2ddecoder)

## Why custom tools were needed

The Data files are Unity serialized-file **format version 6** — no embedded type
trees, no version string. UnityPy and AssetRipper can read the object table
(offsets, sizes, class IDs) but not object bodies; their type databases don't
reach back to 2009.

Field *order* was recovered from the shipped armv6 binary, which contains the
serialization field-name strings in registration order:

    strings -a -t d Relapse | grep m_IndexBuffer   # -> m_SubMeshes, m_Vertices, ...

Field *widths* came from the data, constrained by invariants that can't hold by
accident: a parse must consume the object exactly, texture dimensions must be
powers of two, mesh indices must be < vertex count, normals must be unit length.

## Tools

    ./venv/bin/python tools/unity2_extract.py extracted/Payload/Relapse.app/Data assets
    ./venv/bin/python tools/scene_tree.py     extracted/Payload/Relapse.app/Data assets scenes
    ./venv/bin/python tools/mesh_export.py    extracted/Payload/Relapse.app/Data meshes
    ./venv/bin/python tools/render_obj.py     Eminem room0     # sanity-render an OBJ

`unity2_extract.py` handles Texture2D, AudioClip, TextAsset, Shader, Material,
AnimationClip, MonoScript, MonoBehaviour, GameObject and Transform.
1,354 objects parse, 0 failures.

## Notes

- AudioClips come in two flavours: trailing raw PCM16, or raw AAC access units
  with a CoreAudio ASBD + esds + 16-byte packet table and no ADTS framing. The
  extractor reframes the latter into playable ADTS; decoded durations match the
  stored `m_Length` to within one 23 ms packet.
- Meshes are 16-bit triangle *strips*; `TangentSpace` is 7 floats
  (normal, tangent, handedness). Skin weights and bind poses are parsed but not
  written to the OBJs.
- The Mach-O has `cryptid = 0` — never FairPlay-encrypted, so it disassembles
  directly. It contains no game-specific native code: stock Unity trampoline
  (`iPhone_target2AppDelegate`, `EAGLView`), no analytics or ad SDKs.

## Toolchain

Decompilation needs the .NET SDK and ILSpy (`dotnet tool install -g
ilspycmd`); any install location works — here they lived in `~/.dotnet`
(with `DOTNET_ROOT=$HOME/.dotnet` and `$HOME/.dotnet:$HOME/.dotnet/tools`
on PATH) so a SteamOS system update could not wipe them.

    ilspycmd -o src/AssemblyCSharp -p -r extracted/Payload/Relapse.app/Data \
        "extracted/Payload/Relapse.app/Data/Assembly - CSharp.dll"

## Legal

The `.ipa` is a delisted 2009 app, but the code, art and music remain the
property of Shady Games / DS Media Labs. This tree is a local preservation
teardown, not a redistribution.

---

# Native PC port

C++17 + SDL2 + OpenGL 3.3, one binary, no third-party asset libraries. The
decompiled C# is treated as a specification; gameplay constants are the
originals, baked into the paks by the offline tools.

## Play

    port/play.sh                 # title screen, fullscreen
    port/play.sh level3          # start on a specific level
    port/play.sh level1 --no-menu --width 1280 --height 720

Also installed as a desktop entry ("Relapse: Resistance"), so it can be added
to Steam via Add a Non-Steam Game and launched from Game Mode.

### Controls

Touch works too: the on-screen arrows, ATTACK and the title screen's PLAY are
live, at the coordinates the original laid them out.

| Action | Keyboard | Gamepad | Touch | TV remote |
|---|---|---|---|---|
| Start (title) | Enter / Space | A | tap PLAY | OK |
| Walk | A / D or arrows | left stick / d-pad | on-screen arrows | left / right |
| Jump | Space / W / Up | A | on-screen up arrow | up |
| Attack | Ctrl or F | X | ATTACK button | OK or down |
| Cycle weapon | Tab (or 1/2/3) | Y | - | - |
| Pause | P | - | pause button | - |
| Restart level | R | Back | - | - |
| Toggle lighting | L | left shoulder | - | - |
| Free camera | F1 (then WASD/QE, hold mouse to look) | - | - | - |
| Quit | Esc | Start | - | Back |

A TV remote is a direction ring and a centre click, so both of the buttons it
can spare - OK and Down - throw a punch, and OK doubles as PLAY and as the
skip for a video. That is enough to finish the game: the only thing you give
up is the weapon cycle, and weapons are picked up rather than chosen. On a
device with no touchscreen the on-screen controls are hidden.

The remote reaches SDL as *keyboard* input, not as a pad, despite the Shield
also enumerating it as a game controller - OK arrives as Return from the
hardware and as Select when injected with `adb shell input`, so both are
mapped. `--log-input` names every key and pad button a device sends, which is
how that was established rather than guessed.

Debug flags: `--free-cam`, `--anim <clip>`, `--auto-walk <s>`, `--auto-attack`,
`--start-x <x>`, `--level <name>`, `--no-menu`, `--log-input`,
`--pause-at <s>`, `--screenshot out.ppm --shot-delay <s>`, `--no-audio`.
`--shot-delay`, `--max-time` and `--pause-at` are wall-clock: the pause screen
sets `Time.timeScale = 0`, so game time stops with it.

## Automated end-to-end test

    tools/e2e_test.py [full|melee|pacifist|backtrack|all]

Plays the game with the built-in bot and asserts what actually happened. The
bot is a *player*, not a fast-forward: it runs at real time and taps no faster
than a person can (attacks about three a second, direction held, a jump or two
per level), so a pass means a person can do the same. There is deliberately no
way to speed the simulation up. About eight minutes for all four scenarios.

- **full** - title screen through all six levels to the ending video. Asserts
  no crash, every level reached, completion, no level cleared suspiciously fast
  (which catches walking backwards out of one), the splash and ending videos,
  the intro cinematic not being skipped, the right music track on each level,
  footsteps, jumps, punches, deaths, the 9mm dropping at 400+ will power with
  its holster sound and being fired afterwards, a screenshot per level, and
  that none of those frames is black or blown out.
- **melee** - level 5 with fists only. The fist does 0.25 against 1.0-1.5
  health, so a patient takes four punches and a doctor six, and everything
  screams on the way down. Level 5 is used because it has the whole enemy mix.
- **pacifist** - never attacks, on level 5. Must die and restart.
- **backtrack** - walks back out of levels 2-4, each of which has a second
  exit trigger at the entrance that loads MainMenu. Leaving that way must
  return to the title without counting as finishing. Level 5 is the control,
  and it goes the other way: *both* its exits are MainMenu, and LoadScene
  raises the ending flag on any departure from Level5, so walking six units
  left off the spawn ends the game. That is the original's behaviour, kept.

Bot flags: `--bot`, `--pacifist`, `--backtrack`, `--log-audio`,
`--max-time <s>`, `--shot-each <dir>`. The suite passes `--target` to
`e2e_test.py`, not to the game.

## Builds

    cd port && make                 # native Linux binary
    make windows                    # cross-compiled .exe (mingw, fully static)
    tools/build_appimage.sh         # Relapse-Resistance-x86_64.AppImage
    cd android && ./gradlew assembleDebug    # .apk, all four ABIs
    tools/build_ios.sh              # Relapse-Resistance.ipa, arm64

## iOS, built on Linux

There is no Mac in this project and none is needed. `tools/build_ios.sh`
cross-compiles with stock clang and lld - lld speaks Mach-O - against an
iPhoneOS SDK sysroot, and signs with `ldid`. Paths are overridable:
`IOS_TOOLCHAIN` (default `~/ios-toolchain`), `IOS_SDK`, and `SDL2_SRC`
pointing at an SDL2 source tree, which the toolchain's
`build-sdl2-ios.sh` compiles statically.

The renderer is the Android GLES 3.0 path unchanged; iOS keeps OpenGL ES
working, deprecated, through iPadOS 18, and the build is loud about it - 53
deprecation warnings and no errors. Assets need no path handling either:
SDL_RWFromFile resolves a relative read-only path against the app bundle on
Apple platforms just as it resolves one against the APK on Android, so the
shipped default of `data` finds `Relapse.app/data`.

Three things had to be dealt with that a Mac would have hidden:

- **Per-file ARC.** SDL2's `.m` files are ARC and its `.c` files are manual
  retain/release; upstream's CMake sets `-fobjc-arc` per extension and so does
  the build script. One global setting fails whichever way it is set.
- **The `@available` builtins.** `__isPlatformVersionAtLeast` lives in Apple's
  compiler-rt, which Ubuntu's clang does not ship, and SDL's MFi joystick code
  calls it. The toolchain's `compat/availability.c` supplies it, reading
  `kern.osproductversion` exactly as the real one does.
- **The launch screen.** An empty `UILaunchScreen` dict in Info.plist is what
  stops iOS running the app letterboxed in compatibility mode. The alternative
  is a compiled storyboard, which needs `actool`, which needs a Mac.

The `.ipa` is ad-hoc signed, which is only enough to be well-formed: it is
re-signed on the device by SideStore with a free Apple developer certificate,
and that certificate expires every 7 days.

`android/app/jni/src` symlinks the port's sources - it must never hold copies,
or the APK silently ships whatever the sources looked like when they were
copied.

The Windows build is a single self-contained .exe - SDL2 and the mingw runtime
are linked statically, so there is no DLL to ship alongside. The AppImage
bundles SDL2 but deliberately not the GL stack, which must come from the host.

Every platform is gated by the same test suite:

    tools/test_platforms.sh         # linux, appimage, windows, android

| target | how it runs |
|---|---|
| linux | the native binary |
| appimage | the shipped AppImage, as a user would |
| windows | the .exe on a real Windows 11 box over SSH |
| android | the APK on a device or emulator, driven over adb |

The Android runner pins `ANDROID_SERIAL`: with more than one device attached
every `adb` call fails for a reason that has nothing to do with the build, and
the whole suite reports red. It has been run against both an x86_64 emulator
and an arm64 NVIDIA Shield.

Linux completes the playthrough in 275.8s. It was 225.5s until the fist stopped
doing five times its real damage: enemies now take four to six punches, so the
bot has to stand and fight instead of walking past everything. Re-time the
other three targets against the new figure.

## Asset pipeline

    tools/pack.py        assets meshes <level> port/data/<level>.pak
    tools/pack_player.py assets meshes animations level1 port/data/player.ppak
    tools/pack_game.py   assets port/data/game.gpak

- `<level>.pak` - textures as raw RGBA, meshes as de-stripped triangle lists,
  materials, one node per drawable with a baked world matrix, the scene camera,
  the camera-follower bounds, enemy spawn parameters and the level exit.
- `player.ppak` - 34-node skeleton, skinned mesh with weights and bind poses,
  weapon attachments bound to wrist joints, and 37 animation clips.
- `game.gpak` - HUD and enemy sprite atlases with precomputed UVs, plus all
  audio decoded to 22.05 kHz mono PCM16 (no codec needed at runtime).

## Working

- The original title screen: cross-fading intro plates, scratched overlay,
  logo, PLAY, menu music.
- All six levels render with correct geometry, UVs and materials.
- Skinned, animated player: walk / idle / jump / punch, weapon swapping, with
  the 9mm and M16 riding the wrist joints.
- Sprite enemies (patients, orderlies, doctors) spawned from the original
  per-level frequencies and counts, running EnemyController's actual state
  machine - WalkingTowards, SpottedPlayer, Advancing, Attacking, Retreating -
  with per-level spot/attack distances, retreat times and attacks-per-advance,
  and front/back hit and death animations at the original 14 fps.
- Weapon drops on the original thresholds: the 9mm at 400 will power points,
  the M16 at 1200, one drop live at a time, picked up by walking over it.
- Combat both ways, death and restart, will power scoring.
- The original HUD: tolerance percentage, pulsing heart, will power points,
  weapon icon, "YOU RELAPSED".
- Camera follower with the original per-level bounds; walking into a level exit
  loads the next level, and a MainMenu exit returns to the title.
- Audio: per-level music, footsteps, punches, gunshots, screams.

## Not yet

- The intro cinematic and the ending video (both ship as H.264 .m4v; the
  runtime has no video decoder).
- The extras/loading screens and high-score menus.
- No collision against level geometry, so furniture can be walked through;
  movement is bounded by the level's camera range and exit instead.
- level0 (the padded cell) opens inside geometry: its camera belongs to the
  intro cinematic, so the game starts on level1.

## Build

Any Linux with g++, make and libsdl2-dev builds it:

    cd port && make

The included `Dockerfile` gives the same result anywhere without installing
anything on the host (SteamOS included, where the root filesystem has no
compiler or headers):

    docker build -t relapse-build .
    docker run --rm -v "$PWD":/work relapse-build make -C port

The binary then runs natively on the host - no container at runtime. This
project was originally developed on SteamOS inside a distrobox; nothing
depends on that setup.
