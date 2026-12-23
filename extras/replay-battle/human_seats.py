#!/usr/bin/env python3
# Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Setzt eine KI in echten Partien auf den Platz eines Menschen und vergleicht sie mit ihm.

Die übrigen Menschen spielen ihre aufgezeichneten Befehle (s. GhostPlayer.h), die KIs der Partie spielen neu.
Jeder Platz eines Menschen wird einmal je KI gespielt. Verglichen wird mit dem Menschen, der dort wirklich
gespielt hat. Das geht genau, wenn die Partie in dieser Programmversion synchron läuft. Sonst dient der
nachgestellte Mensch auf demselben Platz als Vergleich, der später im Spiel schwächer ist als das Original.

Beispiel: python3 human_seats.py --exe build/bin/replay-battle --out ergebnis partie1.rpl partie2.rpl

Fertige Läufe im Ausgabeordner werden nicht wiederholt.
"""

import argparse
import concurrent.futures
import json
import os
import statistics
import subprocess
import sys
from pathlib import Path

GF_PER_MINUTE = 1200
MINUTES = (15, 30, 60, 90, 120)
VALUES = {
    "land": "Land",
    "produced": "Waren",
    "boards": "Bretter",
    "weapons": "Waffen",
    "coins": "Münzen",
    "military": "Militärstärke",
    "military_buildings": "Militärgebäude",
}
# Wer im Schnitt weniger Baustellen setzt, hat kaum mitgespielt
MIN_SITES_PER_HOUR = 50


def run(exe, replay, name, out, extra, max_gf):
    result = out / f"{name}.json"
    if not result.exists() or result.stat().st_size == 0:
        cmd = [str(exe), "--replay", str(replay), "--result", str(result), "--maxGF", str(max_gf), *extra]
        done = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        if done.returncode != 0:
            result.unlink(missing_ok=True)
            print(f"Fehler in {name}: {done.stderr.strip().splitlines()[-1:]}", file=sys.stderr)
            return None
    return json.loads(result.read_text(encoding="utf-8"))


def snapshots(game):
    return {s["gf"] // GF_PER_MINUTE: s["players"] for s in game["snapshots"]}


def humans(game):
    return [i for i, p in enumerate(game["players"]) if p and p["human"]]


def active_seats(game):
    min_sites = MIN_SITES_PER_HOUR * game["end_gf"] / (60 * GF_PER_MINUTE)
    return [i for i in humans(game) if game["players"][i].get("ghost", {}).get("sites", 0) >= min_sites]


def quartiles(values):
    values = sorted(values)
    return values[len(values) // 4], statistics.median(values), values[3 * len(values) // 4]


def fights(games):
    """Eroberte und verlorene Militärgebäude, nur gegen Menschen"""
    won = lost = defeated = 0
    for game, seat in games:
        last = game["snapshots"][-1]["players"]
        others = [i for i in humans(game) if i != seat]
        won += sum(last[seat]["captured"][i] for i in others)
        lost += sum(last[i]["captured"][seat] for i in others)
        defeated += game["players"][seat]["defeated_gf"] is not None
    return won, lost, defeated


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("replays", nargs="+", type=Path, help="Replays, die am Spielanfang beginnen")
    parser.add_argument("--exe", type=Path, required=True, help="Programm replay-battle")
    parser.add_argument("--out", type=Path, required=True, help="Ordner für Ergebnisse und Bericht")
    parser.add_argument("--ai", nargs="+", default=["advai", "aijh"])
    parser.add_argument("--minutes", type=int, default=120, help="Spielzeit je Partie")
    parser.add_argument("--jobs", type=int, default=os.cpu_count())
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    max_gf = args.minutes * GF_PER_MINUTE

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:

        def start(replay, name, *extra):
            return pool.submit(run, args.exe.resolve(), replay.resolve(), f"{replay.stem}_{name}", args.out, extra, max_gf)

        adapted = ("--live_ais", "--free_play", "--seed", "1")
        # Mit freiem Spiel greifen auch die KIs an, das Original braucht dagegen das aufgezeichnete Spielziel
        originals = {r: start(r, "original", "--strict") for r in args.replays}
        ghosts = {r: start(r, "ghost", *adapted) for r in args.replays}
        originals = {r: f.result() for r, f in originals.items()}
        ghosts = {r: f.result() for r, f in ghosts.items()}
        seats = [(r, s) for r in args.replays if originals[r] and ghosts[r] for s in active_seats(originals[r])]
        games = {
            (ai, r, s): start(r, f"{ai}_{s}", *adapted, "--ai", ai, "--seat", str(s)) for ai in args.ai for r, s in seats
        }
        games = {key: f.result() for key, f in games.items()}

    if not seats:
        sys.exit("In keiner Partie hat ein Mensch lange genug gespielt")
    synced = {r: originals[r]["async_gf"] is None for r, _ in seats}
    reference = {r: snapshots(originals[r] if synced[r] else ghosts[r]) for r in synced}
    lines = [
        "# KI auf dem Platz eines Menschen",
        "",
        f"{len(synced)} Partien, {len(seats)} Plätze. {sum(synced.values())} Partien laufen synchron, dort ist der Mensch "
        "exakt bekannt. In den übrigen ist es der nachgestellte Mensch.",
        "",
        "Werte im Verhältnis zum Menschen auf demselben Platz: Median (mittlere Hälfte der Plätze).",
    ]
    players = {ai: {(r, s): games[ai, r, s] for r, s in seats if games[ai, r, s]} for ai in args.ai}
    players["Nachgestellter Mensch"] = {(r, s): ghosts[r] for r, s in seats if synced[r]}
    for name, by_seat in players.items():
        lines += ["", f"## {name}", "", "| Minute | " + " | ".join(VALUES.values()) + " |"]
        lines.append("| --- " * (len(VALUES) + 1) + "|")
        for minute in MINUTES:
            cells = []
            for value in VALUES:
                ratios = []
                for (replay, seat), game in by_seat.items():
                    human = reference[replay].get(minute)
                    own = snapshots(game).get(minute)
                    if human and own and human[seat][value] > 0:
                        ratios.append(own[seat][value] / human[seat][value])
                if len(ratios) < 4:
                    cells.append("–")
                    continue
                low, median, high = quartiles(ratios)
                cells.append(f"{median:.0%} ({low:.0%}–{high:.0%})")
            lines.append(f"| {minute} | " + " | ".join(cells) + " |")
        won, lost, defeated = fights([(game, seat) for (_, seat), game in by_seat.items()])
        lines += ["", f"Gegen Menschen {won} Militärgebäude erobert, {lost} verloren, {defeated} Mal besiegt."]
    report = args.out / "bericht.md"
    report.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(report)


if __name__ == "__main__":
    main()
