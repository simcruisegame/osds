"""Writes the lab renderer's spec (key value lines) from a car's voice file.
python lab/sound/voice2spec.py data/sound/voices/nb2001.json data/cars/nb2001.json > nb2001.txt"""
import json, sys
v = json.load(open(sys.argv[1]))
car = json.load(open(sys.argv[2])) if len(sys.argv) > 2 else {}
events = {'i4': 4, 'v6_60': 6, 'h6': 6, 'v8_crossplane': 8}[v.get('layout', 'i4')]
print('events', events)
if 'bank_of_event' in v: print('bank_of_event', *v['bank_of_event'])
for k in ('near_gain', 'far_gain'):
    if k in v: print(k, v[k])
if 'fuel_cut_rpm' in car: print('limiter_rpm', car['fuel_cut_rpm'])
print('pops', car.get('exhaust_pops', 0))
print('cabin_inlet', 0.5 * 2.0 / max(v.get('cabin_engine_distance_m', 2.0), 0.5))
for k, x in v.get('pulse', {}).items():
    print(k, int(x) if isinstance(x, bool) else x)
