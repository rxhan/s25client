#!/usr/bin/env python3
"""Vergleicht viele KI-Werte in Duellen: eine Seite mit Änderung, eine ohne, beide Seiten im Wechsel.
duelle.py --bin ai-battle --maps DIR... --varianten DATEI --saaten 1 2 --jobs 4 --out DIR [--ini jo.ini]
Zeile der Varianten: name schluessel=wert [schluessel=wert ...]. Fertige Partien werden übersprungen.
Mit --auswerten nur die Tabelle."""
import argparse, json, math, os, subprocess
from concurrent.futures import ThreadPoolExecutor
a = argparse.ArgumentParser(); A = a.add_argument
A('--bin'); A('--maps', nargs='*', default=[]); A('--varianten', required=True); A('--saaten', nargs='*', type=int, default=[1])
A('--jobs', type=int, default=4); A('--out', required=True); A('--ini'); A('--wares', default='low'); A('--gf', type=int, default=240000)
A('--auswerten', action='store_true'); a = a.parse_args()
V = {l.split()[0]: l.split()[1:] for l in open(a.varianten) if l.strip() and l[0] != '#'}
os.makedirs(a.out, exist_ok=True); leer = os.path.join(a.out, 'leer.par'); open(leer, 'w').close()
def lauf(t):
    n, m, s, p = t
    k = os.path.basename(os.path.dirname(m)) + '-' + os.path.splitext(os.path.basename(m))[0]
    o = os.path.join(a.out, f'{n}__{k}__{s}__{p}.json')
    if os.path.exists(o): return
    env = dict(os.environ); env[f'RTTR_AI_PARAMS_P{p}'] = os.path.join(a.out, n + '.par'); env[f'RTTR_AI_PARAMS_P{1-p}'] = leer
    c = [a.bin, '--map', m, '--ai', 'advai', '--ai', 'advai', '--start_wares', a.wares, '--maxGF', str(a.gf), '--quiet',
         '--random_init', str(s), '--random_ai_init', str(s), '--result', o + '.t'] + (['--settings', a.ini] if a.ini else [])
    r = subprocess.run(c, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if r.returncode == 0 and os.path.exists(o + '.t'): os.replace(o + '.t', o)
if not a.auswerten:
    for n, w in V.items(): open(os.path.join(a.out, n + '.par'), 'w').write('\n'.join(w) + '\n')
    T = [(n, m, s, p) for s in a.saaten for m in a.maps for n in V for p in (0, 1)]
    with ThreadPoolExecutor(a.jobs) as e: list(e.map(lauf, T))
E = {n: [0, 0, 0] for n in V}
for f in os.listdir(a.out):
    if not f.endswith('.json'): continue
    n, _, _, p = f[:-5].split('__')
    if n not in E: continue
    w = json.load(open(os.path.join(a.out, f))).get('winner')
    E[n][0 if w == int(p) else 1 if w in (0, 1) else 2] += 1
for n, (s, v, o) in sorted(E.items(), key=lambda x: -(x[1][0] - x[1][1]) / math.sqrt(max(1, x[1][0] + x[1][1]))):
    print(f'{n:28} {s:4}:{v:<4} offen {o:3}  z={(s - v) / math.sqrt(max(1, s + v)):+.1f}  {" ".join(V[n])}')
