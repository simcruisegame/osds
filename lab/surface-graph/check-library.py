"""Verify the material library IDs used by the surface rules against their public catalogues."""

import argparse
import json
from pathlib import Path
import sys
from urllib.error import HTTPError
from urllib.parse import quote, urlencode
from urllib.request import Request, urlopen


def fetch_json(url):
    request = Request(url, headers={"User-Agent": "OSDS surface library checker"})
    with urlopen(request, timeout=15) as response:
        return json.load(response)


def check_library(rules):
    materials = json.loads(rules.read_text(encoding="utf-8"))["materials"]
    libraries = {}
    for material in materials.values():
        if "library" in material:
            provider, asset_id = material["library"].split(":", 1)
            libraries.setdefault(provider, set()).add(asset_id)

    missing = []
    for provider, asset_ids in libraries.items():
        if provider == "ambientcg":
            query = urlencode({"id": ",".join(sorted(asset_ids)), "type": "material", "limit": len(asset_ids)})
            assets = fetch_json(f"https://ambientcg.com/api/v3/assets?{query}")["assets"]
            found = {asset["id"] for asset in assets}
            missing.extend(f"{provider}:{asset_id}" for asset_id in sorted(asset_ids - found))
        elif provider == "polyhaven":
            for asset_id in sorted(asset_ids):
                try:
                    fetch_json(f"https://api.polyhaven.com/info/{quote(asset_id, safe='')}")
                except HTTPError as error:
                    if error.code != 404:
                        raise
                    missing.append(f"{provider}:{asset_id}")
        else:
            raise ValueError(f"no catalogue configured for {provider}")
    return missing, sum(len(ids) for ids in libraries.values())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rules", type=Path, default=Path(__file__).with_name("surface-rules.json"))
    args = parser.parse_args()
    try:
        missing_ids, count = check_library(args.rules)
    except (OSError, ValueError, KeyError) as error:
        sys.exit(f"Unable to validate material library: {error}")
    if missing_ids:
        sys.exit("Missing material library references: " + ", ".join(missing_ids))
    print(f"Verified {count} material library references.")
