"""A small, polite Overpass client for the track tools: one request at a time, a pause between requests,
a growing wait when the server is busy, and a disk cache so nothing is asked twice.

Service: the VK Maps Overpass instance, which is open to any project
(https://wiki.openstreetmap.org/wiki/Overpass_API). The main instance (overpass-api.de) is for the
OpenStreetMap community only and its robots.txt closes /api/, so it is never used here.
Data: (c) OpenStreetMap contributors, ODbL 1.0.
"""
import json, os, time, urllib.error, urllib.parse, urllib.request

ENDPOINT = 'https://maps.mail.ru/osm/tools/overpass/api/interpreter'
USER_AGENT = 'track-card-builder/1.0'  # generic on purpose: no names, no address
GAP_S = 10.0
TRIES = 12
LONGEST_WAIT_S = 60.0
_last = [0.0]


class Refused(RuntimeError):
    """The service said no (not: busy). Stop; do not try again or go round it."""


class Busy(RuntimeError):
    """No answer after all the tries: run the script again later (what was answered is in the cache)."""


def ask(query, path, refresh=False):
    """The answer to an Overpass query as a dict, from path when it is already there."""
    if not refresh and os.path.exists(path):
        with open(path, encoding='utf-8') as f:
            return json.load(f)
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    why = ''
    for attempt in range(TRIES):
        time.sleep(max(0.0, _last[0] + min(GAP_S * 2 ** attempt, LONGEST_WAIT_S) - time.monotonic()))
        request = urllib.request.Request(ENDPOINT, data=urllib.parse.urlencode({'data': query}).encode(), headers={'User-Agent': USER_AGENT})
        try:
            with urllib.request.urlopen(request, timeout=150) as reply:
                data = json.loads(reply.read().decode('utf-8'))
            if 'elements' in data and 'error' not in data.get('remark', ''):
                with open(path + '.part', 'w', encoding='utf-8') as f:
                    json.dump(data, f, ensure_ascii=False, separators=(',', ':'))
                os.replace(path + '.part', path)  # a broken answer never enters the cache
                return data
            why = data.get('remark', 'no elements')
        except urllib.error.HTTPError as e:
            if e.code not in (429, 500, 502, 503, 504):
                raise Refused(f'{ENDPOINT} answered {e.code}; stopped') from e
            why = f'HTTP {e.code}'
        except (OSError, ValueError) as e:
            why = str(e)
        finally:
            _last[0] = time.monotonic()
        print(f'  busy ({why}), waiting', flush=True)
    raise Busy(f'no answer after {TRIES} tries: {why}')
