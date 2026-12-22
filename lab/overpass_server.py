"""The Overpass server a lab script may ask: the one in OSDS_OVERPASS_URL, that you run or may use.

There is no default. The main public server, overpass-api.de, is for the OpenStreetMap community only
(https://wiki.openstreetmap.org/wiki/Overpass_API), so it is refused even when given.

    python -I lab/overpass_server.py    # its own test, no network
"""
import os
import urllib.parse


def server(given=None):
    given = os.environ.get("OSDS_OVERPASS_URL", "") if given is None else given
    url = urllib.parse.urlsplit(given.strip())
    host = (url.hostname or "").rstrip(".")
    if url.scheme not in ("http", "https") or not host or host == "overpass-api.de" or host.endswith(".overpass-api.de"):
        raise SystemExit("Set OSDS_OVERPASS_URL to an Overpass server you run or may use (not overpass-api.de).")
    return given.strip()


if __name__ == "__main__":
    assert server("https://overpass.example.invalid/api/interpreter") == "https://overpass.example.invalid/api/interpreter"
    for bad in ("", "overpass", "https://overpass-api.de/api/interpreter", "https://LZ4.overpass-api.de/api/interpreter"):
        try:
            server(bad)
        except SystemExit:
            continue
        raise AssertionError(bad)
    print("PASS only a given server is asked, never overpass-api.de")
