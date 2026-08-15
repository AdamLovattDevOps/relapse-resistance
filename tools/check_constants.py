#!/usr/bin/env python3
"""Assert that the constants hand-copied into port/src/game.h still match the
decompiled C# they came from.

The weapon table was wrong for months: Weapon's constructor is

    Weapon(type, automatic, effectiveRange, damage, defaultAmmo)

and the port had been reading each weapon's *range* as its *damage*, so the
fist did 1.25 instead of 0.25 and the rifle 20 instead of 0.5. Nothing caught
it because nothing compared the two files. This does.

    tools/check_constants.py [src/AssemblyCSharp] [port/src/game.h]

Exits non-zero on any mismatch. Needs src/, which is gitignored and produced by
the extractors, so this is a developer/CI check and not part of the build - the
port must still compile from a bare clone.
"""
import os
import re
import sys


def parse_weapons(src):
    """WeaponFactory's constructor -> {name: (range, damage)}."""
    text = open(os.path.join(src, "WeaponFactory.cs"), encoding="utf-8").read()
    out = {}
    for m in re.finditer(
            r"new\s+Weapon\(\s*WeaponType\.(\w+)\s*,\s*automatic:\s*(?:true|false)\s*,"
            r"\s*([0-9.]+)f?\s*,\s*([0-9.]+)f?\s*,", text):
        out[m.group(1)] = (float(m.group(2)), float(m.group(3)))
    if not out:
        sys.exit("check_constants: parsed no weapons out of WeaponFactory.cs")
    return out


def parse_awards(src):
    """ActorController.AttackSucceeded's switch -> {EnemyType: points}."""
    text = open(os.path.join(src, "ActorController.cs"), encoding="utf-8").read()
    body = text[text.index("public void AttackSucceeded"):]
    body = body[:body.index("private void ResetMovementState")]
    out = {}
    for m in re.finditer(r"case\s+EnemyType\.(\w+):\s*num\s*\+=\s*(\d+);", body):
        out[m.group(1)] = int(m.group(2))
    if not out:
        sys.exit("check_constants: parsed no awards out of AttackSucceeded")
    return out


def parse_thresholds(src):
    """WeaponDropManager: the two point gates and the despawn timeout."""
    text = open(os.path.join(src, "WeaponDropManager.cs"), encoding="utf-8").read()
    gates = [int(v) for v in re.findall(r"@int\s*>=\s*(\d+)", text)]
    timeout = re.search(r"weaponTimeOut\s*>=\s*([0-9.]+)f", text)
    return gates, float(timeout.group(1)) if timeout else None


def parse_game_h(path):
    """Every `name = <number>` initialiser inside struct GameRules."""
    text = open(path, encoding="utf-8").read()
    body = text[text.index("struct GameRules"):]
    body = body[:body.index("};")]
    out = {}
    for m in re.finditer(r"(\w+)\s*=\s*(-?[0-9.]+)f?\s*[,;]", body):
        out[m.group(1)] = float(m.group(2))
    return out


def main(src, game_h):
    weapons = parse_weapons(src)
    awards = parse_awards(src)
    gates, timeout = parse_thresholds(src)
    have = parse_game_h(game_h)

    # (game.h field, expected value, where it came from)
    expect = [
        ("fist_range",        weapons["Fist"][0],     "WeaponFactory Fist effectiveRange"),
        ("fist_damage",       weapons["Fist"][1],     "WeaponFactory Fist damage"),
        ("gun_range",         weapons["HandGun"][0],  "WeaponFactory HandGun effectiveRange"),
        ("gun_damage",        weapons["HandGun"][1],  "WeaponFactory HandGun damage"),
        ("rifle_range",       weapons["Rifle"][0],    "WeaponFactory Rifle effectiveRange"),
        ("rifle_damage",      weapons["Rifle"][1],    "WeaponFactory Rifle damage"),
        ("enemy_fist_damage", weapons["Fist"][1],     "enemies swing the Fist"),
        ("award_patient",     awards["Patient"],      "AttackSucceeded Patient"),
        ("award_doctor",      awards["Doctor"],       "AttackSucceeded Doctor"),
        ("award_orderly",     awards["Orderly"],      "AttackSucceeded Orderly"),
        ("handgun_at",        gates[0],               "DropNextWeapon handgun gate"),
        ("rifle_at",          gates[1],               "DropNextWeapon rifle gate"),
        ("drop_timeout",      timeout,                "WeaponDropManager despawn"),
    ]

    bad = 0
    for field, want, origin in expect:
        got = have.get(field)
        if got is None:
            print(f"MISSING  GameRules.{field:18s} (expected {want}, from {origin})")
            bad += 1
        elif abs(got - want) > 1e-6:
            print(f"DRIFT    GameRules.{field:18s} is {got}, should be {want} ({origin})")
            bad += 1
        else:
            print(f"ok       GameRules.{field:18s} = {got}")

    if bad:
        print(f"\n{bad} constant(s) do not match the decompiled source.")
        return 1
    print(f"\nall {len(expect)} constants match {src}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else "src/AssemblyCSharp",
                  sys.argv[2] if len(sys.argv) > 2 else "port/src/game.h"))
