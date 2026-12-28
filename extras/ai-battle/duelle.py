#!/usr/bin/env python3
# Copyright (C) 2026 Settlers Freaks (sf-team at siedler25.org)
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Vergleicht viele Werte der AdvancedAI in Duellen.

Eine Seite spielt mit den geänderten Werten, die andere ohne, und jede Partie läuft auch mit
vertauschten Seiten. Fertige Partien im Ausgabeordner werden nicht wiederholt.

Beispiel:
  duelle.py --binary build/bin/ai-battle --maps a.swd b.swd --variants v.txt --seeds 1 2 --out erg

Zeile der Variantendatei: name schluessel=wert [schluessel=wert ...]
"""

import argparse
import json
import math
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--binary", help="Pfad zu ai-battle")
    parser.add_argument("--maps", nargs="*", default=[])
    parser.add_argument("--variants", required=True, type=Path)
    parser.add_argument("--seeds", nargs="*", type=int, default=[1])
    parser.add_argument("--wares", default="low")
    parser.add_argument("--settings", help="INI-Datei mit Addons")
    parser.add_argument("--max-gf", type=int, default=240000)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--only-table", action="store_true", help="nur vorhandene Partien auswerten")
    args = parser.parse_args()
    if not args.only_table and not (args.binary and args.maps):
        parser.error("--binary und --maps fehlen")
    return args


def read_variants(path):
    lines = (line.split() for line in path.read_text(encoding="utf-8").splitlines())
    return {words[0]: words[1:] for words in lines if words and not words[0].startswith("#")}


def play(args, variant, map_path, seed, seat):
    # Karten aus verschiedenen Ordnern dürfen gleich heißen
    map_name = f"{Path(map_path).parent.name}-{Path(map_path).stem}"
    result = args.out / f"{variant}__{map_name}__{seed}__{seat}.json"
    if result.exists():
        return True
    env = dict(os.environ)
    env[f"RTTR_AI_PARAMS_P{seat}"] = str(args.out / f"{variant}.par")
    env[f"RTTR_AI_PARAMS_P{1 - seat}"] = str(args.out / "leer.par")
    unfinished = result.with_suffix(".tmp")
    command = [args.binary, "--map", map_path, "--ai", "advai", "--ai", "advai", "--start_wares", args.wares,
               "--maxGF", str(args.max_gf), "--quiet", "--random_init", str(seed), "--random_ai_init", str(seed),
               "--result", str(unfinished)]
    if args.settings:
        command += ["--settings", args.settings]
    done = subprocess.run(command, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    if done.returncode != 0 or not unfinished.exists():
        return False
    unfinished.replace(result)
    return True


def play_all(args, variants):
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "leer.par").write_text("", encoding="utf-8")
    for name, values in variants.items():
        (args.out / f"{name}.par").write_text("\n".join(values) + "\n", encoding="utf-8")
    games = [(name, map_path, seed, seat)
             for seed in args.seeds for map_path in args.maps for name in variants for seat in (0, 1)]
    with ThreadPoolExecutor(args.jobs) as executor:
        failed = list(executor.map(lambda game: play(args, *game), games)).count(False)
    if failed:
        print(f"{failed} von {len(games)} Partien fehlgeschlagen")


def print_table(args, variants):
    # Oft gewinnt derselbe Startplatz mit und ohne Änderung. Erst das Paar mit vertauschten Seiten zeigt
    # einen Unterschied.
    outcomes = {name: {} for name in variants}
    for path in args.out.glob("*__*.json"):
        name, map_name, seed, seat = path.stem.split("__")
        if name in outcomes:
            winner = json.loads(path.read_text(encoding="utf-8")).get("winner")
            value = 0 if winner not in (0, 1) else (1 if winner == int(seat) else -1)
            outcomes[name].setdefault((map_name, seed), {})[seat] = value
    rows = []
    for name, games in outcomes.items():
        values = [value for pair in games.values() for value in pair.values()]
        pairs = [sum(pair.values()) for pair in games.values() if len(pair) == 2]
        score = sum(pairs) / math.sqrt(max(1, sum(pair * pair for pair in pairs)))
        rows.append((score, name, values, pairs))
    for score, name, values, pairs in sorted(rows, key=lambda row: -row[0]):
        better, worse = sum(pair > 0 for pair in pairs), sum(pair < 0 for pair in pairs)
        print(f"{name:20} {values.count(1):4}:{values.count(-1):<4} offen {values.count(0):3}  "
              f"Paare {len(pairs):4}, besser {better:3}, schlechter {worse:3}  z={score:+.1f}  "
              f"{' '.join(variants[name])}")


def main():
    args = parse_args()
    variants = read_variants(args.variants)
    if not args.only_table:
        play_all(args, variants)
    print_table(args, variants)


if __name__ == "__main__":
    main()
