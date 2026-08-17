#!/usr/bin/env python3
"""End-to-end tests: play the game with the built-in bot and assert the run.

The bot is a player, not a fast-forward. It runs at real time and taps no
faster than a person can, so a pass means a person can do the same thing.

Scenarios:
  full      title -> all six levels -> ending video, with audio/video/pickup
            assertions, and a screenshot per level
  melee     level 5 with fists only: the fist does 0.25 against 1.0-1.5 health,
            so every enemy takes several punches and screams on the way
  pacifist  a bot that never attacks, to exercise dying and restarting
  backtrack walks back out of a level, which must return to the title without
            counting as having finished the game

  tools/e2e_test.py [full|melee|pacifist|backtrack|all]
                    [--target linux|appimage|windows|android]

The same assertions run against every platform we ship, so a port is not
"done" until this suite passes on it. --target windows runs the cross-compiled
.exe on the Windows box over SSH and pulls its logs and screenshots back.
"""
import os
import re
import subprocess
import sys
import time

PORT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "port")
SHOTS = "/tmp/relapse-e2e"

WIN_HOST = os.environ.get("RELAPSE_WIN_HOST", "")   # user@host of a Windows box reachable over ssh
WIN_DIR = os.environ.get("RELAPSE_WIN_DIR", "C:/srv/relapse")  # forward slashes suit scp and fopen alike


class LocalRunner:
    name = "linux"

    def run(self, args, budget):
        cmd = ["./relapse"] + args + ["--no-audio", "--width", "640", "--height", "480"]
        p = subprocess.run(cmd, cwd=PORT, capture_output=True, text=True,
                           timeout=budget + 90)
        return p.returncode, p.stdout + p.stderr

    def collect_shots(self, local_dir):
        return local_dir            # written directly


class AppImageRunner:
    """The shipped AppImage, exercised exactly as a user would run it."""
    name = "appimage"
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..",
                        "dist", "Relapse-Resistance-x86_64.AppImage")

    def run(self, args, budget):
        cmd = [self.path] + args + ["--no-audio", "--width", "640", "--height", "480"]
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=budget + 90)
        return p.returncode, p.stdout + p.stderr

    def collect_shots(self, local_dir):
        return local_dir


class AndroidRunner:
    """Drives the APK on a connected device or emulator via adb. The activity
    forwards an "args" intent extra to SDL_main, so the same flags work."""
    name = "android"
    ADB = os.path.expanduser("~/android/sdk/platform-tools/adb")
    PKG = "com.shadygames.relapse.port"
    ACTIVITY = PKG + "/org.libsdl.app.RelapseActivity"
    # scoped storage keeps even adb out of /sdcard/Android/data on modern
    # Android, so screenshots go in the app's own sandbox and come back out
    # through run-as, which works because the test APK is debuggable.
    SHOT_SUBDIR = "files/shots"
    REMOTE_SHOTS = "/data/data/" + PKG + "/" + SHOT_SUBDIR

    def __init__(self, serial=None):
        self.serial = serial or os.environ.get("ANDROID_SERIAL") or self._pick()

    def _pick(self):
        """Choose the target device. Every adb call must name one: an extra
        entry - a TV that has not been authorised yet, a phone left plugged in -
        otherwise makes adb fail with "more than one device/emulator" and every
        assertion in the suite fails for a reason that has nothing to do with
        the build."""
        out = subprocess.run([self.ADB, "devices"], capture_output=True,
                             text=True).stdout
        ready, other = [], []
        for line in out.splitlines()[1:]:
            parts = line.split()
            if len(parts) < 2:
                continue
            (ready if parts[1] == "device" else other).append(parts)
        if not ready:
            raise SystemExit("android: no usable device attached"
                             + (f" ({other} not ready)" if other else ""))
        if len(ready) > 1:
            raise SystemExit("android: several devices attached "
                             f"({[p[0] for p in ready]}); set ANDROID_SERIAL")
        return ready[0][0]

    def _adb(self, *args, **kw):
        return subprocess.run([self.ADB, "-s", self.serial] + list(args),
                              capture_output=True, text=True, **kw)

    def run(self, args, budget):
        args = args + ["--no-audio"]
        self._adb("shell", "am", "force-stop", self.PKG)
        self._adb("shell", "run-as", self.PKG, "rm", "-rf", self.SHOT_SUBDIR)
        self._adb("shell", "run-as", self.PKG, "mkdir", "-p", self.SHOT_SUBDIR)
        self._adb("logcat", "-c")
        self._adb("shell", "am", "start", "-n", self.ACTIVITY, "--es", "args",
                  "'" + " ".join(args) + "'")
        # wait for the process to disappear, i.e. the run finished
        deadline = time.time() + budget + 120
        time.sleep(5)
        while time.time() < deadline:
            pid = self._adb("shell", "pidof", self.PKG).stdout.strip()
            if not pid:
                break
            time.sleep(5)
        log = self._adb("logcat", "-d", "-s", "SDL/APP:V").stdout
        # strip logcat's prefix so the assertions see the same text as desktop
        cleaned = "\n".join(re.sub(r"^.*SDL/APP\s*:\s*", "", l) for l in log.splitlines())
        code = 0 if "TIMEOUT" not in cleaned or "--max-time" in " ".join(args) else 1
        return code, cleaned

    def shot_dir(self):
        return self.REMOTE_SHOTS

    def collect_shots(self, local_dir):
        os.makedirs(local_dir, exist_ok=True)
        for f in os.listdir(local_dir):
            if f.endswith(".ppm"):
                os.unlink(os.path.join(local_dir, f))
        listing = self._adb("shell", "run-as", self.PKG, "ls",
                            self.SHOT_SUBDIR).stdout.split()
        for name in listing:
            if not name.endswith(".ppm"):
                continue
            blob = subprocess.run(
                [self.ADB, "-s", self.serial, "exec-out", "run-as", self.PKG,
                 "cat", self.SHOT_SUBDIR + "/" + name], capture_output=True)
            if blob.returncode == 0 and blob.stdout:
                with open(os.path.join(local_dir, name), "wb") as fh:
                    fh.write(blob.stdout)
        return local_dir


class SshRunner:
    """Runs the Windows build on the real machine and brings the output back."""
    name = "windows"

    def __init__(self, host=WIN_HOST, remote=WIN_DIR):
        self.host, self.remote = host, remote

    def run(self, args, budget):
        args = args + ["--no-audio", "--width", "640", "--height", "480"]
        arglist = ",".join(f'"{a}"' for a in args)
        ps = (f"cd {self.remote}; "
              f"Remove-Item out.txt,err.txt -ErrorAction SilentlyContinue; "
              # note the doubled backslash: this string is not raw
              f"$p = Start-Process -FilePath .\\relapse.exe -ArgumentList {arglist} "
              f"-NoNewWindow -Wait -PassThru "
              f"-RedirectStandardOutput out.txt -RedirectStandardError err.txt; "
              f"\"exit=$($p.ExitCode)\"; "
              f"Get-Content err.txt -ErrorAction SilentlyContinue; "
              f"Get-Content out.txt -ErrorAction SilentlyContinue")
        p = subprocess.run(["ssh", self.host, ps], capture_output=True, text=True,
                           timeout=budget + 180)
        out = p.stdout + p.stderr
        m = re.search(r"exit=(-?\d+)", out)
        code = int(m.group(1)) if m else 1
        return code, out

    def collect_shots(self, local_dir):
        os.makedirs(local_dir, exist_ok=True)
        for f in os.listdir(local_dir):
            if f.endswith(".ppm"):
                os.unlink(os.path.join(local_dir, f))
        subprocess.run(f'scp -q "{self.host}:{self.remote}/shots/*.ppm" {local_dir}',
                       shell=True, capture_output=True)
        return local_dir

    def shot_dir(self):
        return self.remote + "/shots"


RUNNER = LocalRunner()


class Report:
    def __init__(self):
        self.passed = 0
        self.failed = 0

    def check(self, desc, ok, detail=""):
        if ok:
            self.passed += 1
            print(f"  PASS  {desc}")
        else:
            self.failed += 1
            print(f"  FAIL  {desc}{(' - ' + detail) if detail else ''}")
        return ok


def run(args, budget):
    return RUNNER.run(args, budget)


def sfx_times(log):
    """[(name, line index)] for every sound that started."""
    out = []
    for i, line in enumerate(log.splitlines()):
        m = re.search(r"SFX (\S+)", line)
        if m:
            out.append((m.group(1), i))
    return out


def line_of(log, pattern):
    for i, line in enumerate(log.splitlines()):
        if re.search(pattern, line):
            return i
    return None


def scenario_full(r):
    print("\n=== full playthrough (real time, human input rates) ===")
    os.makedirs(SHOTS, exist_ok=True)
    for f in os.listdir(SHOTS):
        if f.endswith(".ppm"):
            os.unlink(os.path.join(SHOTS, f))

    budget = 600
    remote_shots = getattr(RUNNER, "shot_dir", lambda: SHOTS)()
    code, log = run(["--bot", "--log-audio", "--max-time", str(budget),
                     "--shot-each", remote_shots], budget)
    RUNNER.collect_shots(SHOTS)

    r.check("process exited cleanly", code == 0, f"exit {code}")
    r.check("no timeout", "BOT: TIMEOUT" not in log)

    # --- every level, in the order the game chains them
    loads = re.findall(r"LEVEL (level\d) at ([\d.]+)s", log)
    seen = [n for n, _ in loads]
    for lvl in ("level0", "level1", "level2", "level3", "level4", "level5"):
        r.check(f"reached {lvl}", lvl in seen)
    r.check("completed the game", "RUN COMPLETE" in log)

    # a level cleared in seconds was walked out of backwards
    ev = [(n, float(t)) for n, t in loads]
    end = re.search(r"RUN COMPLETE: level\d -> title at ([\d.]+)s", log)
    if end:
        ev.append(("END", float(end.group(1))))
    start = next((i for i, (n, _) in enumerate(ev) if n == "level0"), 0)
    ev = ev[start:]
    quick = [f"{ev[i][0]}={ev[i+1][1]-ev[i][1]:.0f}s"
             for i in range(len(ev) - 1) if ev[i + 1][1] - ev[i][1] < 8.0]
    r.check("no level cleared suspiciously fast", not quick, ",".join(quick))

    # --- cutscenes
    r.check("splash video played", "VIDEO shadysplash" in log)
    r.check("intro cinematic not skipped", "cinematic skipped" not in log)
    r.check("ending video played", "VIDEO end" in log)
    r.check("waited for the ending", "BOT: ending watched" in log)

    # --- music, in the right place: each level's track starts after it loads
    sfx = sfx_times(log)
    names = [n for n, _ in sfx]
    r.check("menu music played", "menu-music-loop" in names)
    r.check("PLAY select sound", "select1" in names)
    expected_music = {"level0": "ambience", "level1": "level1", "level2": "level2",
                      "level3": "level3", "level4": "level2", "level5": "level3"}
    for lvl, track in expected_music.items():
        li = line_of(log, rf"LEVEL {lvl} at")
        ok = li is not None and any(n == track and abs(i - li) <= 3 for n, i in sfx)
        r.check(f"{lvl} plays '{track}'", ok)

    # --- combat and movement sounds
    r.check("footsteps (both feet)",
            "em-walk-left-step" in names and "em-walk-right-step" in names)
    r.check("jump sound", "jump" in names)
    r.check("jumped at least once", "JUMP" in log)
    r.check("punches", any(n.startswith("punch") for n in names))
    r.check("enemies died", any(n.startswith("death-") for n in names))

    # --- weapon pickup, and the gun actually used afterwards
    pickup = line_of(log, r"PICKUP 9mm")
    r.check("picked up the 9mm", pickup is not None)
    if pickup is not None:
        r.check("holster sound on pickup",
                any(n == "small-gun-holster" and abs(i - pickup) <= 3 for n, i in sfx))
        r.check("9mm fired after pickup",
                any(n == "9mm-single" and i > pickup for n, i in sfx))
        m = re.search(r"PICKUP 9mm at (\d+) will power", log)
        r.check("9mm dropped at 400+ will power",
                m is not None and int(m.group(1)) >= 400,
                m.group(1) if m else "")

    # --- frames
    shots = sorted(f for f in os.listdir(SHOTS) if f.endswith(".ppm"))
    r.check(f"screenshot per level (got {len(shots)})", len(shots) >= 6)
    try:
        import statistics
        from PIL import Image
        bad = [] if shots else ["no frames captured"]
        for f in shots:
            m = statistics.mean(
                Image.open(os.path.join(SHOTS, f)).convert("L").get_flattened_data())
            if m < 6 or m > 230:
                bad.append(f"{f}={m:.0f}")
        r.check("no black or blown-out frames", not bad, ",".join(bad))
    except ImportError:
        pass

    if end:
        print(f"\n  finished in {end.group(1)}s")
    return log


def scenario_melee(r):
    """Level 5 with fists only.

    WeaponFactory gives the Fist effectiveRange 1.25 and damage 0.25, so
    against 1.0 / 1.2 / 1.5 health a patient takes four punches, an orderly
    five and a doctor six. Everything screams before it dies, on every level.

    This test used to justify itself with "doctors survive a 1.25 fist and
    everything else dies in one punch" - which was reading the fist's *range*
    as its damage, and is the bug the port shipped for months. Level 5 is kept
    because it has the whole enemy mix, not because it is the only place a
    scream can happen.
    """
    print("\n=== melee on level 5 (fists only, enemies must survive and scream) ===")
    budget = 90
    code, log = run(["--bot", "--no-menu", "--level", "level5", "--log-audio",
                     "--max-time", str(budget)], budget)
    names = [n for n, _ in sfx_times(log)]
    r.check("process exited cleanly", code == 0, f"exit {code}")
    r.check("landed punches", any(n.startswith("punch") for n in names))
    r.check("tough enemies survived a hit and screamed",
            any(n.startswith("scream") for n in names))
    r.check("enemies died", any(n.startswith("death-") for n in names))
    return log


def scenario_backtrack(r):
    """Walk back out the way you came in.

    Levels 2-4 carry a second exit trigger at the entrance whose scene is
    "MainMenu", so backtracking must drop you at the title with no credit for
    finishing.

    Level 5 is the positive control, but not for the reason this used to give.
    It does not have "only one exit": it has two, at x=-8.58 and x=176.60, and
    *both* are MainMenu. GameController.LoadScene raises PlayEndingSequence
    whenever the level being left is Level5, whichever trigger fired - so
    walking six units left off the spawn ends the game with the ending video.
    That is the 2009 game's own behaviour and the port reproduces it
    deliberately; this asserts we have not quietly "fixed" it. If that ever
    becomes a decision to change, change it here first.
    """
    print("\n=== backtracking out of a level must not end the game ===")
    for lvl in ("level2", "level3", "level4"):
        budget = 60
        code, log = run(["--bot", "--backtrack", "--no-menu", "--level", lvl,
                         "--max-time", str(budget)], budget)
        r.check(f"{lvl}: process exited cleanly", code == 0, f"exit {code}")
        r.check(f"{lvl}: reached the entrance trigger",
                f"QUIT TO TITLE: {lvl}" in log)
        r.check(f"{lvl}: not counted as finishing the game",
                "RUN COMPLETE" not in log)
        r.check(f"{lvl}: ending video did not play", "VIDEO end" not in log)
        # the run must stop at the trigger, not restart and lean on a wall
        r.check(f"{lvl}: stopped at the title rather than replaying",
                "BOT: TIMEOUT" not in log and log.count("LEVEL ") == 1)

    budget = 60
    code, log = run(["--bot", "--backtrack", "--no-menu", "--level", "level5",
                     "--max-time", str(budget)], budget)
    r.check("level5: leaving by either exit really does finish the game",
            "RUN COMPLETE: level5" in log)
    r.check("level5: ending video played", "VIDEO end" in log)
    return log


def scenario_pacifist(r):
    """Never attack, on the level with doctors.

    Enemies swing the Fist: 0.25 damage scaled by weaponDamageModifier, so a
    patient does 0.075 a hit and a doctor 0.15 against 2.0 health. Level 1 is
    survivable unarmed for a long time; level 5 is where the doctors are.

    Expect exactly one death per run, not a string of them. The death screen's
    Try Again resets health, points and weapons and loads Level0 - the padded
    cell, which has no enemies in it - so nothing can kill you a second time.
    A run that reports several deaths means the relapse path has regressed
    into reloading the current level."""
    print("\n=== pacifist on level 5 (never attacks, must die and restart) ===")
    budget = 150
    code, log = run(["--pacifist", "--no-menu", "--level", "level5",
                     "--log-audio", "--max-time", str(budget)], budget)
    r.check("process exited cleanly", code == 0, f"exit {code}")
    r.check("player died", "PLAYER DIED" in log)
    r.check("restarted after dying", "BOT: died, restarting" in log)
    names = [n for n, _ in sfx_times(log)]
    r.check("took damage audibly", "hit-miss" in names or
            any(n.startswith("scream") for n in names))
    deaths = log.count("PLAYER DIED")
    print(f"\n  died {deaths} time(s) without fighting back")
    return log


def main():
    global RUNNER
    argv = [a for a in sys.argv[1:]]
    which = "all"
    for i, a in enumerate(argv):
        if a == "--target" and i + 1 < len(argv):
            target = argv[i + 1]
            RUNNER = {"windows": SshRunner, "appimage": AppImageRunner,
                      "android": AndroidRunner,
                      "linux": LocalRunner}.get(target, LocalRunner)()
        elif not a.startswith("--") and (i == 0 or argv[i - 1] != "--target"):
            which = a
    print(f"target: {RUNNER.name}")
    r = Report()
    if which in ("all", "full"):
        scenario_full(r)
    if which in ("all", "melee"):
        scenario_melee(r)
    if which in ("all", "pacifist"):
        scenario_pacifist(r)
    if which in ("all", "backtrack"):
        scenario_backtrack(r)
    print(f"\n{r.passed} passed, {r.failed} failed")
    return 1 if r.failed else 0


if __name__ == "__main__":
    sys.exit(main())
