"""Draws the car physics picture of the docs: python scripts/docs/draw_physics.py  (writes docs/images/guide/tech-physics.svg)
Each part and force listed is one the game works out: Source/OSDS/Public/Vehicle (OsdsVehicleSim, OsdsTyreHeat, OsdsWaterForces, OsdsSlipstream)."""
import math, os
SVG = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "docs", "images", "guide", "tech-physics.svg")
INK,PAN,EDGE,GREY,AMB,BLU,RED,ROAD='#1B2128','#28313A','#F4EFE4','#C6CDD3','#F5B53F','#8CC0F2','#C8553D','#4A525B'
W,H=840,1060; o=[]
def a(s): o.append(s)
def txt(x,y,s,z=16,c=EDGE,w=400,an='start'): a(f'<text x="{x}" y="{y}" font-size="{z}" fill="{c}" font-weight="{w}" text-anchor="{an}">{s}</text>')
def arrow(x0,y0,x1,y1,c=BLU,sw=6,cls=''):
    t=math.atan2(y1-y0,x1-x0); L=15
    p=[(x1-L*math.cos(t+d),y1-L*math.sin(t+d)) for d in(.5,-.5)]
    a(f'<path class="{cls}" d="M{x0} {y0}L{x1} {y1}M{p[0][0]:.1f} {p[0][1]:.1f}L{x1} {y1}L{p[1][0]:.1f} {p[1][1]:.1f}" fill="none" stroke="{c}" stroke-width="{sw}" stroke-linecap="round" stroke-linejoin="round"/>')
def badge(x,y,s,c): a(f'<circle cx="{x}" cy="{y}" r="14" fill="{c}" stroke="{INK}" stroke-width="3"/>'); txt(x,y+5.5,s,16,INK,700,'middle')
def coil(x0,y0,x1,y1,n=5,r=10):
    dx,dy=x1-x0,y1-y0; L=math.hypot(dx,dy); ux,uy=dx/L,dy/L; pts=[(x0,y0)]
    for i in range(n*2): k=(i+.5)/(n*2); s=r if i%2 else -r; pts.append((x0+dx*k-uy*s,y0+dy*k+ux*s))
    pts.append((x1,y1)); a('<path d="M'+'L'.join(f'{p[0]:.1f} {p[1]:.1f}' for p in pts)+f'" fill="none" stroke="{AMB}" stroke-width="4.5" stroke-linejoin="round" stroke-linecap="round"/>')
a(f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}" role="img" aria-labelledby="t" font-family="Overpass, \'Segoe UI\', Arial, Helvetica, sans-serif">')
a('<title id="t">What the car physics works out: nine parts inside it and nine forces from outside</title>')
a('<style>@media (prefers-reduced-motion: no-preference){@keyframes r{to{transform:rotate(360deg)}}.w{animation:r 1.6s linear infinite}@keyframes l{to{stroke-dashoffset:-46}}.lane{animation:l .6s linear infinite}@keyframes f{0%,100%{opacity:1}50%{opacity:.45}}.f{animation:f 2.4s ease-in-out infinite}}</style>')
a(f'<rect width="{W}" height="{H}" rx="16" fill="{INK}"/>')
txt(28,46,'What the physics works out',26,w=700)
badge(566,38,'1',AMB); txt(586,44,'inside the car',15,GREY); badge(706,38,'A',BLU); txt(726,44,'from outside',15,GREY)
a(f'<clipPath id="c"><rect x="28" y="66" width="784" height="424" rx="12"/></clipPath><g clip-path="url(#c)"><rect x="28" y="66" width="784" height="424" fill="{PAN}"/>')
# road with a bump ahead of the front wheel
a(f'<path d="M28 404H640Q662 404 672 396Q684 388 696 396Q706 404 728 404H812V490H28Z" fill="{ROAD}"/><path d="M28 462H812" stroke="{AMB}" stroke-width="3" stroke-dasharray="26 20" class="lane"/>')
# puddle and rain
a(f'<ellipse cx="104" cy="408" rx="58" ry="7" fill="{BLU}" opacity=".75"/>')
for x,y in((62,196),(86,220),(112,196),(136,222),(74,246),(124,250)): a(f'<path class="f" d="M{x} {y}l-5 15" stroke="{BLU}" stroke-width="4" stroke-linecap="round"/>')
a(f'<path d="M58 182Q44 182 44 168Q44 154 60 154Q64 136 84 136Q102 136 108 150Q134 146 138 168Q138 182 124 182Z" fill="{GREY}"/>')
# sun
a(f'<circle cx="742" cy="120" r="21" fill="{AMB}"/>'); 
for i in range(8): t=i*math.pi/4; a(f'<path d="M{742+29*math.cos(t):.1f} {120+29*math.sin(t):.1f}L{742+38*math.cos(t):.1f} {120+38*math.sin(t):.1f}" stroke="{AMB}" stroke-width="4" stroke-linecap="round"/>')
# the car ahead, cut by the edge, and its wake
a(f'<path d="M776 384Q764 384 764 350Q764 326 782 322L830 300V384Z" fill="#5A6570"/><circle cx="806" cy="382" r="22" fill="#10151A"/>')
for y,q in((318,8),(340,-7),(362,7)): a(f'<path class="f" d="M756 {y}q-10 {q} -20 0t-20 0" fill="none" stroke="{GREY}" stroke-width="3" stroke-linecap="round"/>')
# body: see-through
B='M150 350Q140 296 170 280L258 264Q312 206 402 206Q474 206 524 260L636 280Q692 292 690 350L652 352A60 60 0 0 0 532 352L308 352A60 60 0 0 0 188 352Z'
a(f'<path d="{B}" fill="{RED}" fill-opacity=".34" stroke="{RED}" stroke-width="5" stroke-linejoin="round"/>')
a(f'<path d="M282 262Q326 222 388 221V262ZM402 221Q458 222 498 262H402Z" fill="{INK}" opacity=".7"/>')
# steering
a(f'<path d="M424 262L470 280L592 344" stroke="{GREY}" stroke-width="4" fill="none"/><path d="M414 236L434 282" stroke="{AMB}" stroke-width="8" stroke-linecap="round"/>')
# shaft, gearbox, engine, turbo
a(f'<path d="M248 344L400 326" stroke="{GREY}" stroke-width="8" stroke-linecap="round"/>')
a(f'<path d="M396 310L446 302V344L396 338Z" fill="{AMB}"/><path d="M408 312v24M420 310v28M432 308v30" stroke="{INK}" stroke-width="3"/>')
a(f'<path d="M452 286H526V344H452Z" fill="{AMB}"/>')
for i in range(4): a(f'<rect x="{457+i*17}" y="{292+(i%2)*7}" width="12" height="15" rx="2" fill="{INK}"/><path d="M{463+i*17} {307+(i%2)*7}V332" stroke="{INK}" stroke-width="3"/>')
a(f'<circle cx="552" cy="292" r="15" fill="none" stroke="{AMB}" stroke-width="7"/><path d="M552 277H572" stroke="{AMB}" stroke-width="7"/><g style="transform-origin:552px 292px" class="w"><path d="M545 292H559M552 285V299" stroke="{AMB}" stroke-width="3"/></g>')
# springs
coil(262,322,300,272); coil(604,322,626,290,4,9)
# aids chip
a(f'<rect x="322" y="282" width="38" height="26" rx="4" fill="{AMB}"/>')
for i in range(4): a(f'<path d="M{328+i*9} 276v6M{328+i*9} 308v6" stroke="{AMB}" stroke-width="3"/>')
# wheels
def wheel(x,kind):
    a(f'<circle cx="{x}" cy="352" r="52" fill="#10151A" stroke="{AMB}" stroke-width="4"/><circle cx="{x}" cy="352" r="35" fill="{ROAD}"/>')
    if kind=='brake':
        a(f'<circle cx="{x}" cy="352" r="27" fill="{GREY}"/><g class="w" style="transform-origin:{x}px 352px">'+''.join(f'<circle cx="{x+19*math.cos(i*math.pi/4):.1f}" cy="{352+19*math.sin(i*math.pi/4):.1f}" r="2.6" fill="{ROAD}"/>' for i in range(8))+f'</g><circle cx="{x}" cy="352" r="9" fill="{ROAD}"/><path d="M{x-27} 342A29 29 0 0 1 {x-8} 324" stroke="{AMB}" stroke-width="13" fill="none"/>')
    else:
        a(f'<g class="w" style="transform-origin:{x}px 352px"><circle cx="{x}" cy="352" r="19" fill="{AMB}"/>'+''.join(f'<path d="M{x+18*math.cos(i*math.pi/5):.1f} {352+18*math.sin(i*math.pi/5):.1f}L{x+26*math.cos(i*math.pi/5):.1f} {352+26*math.sin(i*math.pi/5):.1f}" stroke="{AMB}" stroke-width="7"/>' for i in range(10))+f'</g><circle cx="{x}" cy="352" r="8" fill="{INK}"/>')
wheel(248,'diff'); wheel(592,'brake')
# forces
arrow(744,262,702,262,cls='f'); arrow(744,282,708,282,cls='f')
for y in(190,172): a(f'<path d="M700 {y+30}Q600 {y+20} 520 {y-2}Q410 {y-32} 290 {y-2}" fill="none" stroke="{BLU}" stroke-width="2.5" opacity=".55"/>')
arrow(200,196,200,262); arrow(612,200,612,258)
a(f'<path class="f" d="M178 112H300M196 132H326" stroke="{BLU}" stroke-width="5" stroke-linecap="round"/>'); arrow(250,92,318,92)
arrow(420,404,420,450,BLU,9); arrow(684,444,684,408)
a(f'<path d="M128 296l-7 12-15-5 5 15-13 8 14 7-4 15 15-6 8 13 5-15" fill="none" stroke="{BLU}" stroke-width="4" stroke-linejoin="round"/>'); arrow(64,326,100,326)
# badges
for x,y,s in((489,274,'1'),(566,262,'2'),(421,358,'3'),(248,352,'4'),(416,242,'5'),(296,262,'6'),(566,322,'7'),(592,408,'8'),(341,295,'9')): badge(x,y,s,AMB)
for x,y,s in((760,252,'A'),(342,92,'B'),(790,292,'C'),(200,180,'D'),(612,184,'D'),(446,432,'E'),(708,440,'F'),(160,160,'G'),(694,92,'H'),(50,326,'I')): badge(x,y,s,BLU)
a('</g>')
IN=[('Engine','its own torque curve, engine braking, rev limit'),('Turbo','spool, lag, boost and blow-off'),('Clutch and gears','real ratios; blips the gas on a downshift'),('Differential','open, limited slip or all-wheel drive'),('Steering and alignment','real ratio, camber, caster and toe'),('Springs, dampers, roll bars','damper dyno curves, bump stops, anti-dive'),('Brakes','front to rear bias, disc heat and fade'),('Tires','slip angle, load, pressure, 3 temperatures'),('Driver aids','ABS, traction and stability, if the car has them')]
OUT=[('Drag','4 times the drag at twice the speed'),('Wind','live wind: a headwind costs top speed'),('Slipstream','less drag, but your front end goes light'),('Downforce','set for each axle, so balance shifts'),('Weight transfer','in corners, over hills, on banking'),('Surface','asphalt, concrete, gravel, grass, kerbs'),('Water','32 psi tires can float from about 58 mph'),('Air density','at 5,250 ft, no turbo: about 15% less power'),('Contact','cars, walls, poles and trees')]
for x,t,L,c in((28,'Inside the car',IN,AMB),(430,'From outside',OUT,BLU)):
    txt(x,528,t,20,c,700)
    for i,(n,d) in enumerate(L):
        y=560+i*45; badge(x+14,y,str(i+1) if c==AMB else 'ABCDEFGHI'[i],c); txt(x+40,y-2,n,16.5,w=700); txt(x+40,y+17,d,14.5,GREY)
a(f'<rect x="28" y="968" width="784" height="64" rx="10" fill="{AMB}"/>')
txt(420,995,'One net force and one torque on the body',19,INK,700,'middle'); txt(420,1018,'solved 360 times a second, at any frame rate',16,INK,400,'middle')
a('</svg>'); open(SVG,'w',encoding='utf8',newline='\n').write('\n'.join(o)+'\n')
