"""List CARLA assets whose names or header strings suggest a logo, brand, advert or third-party source
(Textures.com, Megascans and similar: not covered by CARLA's CC BY).

Run on a CARLA content checkout's Static folder; the result is reviewed by hand and the confirmed
paths go into data/carla/skip.json (read by scripts/fetch-carla.ps1).
  python -I scripts/carla-logo-scan.py <Static folder> <relative folder> [<relative folder> ...]
Tree billboards (level-of-detail imposters) are not adverts and are ignored.
"""
import os
import re
import sys

PAT = re.compile(rb'(?i)(logo|brand(?!ing)|advert|cocacola|coca-cola|pepsi|mcdonald|starbucks|texaco|exxonmobil|chevron|budweiser|'
                 rb'nike|adidas|samsung|toyota|poster|trademark|hotel|banner|foodcart|'
                 rb'texturescom|textures\.com|quixel|megascans|turbosquid|cgtrader|sketchfab|mixamo|shutterstock|gettyimages)')


def main():
    static = sys.argv[1]
    for rel in sys.argv[2:]:
        for dirpath, _, files in os.walk(os.path.join(static, rel)):
            for name in files:
                if not name.endswith('.uasset'):
                    continue
                path = os.path.join(dirpath, name)
                with open(path, 'rb') as f:
                    head = f.read(200000)
                hits = {m.group(0).lower().decode() for m in PAT.finditer(head)}
                hits |= {m.group(0).lower().decode() for m in PAT.finditer(name.encode())}
                if 'billboard' in name.lower():
                    continue
                if hits:
                    print(os.path.relpath(path, static).replace(os.sep, '/'), sorted(hits))


if __name__ == '__main__':
    main()
