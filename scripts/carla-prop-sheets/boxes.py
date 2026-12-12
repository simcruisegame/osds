"""Today's code-built street furniture (Source/OSDS/Private/World/OsdsStreetFurniture.cpp),
rebuilt from engine boxes and cylinders for the candidate sheet. Approximate: tapered prisms
are drawn as straight cylinders of the mean radius, and 8-12 sided prisms as round cylinders.

Units: metres, ground at z = 0, +X toward the road, +Y along the road. Colours are the code's
defaults (sRGB). Each part: (shape, cx, cy, z0, z1, size_x, size_y, (r, g, b)); a cylinder's
size is its diameter.
"""
RED = (196, 40, 36)          # HydrantBody default
SEAT = (118, 84, 56)         # BenchSeat default
FRAME = (40, 44, 42)         # street_metal default
BIN = (34, 58, 44)
BOLLARD = (70, 72, 72)
USPS = (30, 62, 132)
BOX_BLACK = (28, 28, 30)     # BoxColours[0]
POST_WHITE = (226, 224, 218) # PostColours[0]


def hydrant():
    p = [
        ("cyl", 0, 0, 0.0, 0.06, 0.31, 0.31, RED),        # base flange (r 0.16-0.15)
        ("cyl", 0, 0, 0.06, 0.58, 0.215, 0.215, RED),     # barrel (r 0.11-0.105)
        ("cyl", 0, 0, 0.58, 0.62, 0.25, 0.25, RED),       # upper flange
        ("cyl", 0, 0, 0.62, 0.72, 0.18, 0.18, RED),       # bonnet (r 0.12-0.06)
        ("cyl", 0, 0, 0.72, 0.77, 0.045, 0.045, RED),     # operating nut
        ("box", 0.15, 0, 0.36, 0.49, 0.12, 0.13, RED),    # pumper nozzle cap
        ("box", 0, 0.14, 0.40, 0.48, 0.08, 0.09, RED),    # hose nozzles
        ("box", 0, -0.14, 0.40, 0.48, 0.08, 0.09, RED),
    ]
    return p


def bench():
    p = []
    for end in (-0.75, 0.75):
        p.append(("box", 0, end, 0.0, 0.43, 0.42, 0.05, FRAME))
        p.append(("box", -0.21, end, 0.43, 0.86, 0.05, 0.05, FRAME))
    for k in range(4):
        p.append(("box", 0.15 - 0.1 * k, 0, 0.43, 0.46, 0.075, 1.8, SEAT))
    for k in range(3):
        z = 0.55 + 0.1 * k
        p.append(("box", -0.23, 0, z, z + 0.075, 0.03, 1.8, SEAT))
    return p


def mailbox():
    floor = 1.09  # road + 1.09 m (USPS 41-45 in), curb height taken as 0 here
    return [
        ("box", -0.12, 0, 0.0, floor, 0.09, 0.09, POST_WHITE),
        ("box", 0.02, 0, floor - 0.06, floor, 0.52, 0.10, POST_WHITE),
        ("box", 0.04, 0, floor, floor + 0.14, 0.48, 0.16, BOX_BLACK),
        ("box", 0.04, 0, floor + 0.14, floor + 0.20, 0.48, 0.10, BOX_BLACK),  # the ridge, as a box
    ]


def post_box():
    return [
        ("box", 0, 0, 0.05, 1.05, 0.48, 0.53, USPS),
        ("cyl", 0, 0, 1.05, 1.24, 0.46, 0.46, USPS),
        ("box", 0, -0.2, 0.0, 0.06, 0.42, 0.05, (40, 40, 42)),
        ("box", 0, 0.2, 0.0, 0.06, 0.42, 0.05, (40, 40, 42)),
    ]


def bin_():
    return [
        ("cyl", 0, 0, 0.0, 0.82, 0.57, 0.57, BIN),
        ("cyl", 0, 0, 0.82, 0.92, 0.42, 0.42, BIN),
    ]


def bollard():
    return [
        ("cyl", 0, 0, 0.0, 0.86, 0.17, 0.17, BOLLARD),
        ("cyl", 0, 0, 0.86, 0.93, 0.115, 0.115, BOLLARD),
    ]


def bus_stop():
    post = (0.3, 0)
    p = [
        ("cyl", post[0], post[1], 0.0, 2.9, 0.07, 0.07, (150, 154, 156)),
        ("box", post[0], post[1] + 0.02, 2.25, 2.85, 0.45, 0.02, (20, 70, 140)),
    ]
    cx = -1.2
    for a in (-1.75, 1.75):
        for d in (-0.7, 0.7):
            p.append(("cyl", cx + d, a, 0.0, 2.4, 0.08, 0.08, FRAME))
    p.append(("box", cx, 0, 2.4, 2.5, 1.6, 3.8, FRAME))
    p.append(("box", cx - 0.7, 0, 0.15, 2.3, 0.02, 3.5, (140, 153, 158)))
    # the bench inside the shelter (Bench() at 1.6 m back), seat grey
    for part in bench():
        s, x, y, z0, z1, sx, sy, c = part
        p.append((s, x - 1.6, y, z0, z1, sx, sy, (120, 124, 126) if c == SEAT else c))
    return p


BOXES = {
    "hydrant": hydrant,
    "bench": bench,
    "mailbox": mailbox,
    "post_box": post_box,
    "bin": bin_,
    "bollard": bollard,
    "bus_stop": bus_stop,
}
