"""Verify the surface rules' and the texture manifest's library IDs against their public catalogues.

CARLA ids are paths in a local clone of the CARLA content repository: --carla-content DIR checks them.
"""

import argparse
import json
from pathlib import Path
import subprocess
import sys
from urllib.error import HTTPError
from urllib.parse import quote, urlencode
from urllib.request import Request, urlopen


def fetch_json(url):
    request = Request(url, headers={"User-Agent": "OSDS surface library checker"})
    with urlopen(request, timeout=15) as response:
        return json.load(response)


def check_library(rules, manifest, carla_content=None):
    materials = json.loads(rules.read_text(encoding="utf-8"))["materials"]
    libraries = {}
    for material in materials.values():
        if "library" in material:
            provider, asset_id = material["library"].split(":", 1)
            libraries.setdefault(provider, set()).add(asset_id)
    listed = json.loads(manifest.read_text(encoding="utf-8"))
    for provider in ("ambientcg", "polyhaven", "carla"):
        libraries.setdefault(provider, set()).update(listed.get(provider, []))
    carla = libraries.pop("carla")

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
    count = sum(len(ids) for ids in libraries.values())
    if carla_content:
        tree = set(subprocess.check_output(
            ["git", "-C", str(carla_content), "ls-tree", "-r", "--name-only", "HEAD"], text=True).splitlines())
        missing.extend(f"carla:{asset_id}" for asset_id in sorted(carla) if f"{asset_id}.uasset" not in tree)
        count += len(carla)
    return missing, count


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rules", type=Path, default=Path(__file__).with_name("surface-rules.json"))
    parser.add_argument("--manifest", type=Path,
                        default=Path(__file__).resolve().parents[2] / "data" / "knowledge" / "texture-manifest.json")
    parser.add_argument("--carla-content", type=Path)
    args = parser.parse_args()
    try:
        missing_ids, count = check_library(args.rules, args.manifest, args.carla_content)
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        sys.exit(f"Unable to validate material library: {error}")
    if missing_ids:
        sys.exit("Missing material library references: " + ", ".join(missing_ids))
    print(f"Verified {count} material library references.")
