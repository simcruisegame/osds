"""Draws the loading game's race car (Tyre Rally) as an SVG seen from above, nose up, one file per colour,
and renders each to a PNG with a clear background through Microsoft Edge. Own work, no real car or brand.
Body: x 20..180, y 20..420 (160 x 400, the game's 0.8 x 2.0 bat) in a 200 x 440 picture.
Run: python data/art/ui/make_rally_car.py"""
import os, subprocess, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
EDGE = r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"
BODY = ("M100 20 C128 20 150 26 160 42 C168 56 170 78 171 100 C172 116 180 120 180 134 L178 176 C174 196 172 214 172 232 "
        "C172 254 180 268 180 288 L180 356 C180 384 176 404 166 412 C150 420 50 420 34 412 C24 404 20 384 20 356 L20 288 "
        "C20 268 28 254 28 232 C28 214 26 196 22 176 L20 134 C20 120 28 116 29 100 C30 78 32 56 40 42 C50 26 72 20 100 20 Z")

def svg(light, main, dark, stripe, number):
    def wheel(x, y):
        treads = "".join(f'<rect x="{x}" y="{y + 6 + k * 9}" width="22" height="2" fill="#2c2e31"/>' for k in range(6))
        return f'<rect x="{x}" y="{y}" width="22" height="60" rx="6" fill="#0c0d0e"/>{treads}'
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 200 440" width="400" height="880">
<defs>
<linearGradient id="paint" x1="0" x2="1"><stop offset="0" stop-color="{dark}"/><stop offset=".16" stop-color="{main}"/><stop offset=".36" stop-color="{light}"/><stop offset=".62" stop-color="{main}"/><stop offset=".88" stop-color="{main}"/><stop offset="1" stop-color="{dark}"/></linearGradient>
<linearGradient id="glass" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="#5d7688"/><stop offset=".4" stop-color="#1b2730"/><stop offset="1" stop-color="#0b1116"/></linearGradient>
<linearGradient id="roof" x1="0" x2="1"><stop offset="0" stop-color="{main}"/><stop offset=".4" stop-color="{light}"/><stop offset="1" stop-color="{main}"/></linearGradient>
<filter id="soft" x="-20%" y="-10%" width="140%" height="120%"><feGaussianBlur stdDeviation="6"/></filter>
<clipPath id="shell"><path d="{BODY}"/></clipPath>
</defs>
<path d="{BODY}" fill="#000" opacity=".55" filter="url(#soft)" transform="translate(5 6)"/>
{wheel(12, 76)}{wheel(166, 76)}{wheel(12, 300)}{wheel(166, 300)}
<path d="{BODY}" fill="url(#paint)"/>
<g clip-path="url(#shell)">
<path d="M84 18 H95 V422 H84 Z M105 18 H116 V422 H105 Z" fill="{stripe}"/>
<path d="M30 30 Q100 8 170 30 L168 46 Q100 24 32 46 Z" fill="#15181a"/>
<path d="M40 52 Q44 110 52 152 M160 52 Q156 110 148 152" fill="none" stroke="{dark}" stroke-width="2.5"/>
<path d="M60 60 Q100 50 140 60" fill="none" stroke="{dark}" stroke-width="1.5"/>
<g fill="#15181a"><rect x="62" y="84" width="14" height="5" rx="2"/><rect x="62" y="93" width="14" height="5" rx="2"/><rect x="62" y="102" width="14" height="5" rx="2"/><rect x="124" y="84" width="14" height="5" rx="2"/><rect x="124" y="93" width="14" height="5" rx="2"/><rect x="124" y="102" width="14" height="5" rx="2"/></g>
<path d="M36 318 Q100 310 164 318" fill="none" stroke="{dark}" stroke-width="2"/>
<path d="M20 404 H180 V424 H20 Z" fill="#15181a"/>
<g fill="#ff3b2e"><rect x="36" y="402" width="30" height="6" rx="3"/><rect x="134" y="402" width="30" height="6" rx="3"/></g>
</g>
<g fill="#f4f7ee"><path d="M42 48 Q50 38 66 36 L64 45 Q52 48 46 56 Z"/><path d="M158 48 Q150 38 134 36 L136 45 Q148 48 154 56 Z"/></g>
<path d="M44 166 Q100 138 156 166 L146 204 Q100 188 54 204 Z" fill="url(#glass)"/>
<path d="M40 178 L50 208 L50 270 L38 290 Z M160 178 L150 208 L150 270 L162 290 Z" fill="#111a20"/>
<path d="M55 276 Q100 286 145 276 L154 308 Q100 320 46 308 Z" fill="url(#glass)"/>
<path d="M54 206 Q100 190 146 206 L145 274 Q100 284 55 274 Z" fill="url(#roof)" stroke="{dark}" stroke-width="1.5"/>
<path d="M60 162 L76 156 L68 196 L60 199 Z" fill="#fff" opacity=".16"/>
<path d="M24 172 L10 166 Q6 174 12 180 L24 182 Z M176 172 L190 166 Q194 174 188 180 L176 182 Z" fill="{main}" stroke="{dark}" stroke-width="1.5"/>
<text x="100" y="260" text-anchor="middle" font-family="Arial Black, Arial" font-weight="900" font-size="50" fill="#fff" stroke="#111416" stroke-width="5" paint-order="stroke">{number}</text>
<rect x="58" y="366" width="8" height="22" fill="#15181a"/><rect x="134" y="366" width="8" height="22" fill="#15181a"/>
<rect x="24" y="378" width="152" height="17" rx="4" fill="#1a1e21"/><rect x="24" y="378" width="152" height="4" rx="2" fill="{light}"/>
<rect x="20" y="370" width="7" height="32" rx="2" fill="{dark}"/><rect x="173" y="370" width="7" height="32" rx="2" fill="{dark}"/>
</svg>
'''

for name, args in {"rally-car-lime": ("#dcff6a", "#a6dc1c", "#55780a", "#10151a", "7"),
                   "rally-car-amber": ("#ffd27a", "#f79a12", "#8a4a04", "#fdfaf2", "4")}.items():
    path = os.path.join(HERE, name + ".svg")
    open(path, "w", encoding="utf-8", newline="\n").write(svg(*args))
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as t:
        page = os.path.join(t, "p.html")
        open(page, "w", encoding="utf-8").write('<body style="margin:0;background:transparent">' + open(path, encoding="utf-8").read())
        subprocess.run([EDGE, "--headless=new", "--disable-gpu", f"--user-data-dir={t}\\u", "--default-background-color=00000000",
                        "--window-size=400,880", f"--screenshot={os.path.join(HERE, name + '.png')}", "file:///" + page.replace("\\", "/")],
                       check=True, capture_output=True, timeout=60)
