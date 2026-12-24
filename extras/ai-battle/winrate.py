#!/usr/bin/env python3
# Copyright (C) 2026 Settlers Freaks (sf-team at siedler25.org)
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Misst die Siegquote der AdvancedAI in Partien bis zur Entscheidung.

Jede Kombination aus Karte, Startwaren und Saat wird mit getauschten
Startplätzen zweimal gespielt. Wer die Partie gewinnt, entscheidet allein die
Spiel-Engine (der Gegner ist besiegt). Partien, die bis --max-gf nicht
entschieden sind, zählen als offen und werden getrennt ausgewiesen.

Beispiel:
  winrate.py --binary build/bin/ai-battle --maps karten.txt --out ergebnis

Auf mehrere Rechner verteilen: überall mit denselben Angaben starten, nur --share
unterscheidet sich (hier 1 Teil und 3 Teile von 4). Danach zusammenführen:
  winrate.py ... --share 1/4 --out cloud
  winrate.py ... --share 2-4/4 --out pc
  winrate.py --merge cloud pc --out gesamt
"""

import argparse
import concurrent.futures
import hashlib
import json
import math
import os
import re
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path, PureWindowsPath

REPO = Path(__file__).resolve().parents[2]
WARES = ["vlow", "low", "normal", "alot"]
WARES_NAMES = {"vlow": "sehr wenig", "low": "wenig", "normal": "mittel", "alot": "viel"}
GF_PER_MINUTE = 1200
TACTIC_NAMES = {"pressure": "Dauerdruck", "land_elite": "Fläche und Elite", "safe_buildup": "Sicherer Aufbau"}
# Kennzahlen je Zeitpunkt: (Schlüssel, Bezeichnung, Minute)
MILESTONES = [
    ("boards", "Bretter produziert", 30),
    ("land", "Land", 60),
    ("produced", "Waren produziert", 60),
    ("military", "Militärstärke", 90),
    ("coins", "Münzen produziert", 90),
    ("weapons", "Waffen produziert", 90),
]
# Mediane menschlicher Spieler aus 50 nachgespielten Partien, je Startwaren in der Reihenfolge von WARES.
# Für "sehr wenig" und "viel" liegen nur 20 und 11 Spielverläufe vor.
HUMAN = {
    "boards": [101, 210, 222, 270],
    "land": [1975, 2950, 3335, 3323],
    "produced": [1461, 2573, 2775, 3635],
    "military": [93, 262, 273, 257],
    "coins": [31, 88, 125, 202],
    "weapons": [45, 122, 99, 222],
}


def read_maps(path):
    maps = []
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        file = Path(line)
        if not file.is_absolute():
            file = REPO / file
        if not file.exists():
            sys.exit(f"Karte nicht gefunden: {file}")
        maps.append(file)
    if not maps:
        sys.exit(f"Keine Karten in {path}")
    return maps


def play(binary, job, max_gf, timeout, sea_attack, economy_minutes, settings):
    env = dict(os.environ)
    # Würde auch den Gegner JH durch die AdvancedAI ersetzen
    env.pop("RTTR_USE_ADVAI", None)
    ais = ["advai", job["opponent"]]
    if job["seat"] == 1:
        ais.reverse()
    result = dict(job)
    start = time.monotonic()
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / "result.json"
        cmd = [str(binary), "--map", job["map"], "--ai", ais[0], "--ai", ais[1],
               "--start_wares", job["wares"], "--maxGF", str(max_gf), "--quiet",
               "--random_init", str(job["seed"]), "--random_ai_init", str(job["seed"]),
               "--result", str(out)]
        if sea_attack:
            cmd.insert(-2, "--sea_attack")
        if economy_minutes:
            cmd[-2:-2] = ["--objective", "economy", "--economy_minutes", str(economy_minutes)]
        if settings:
            cmd[-2:-2] = ["--settings", str(settings)]
        result["cmd"] = " ".join(cmd[:-2])
        try:
            proc = subprocess.run(cmd, env=env, cwd=tmp, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  timeout=timeout)
            if proc.returncode != 0 or not out.exists():
                result["outcome"] = "error"
                result["error"] = f"Exitcode {proc.returncode}: " + proc.stdout.decode(errors="replace")[-2000:]
            else:
                game = json.loads(out.read_text())
                result.update(game)
                if game["winner"] < 0:
                    result["outcome"] = "open"
                else:
                    result["outcome"] = "win" if game["winner"] == job["seat"] else "loss"
        except subprocess.TimeoutExpired:
            result["outcome"] = "error"
            result["error"] = f"Abbruch nach {timeout} s Rechenzeit"
    result["seconds"] = round(time.monotonic() - start, 1)
    return result


def wilson(wins, n):
    """95-%-Vertrauensbereich eines Anteils"""
    if n == 0:
        return 0.0, 1.0
    z = 1.96
    p = wins / n
    mid = p + z * z / (2 * n)
    half = z * math.sqrt(p * (1 - p) / n + z * z / (4 * n * n))
    return max(0.0, (mid - half) / (1 + z * z / n)), min(1.0, (mid + half) / (1 + z * z / n))


def map_name(game):
    """Kartenname ohne Ordner, auch für Partien von einem Windows-Rechner"""
    return PureWindowsPath(game["map"]).stem


def parse_share(text):
    """"2-4/4" -> ({1, 2, 3}, 4)"""
    match = re.fullmatch(r"(\d+)(?:-(\d+))?/(\d+)", text)
    first, last, count = (int(x) for x in (match[1], match[2] or match[1], match[3])) if match else (0, 0, 0)
    if not 1 <= first <= last <= count:
        raise argparse.ArgumentTypeError(f"{text!r} ist kein Anteil wie 1/4 oder 2-4/4")
    return set(range(first - 1, last)), count


def game_key(game):
    # Prüfsumme statt Pfad: Der Ordner ist je Rechner anders, der Inhalt kann sich unter gleichem Namen ändern
    return game["map_sha256"], game["wares"], game["opponent"], game["seed"], game["seat"]


def land_share(game):
    players = game["snapshots"][-1]["players"]
    total = sum(p["land"] for p in players)
    return players[game["seat"]]["land"] / total if total else 0.5


def snapshot_at(game, minute):
    for snap in game["snapshots"]:
        if snap["gf"] == minute * GF_PER_MINUTE:
            return snap["players"]
    return None


def is_stalled(game):
    """Hat die AdvancedAI irgendwann mindestens eine Stunde lang kein Feld gewonnen oder verloren?"""
    land = [snap["players"][game["seat"]]["land"] for snap in game["snapshots"] if snap["gf"] % (15 * GF_PER_MINUTE) == 0]
    return any(len(set(land[i:i + 5])) == 1 and land[i] > 0 for i in range(len(land) - 4))


def row(name, games):
    """Tabellenzeile; Fehler stehen außerhalb der Quote"""
    valid = [g for g in games if g["outcome"] != "error"]
    wins, losses, open_ = (sum(g["outcome"] == o for g in valid) for o in ("win", "loss", "open"))
    ahead = sum(g["outcome"] == "open" and land_share(g) >= 0.75 for g in valid)
    behind = sum(g["outcome"] == "open" and land_share(g) <= 0.25 for g in valid)
    stalled = sum(is_stalled(g) for g in valid)
    low, high = wilson(wins, len(valid))
    rate = f"{100 * wins / len(valid):.0f} % ({100 * low:.0f}–{100 * high:.0f})" if valid else "–"
    ends = [g["end_gf"] / GF_PER_MINUTE for g in valid if g["outcome"] != "open"]
    end = f"{statistics.median(ends):.0f}" if ends else "–"
    return (f"| {name} | {len(valid)} | {wins} | {losses} | {open_} | {ahead} / {behind} | {rate} | {end} "
            f"| {stalled} | {len(games) - len(valid)} |")


def table(first, groups):
    lines = [f"| {first} | Partien | Siege | Niederlagen | Offen | Offen, klar vorn / hinten | Siegquote (95 %) "
             "| Entscheidung, Median Min. | Stillstand | Fehler |",
             "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |"]
    return lines + [row(name, games) for name, games in groups]


def group(games, key):
    result = {}
    for g in games:
        result.setdefault(key(g), []).append(g)
    return list(result.items())


def main_tactic(game):
    """Taktik, die die AdvancedAI in dieser Partie am längsten gespielt hat"""
    used = [p["tactic"] for p in (snap["players"][game["seat"]] for snap in game.get("snapshots", [])) if "tactic" in p]
    return TACTIC_NAMES[statistics.mode(used)] if used else "ohne"


def report_vs_jh(games):
    lines = ["## AdvancedAI gegen JH", ""]
    lines += table("Gesamt", [("alle", games)]) + [""]
    lines += table("Startwaren", [(WARES_NAMES[w], g) for w, g in group(games, lambda g: g["wares"])]) + [""]
    lines += table("Karte", group(games, lambda g: map_name(g))) + [""]
    lines += table("Startplatz", sorted(group(games, lambda g: f"Spieler {g['seat'] + 1}"))) + [""]
    by_tactic = sorted(group(games, main_tactic))
    if len(by_tactic) > 1:
        lines += table("Überwiegende Taktik", by_tactic) + [""]
    return lines + report_milestones(games)


def report_milestones(games):
    lines = ["### Zwischenstände (Median, nur Partien, die so lange liefen)", "",
             "Die Werte der Menschen stammen aus Replays auf anderen Karten und sind nur ein grober Maßstab.", "",
             "| Startwaren | Kennzahl | Minute | Partien | AdvancedAI | JH | Menschen |",
             "| --- | --- | --- | --- | --- | --- | --- |"]
    for wares, wares_games in group(games, lambda g: g["wares"]):
        for key, name, minute in MILESTONES:
            own, other = [], []
            for g in wares_games:
                players = snapshot_at(g, minute) if "snapshots" in g else None
                if players:
                    own.append(players[g["seat"]][key])
                    other.append(players[1 - g["seat"]][key])
            if own:
                lines.append(f"| {WARES_NAMES[wares]} | {name} | {minute} | {len(own)} | {statistics.median(own):.0f} "
                             f"| {statistics.median(other):.0f} | {HUMAN[key][WARES.index(wares)]} |")
    return lines + [""]


def report_self(games):
    """Gegen sich selbst ist die Siegquote zwangsläufig 50 %, interessant sind Entscheidungsrate und Startplatz"""
    lines = ["## AdvancedAI gegen sich selbst", "",
             "| Startwaren | Partien | Entschieden | Sieg Spieler 1 | Sieg Spieler 2 | Offen "
             "| Entscheidung, Median Min. | Fehler |", "| --- | --- | --- | --- | --- | --- | --- | --- |"]
    for name, part in [("alle", games)] + [(WARES_NAMES[w], g) for w, g in group(games, lambda g: g["wares"])]:
        valid = [g for g in part if g["outcome"] != "error"]
        first = sum(g["winner"] == 0 for g in valid)
        second = sum(g["winner"] == 1 for g in valid)
        ends = [g["end_gf"] / GF_PER_MINUTE for g in valid if g["winner"] >= 0]
        end = f"{statistics.median(ends):.0f}" if ends else "–"
        lines.append(f"| {name} | {len(valid)} | {first + second} | {first} | {second} "
                     f"| {len(valid) - first - second} | {end} | {len(part) - len(valid)} |")
    return lines + [""]


def make_report(games, max_gf):
    games = sorted(games, key=lambda g: (WARES.index(g["wares"]), g["map"], g["seed"], g["seat"]))
    lines = ["# Siegquote der AdvancedAI", "",
             f"Gewonnen ist eine Partie nur, wenn der Gegner besiegt ist. Nach {max_gf / GF_PER_MINUTE:.0f} Minuten "
             "Spielzeit ohne Entscheidung gilt sie als offen und zählt in der Siegquote als nicht gewonnen. "
             "„Klar vorn“ heißt mindestens drei Viertel des besetzten Landes. "
             "„Stillstand“ heißt, dass sich das Land der AdvancedAI mindestens eine Stunde lang nicht verändert hat. "
             "Partien mit Fehler (Absturz, Zeitlimit) sind nicht in der Quote.", ""]
    vs_jh = [g for g in games if g["opponent"] == "aijh"]
    mirror = [g for g in games if g["opponent"] == "advai"]
    if vs_jh:
        lines += report_vs_jh(vs_jh)
    if mirror:
        lines += report_self(mirror)
    errors = [g for g in games if g["outcome"] == "error"]
    if errors:
        lines += ["## Fehler", ""] + [f"- `{g['cmd']}`: {g['error'].splitlines()[0]}" for g in errors] + [""]
    return "\n".join(lines)


def read_games(folder):
    log = folder / "games.jsonl"
    return [json.loads(line) for line in log.read_text().splitlines()] if log.exists() else []


def write_report(games, max_gf, out):
    text = make_report(games, max_gf)
    (out / "report.md").write_text(text, encoding="utf-8")
    print(text)


def merge(folders, out):
    """Führt Teilergebnisse desselben Stands in einem neuen Ordner zusammen"""
    if (out / "games.jsonl").exists():
        sys.exit(f"{out} enthält schon Partien, bitte einen neuen Ordner angeben")
    setups = [json.loads((folder / "setup.json").read_text()) for folder in folders]
    if any(setup != setups[0] for setup in setups):
        sys.exit("Die Ordner enthalten Partien verschiedener Stände oder Einstellungen")
    games = {}
    for folder in folders:
        for game in read_games(folder):
            other = games.setdefault(game_key(game), game)
            if other["outcome"] == "error":
                games[game_key(game)] = game
            elif game["outcome"] != "error" and other["snapshots"] != game["snapshots"]:
                sys.exit(f"Dieselbe Partie verlief unterschiedlich: {other['cmd']}\n{game['cmd']}")
    out.mkdir(parents=True, exist_ok=True)
    (out / "setup.json").write_text(json.dumps(setups[0], indent=1))
    (out / "games.jsonl").write_text("".join(json.dumps(game) + "\n" for game in games.values()))
    write_report(list(games.values()), setups[0]["max_gf"], out)


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")  # Windows-Konsole
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--binary", type=Path, help="Pfad zu ai-battle")
    parser.add_argument("--maps", default=Path(__file__).with_name("maps-default.txt"),
                        help="Textdatei mit einer Zweispielerkarte je Zeile")
    parser.add_argument("--wares", nargs="+", choices=WARES, default=WARES)
    parser.add_argument("--opponents", nargs="+", choices=["aijh", "advai"], default=["aijh", "advai"])
    parser.add_argument("--seeds", type=int, nargs="+", default=[1, 2])
    parser.add_argument("--max-gf", type=int, default=4 * 60 * GF_PER_MINUTE,
                        help="danach gilt die Partie als offen (Standard: 4 Stunden Spielzeit)")
    parser.add_argument("--timeout", type=int, default=1800, help="Rechenzeit je Partie in Sekunden")
    parser.add_argument("--sea-attack", action="store_true",
                        help="Seeangriffe erlauben (Addon), nötig für Karten ohne Landverbindung")
    parser.add_argument("--economy-minutes", type=int, default=0, metavar="MINUTEN",
                        help="im Wirtschaftsmodus mit dieser Spieldauer spielen, Gleichstand zählt als offen")
    parser.add_argument("--settings", type=Path,
                        help="INI-Datei mit Addon-Einstellungen, wie für ai-battle")
    parser.add_argument("--jobs", type=int, default=os.cpu_count())
    parser.add_argument("--share", type=parse_share, default=parse_share("1/1"), metavar="TEIL/ANZAHL",
                        help="nur diesen Teil der Partien spielen, etwa 1/4 oder 2-4/4")
    parser.add_argument("--merge", type=Path, nargs="+", metavar="ORDNER",
                        help="nichts spielen, sondern die Ergebnisse dieser Ordner zusammenführen")
    parser.add_argument("--out", type=Path, required=True,
                        help="Ordner für games.jsonl und report.md; vorhandene Partien werden nicht wiederholt")
    args = parser.parse_args()

    if args.merge:
        merge(args.merge, args.out)
        return
    if not args.binary:
        parser.error("--binary fehlt")

    binary = args.binary.resolve()
    if not binary.exists():
        sys.exit(f"ai-battle nicht gefunden: {binary}")
    args.out.mkdir(parents=True, exist_ok=True)
    # Ergebnisse verschiedener Stände oder Einstellungen dürfen nicht vermischt werden
    version = subprocess.run([str(binary), "--version"], stdout=subprocess.PIPE, check=True).stdout.decode()
    params = os.environ.get("RTTR_AI_PARAMS")
    # Nur der Commit zählt, davor steht das Datum des Builds
    setup = {"revision": version.splitlines()[0].rsplit("-", 1)[-1], "max_gf": args.max_gf, "sea_attack": args.sea_attack,
             "ai_params": Path(params).read_text() if params else None}
    if args.economy_minutes:
        setup["economy_minutes"] = args.economy_minutes
    if args.settings:
        setup["settings"] = args.settings.read_text()
    setup_file = args.out / "setup.json"
    if setup_file.exists() and json.loads(setup_file.read_text()) != setup:
        sys.exit(f"{args.out} enthält Partien eines anderen Stands, bitte einen neuen Ordner angeben")
    setup_file.write_text(json.dumps(setup, indent=1))

    maps = {file: hashlib.sha256(file.read_bytes()).hexdigest() for file in read_maps(args.maps)}
    log = args.out / "games.jsonl"
    games = read_games(args.out)
    done = {game_key(g) for g in games}
    if any(g["map"] in map(str, maps) and g["map_sha256"] != maps[Path(g["map"])] for g in games):
        sys.exit(f"{args.out} enthält Partien auf einer inzwischen geänderten Karte, bitte einen neuen Ordner angeben")
    jobs = []
    # Saat außen: Wird abgebrochen, ist jede Kombination möglichst gleich oft gespielt
    for seed in args.seeds:
        for opponent in args.opponents:
            for map_file in maps:
                for wares in args.wares:
                    # Gegen sich selbst wäre die getauschte Partie dieselbe Partie
                    for seat in (0, 1) if opponent == "aijh" else (0,):
                        job = {"map": str(map_file), "map_sha256": maps[map_file], "wares": wares, "opponent": opponent,
                               "seed": seed, "seat": seat}
                        jobs.append(job)

    # Viele Startwaren bedeuten lange Partien: zuerst starten, damit am Ende keine Kerne warten
    jobs.sort(key=lambda job: (args.seeds.index(job["seed"]), -WARES.index(job["wares"])))
    # Reihum aufteilen, damit jeder Rechner gleich viele lange Partien bekommt
    parts, num_parts = args.share
    jobs = [job for i, job in enumerate(jobs) if i % num_parts in parts and game_key(job) not in done]

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool, log.open("a") as file:
        futures = [pool.submit(play, binary, job, args.max_gf, args.timeout, args.sea_attack,
                               args.economy_minutes, args.settings and args.settings.resolve()) for job in jobs]
        for i, future in enumerate(concurrent.futures.as_completed(futures), 1):
            game = future.result()
            games.append(game)
            file.write(json.dumps(game) + "\n")
            file.flush()
            print(f"[{i}/{len(jobs)}] {map_name(game)} {game['wares']} gegen {game['opponent']} "
                  f"Saat {game['seed']} Platz {game['seat'] + 1}: {game['outcome']} ({game['seconds']} s)", flush=True)

    write_report(games, args.max_gf, args.out)


if __name__ == "__main__":
    main()
