# Where the writeup material is

Synced from the Legion Go 2 for the blog writeup. Everything here is either the
project's own audit documents or evidence they cite.

## Start here — the narrative is already written

| File | What it gives you |
|---|---|
| `FIDELITY.md` | **The spine of the story.** 17 defects, each with the decompiled `file:line` that proves it, plus the essays on evidence tiers, on matching-decompilation vs reimplementation, and on what can and cannot be proven without the original hardware. |
| `COVERAGE.md` | All 33 decompiled classes against what the port implements. Good for the "how much of a 2009 game is actually in here" angle. |
| `README.md` | The teardown half: source provenance and hashes, why off-the-shelf tools failed, the extractor commands, the asset pipeline, controls, build targets. |
| `TESTPLAN.md` | What was verified against the reference capture, including the rows that later turned out to be wrong. |
| `docs/index.html` | The interactive report — filterable defect ledger, class board, pipeline. Open it in a browser; it needs nothing external. |
| `relapse-teardown.pdf` | Same report as 13 printable pages, all defects expanded. |

## The strongest beats, if you want a running order

1. **The format nobody could read.** Unity serialized-file v6: no type trees, no
   version string. Field *order* recovered from the armv6 binary's own field-name
   strings in registration order; field *widths* pinned by four invariants that
   cannot hold by accident (a parse must consume the object exactly; texture
   dimensions are powers of two; mesh indices < vertex count; normals unit length).
   1,354 objects, 0 failures. — `README.md`
2. **D1, the transposed weapon table.** The decompiler's parameter *names* lied;
   the argument *order* didn't. The fist was doing 5× its real damage, the rifle
   40×, and the automated test had been built on the wrong numbers, so fixing the
   bug broke the test. — `FIDELITY.md` D1
3. **D5, the jump that was never a jump.** `ActorController.Update` pins Y to 0
   every frame, unconditionally. The port had invented a whole ballistic arc. The
   original's jump is an animation, a sound, and an invulnerability frame. — D5
4. **D14, the most useful negative result.** Two classes on the "missing" list are
   unreachable in the shipped build — implementing them would have made the port
   *less* faithful. Sixteen methods of work correctly not done. — D14
5. **D8, where faithful and correct disagree.** Level 5 rolls the ending if you
   walk six units the wrong way, because `LoadScene` raises the ending flag on any
   departure from Level5. Kept on purpose; the test premise was corrected instead. — D8
6. **The rule that would have prevented most of it.** Every defect came from a
   constant that lived in *code* and was retyped by hand. Values read from the
   shipped scene data at pack time never drifted. — `FIDELITY.md`

## Evidence you can screenshot

- `port/shots/` — the port's own captures, one per level.
- `reference/frames/` — stills from the original-game capture.
- `reference/playthrough.mkv` — the four-minute phone capture of the 2009 game.
- `media/` — the shipped icons, splash and ending video frames.

## Two cautions before publishing

- **`src/AssemblyCSharp/`** is decompiled proprietary assembly — 5,232 lines of it.
  It is deliberately gitignored in the project for that reason, and it is included
  here only because it is the thing every citation points at. Quote short excerpts
  if you must; don't republish the tree.
- The game's code, art and music remain the property of Shady Games / DS Media
  Labs. The `.ipa` itself and the extracted asset trees (`extracted/`, `assets/`,
  `meshes/`) were **not** synced — they are large and regenerable from your own
  copy of the IPA.

## Not synced (regenerable)

`venv/`, `extracted/`, `assets/`, `meshes/`, `scenes/`, `animations/`, `dist/`,
`android/app/build/`, `port/data/*.pak`, the compiled binaries. Rebuild with the
commands in `README.md`; the packs come from `tools/pack*.py`.
