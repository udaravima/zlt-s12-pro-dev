#!/usr/bin/env python3
"""PC-only. Packs the star catalogue and the constellation lines into sky-data.js.

    python3 make-stars.py <folder with stars.6.json, constellations.lines.json, constellations.json>

Source: https://github.com/ofrohn/d3-celestial/tree/master/data (BSD 3-Clause, Copyright (c) 2015,
Olaf Frohn). Stars down to magnitude 5.2, brightest first.

stars: 6 characters each, base 64: right ascension (2), distance from the pole (2), size (1),
colour (1). Lines: "Name:ra,distance;ra,distance|..." in tenths of a degree, "|" lifts the pen.
"""
import json, os, sys
A = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_'
src, here = sys.argv[1], os.path.dirname(os.path.abspath(__file__))
load = lambda n: json.load(open(os.path.join(src, n), encoding='utf-8'))['features']
two = lambda v: A[int(v) >> 6] + A[int(v) & 63]

stars = []
for f in load('stars.6.json'):
    (ra, dec), p = f['geometry']['coordinates'], f['properties']
    if p['mag'] <= 5.2:
        bv = float(p['bv'] or 0.5)
        stars.append((p['mag'], two(ra % 360 / 360 * 4095) + two((90 - dec) / 180 * 4095)
                      + A[max(0, min(63, round((p['mag'] + 1.5) * 10)))] + A[max(0, min(63, round((bv + 0.4) * 25)))]))
stars.sort()
ENGLISH = {'UMa': 'Great Bear', 'UMi': 'Little Bear'}    # the two this theme is about
names = {f['id']: ENGLISH.get(f['id'], f['properties']['la'].replace('\u2005', ' ')) for f in load('constellations.json')}
lines = []
for f in load('constellations.lines.json'):
    runs = f['geometry']['coordinates']
    if max(y for r in runs for _, y in r) < -45: continue
    lines.append(names[f['id']] + ':' + '|'.join(';'.join(f'{round(x % 360 * 10)},{round((90 - y) * 10)}' for x, y in r) for r in runs))
with open(os.path.join(here, 'sky-data.js'), 'w', encoding='utf-8') as o:
    o.write('/* Star positions and constellation lines: d3-celestial, Copyright (c) 2015, Olaf Frohn, BSD 3-Clause\n'
            '   (see STARS-LICENSE.txt). Packed by make-stars.py. */\n'
            f"window.SKY_STARS = '{''.join(s for _, s in stars)}';\n"
            f"window.SKY_LINES = {json.dumps(lines, ensure_ascii=False, separators=(',', ':'))};\n")
print(len(stars), 'stars,', len(lines), 'constellations')
