"""OSDS curbside mailbox: our own model (no third-party art), built from numbers, exported as
data/art/props/mailbox.glb and rendered for the street-props sheet.

Run (Blender 5.3, no window):
  blender -b --factory-startup --python scripts/props/mailbox.py -- --out data/art/props/mailbox.glb --render <dir>

Sizes (metres):
- The box's floor 1.09 m above the road: USPS asks for 41-45 in (1.04-1.14 m) from the road surface
  to the floor of the box (USPS curbside mailbox guidelines; the code uses the middle).
- A No. 1 (T1) rural box: about 0.48 m long, 0.16 m wide, 0.22 m tall with a round top
  (18 3/4 x 6 1/4 x 8 5/8 in, USPS-STD-7 size class 1; rounded here to the code's numbers).
- A 4x4 wood post: 3.5 x 3.5 in dressed (0.089 m), set 0.30 m into the ground (estimate) on an arm
  0.50 m long so the door hangs over the curb line.
- Door at the road end, a red flag on the side, no lettering or logos.

Axes: +X toward the road (the door), +Z up, origin the post's centre at road level. glTF export
turns this into +Y up; OsdsStreetProps turns it back into Unreal's axes.

Materials: the name says which per-place colour the game paints on it: tint1_* (box and door,
OsdsStreetFurniture's BoxColours), tint2_* (post and arm, PostColours); flag keeps its red.
"""
import argparse
import math
import os
import sys

import bpy
import bmesh

FLOOR = 1.09
BOX_L, BOX_W, BOX_WALL = 0.48, 0.16, 0.14   # the round top adds BOX_W / 2: 0.22 m in all
BOX_X0 = -0.08                               # box from the post's back face to 0.40 m toward the road
POST = 0.089
POST_DEPTH = 0.30
ARM_L, ARM_W, ARM_H = 0.50, 0.12, 0.05
ROUND_SEGMENTS = 10


def srgb(r, g, b):
    def lin(c):
        c /= 255.0
        return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
    return (lin(r), lin(g), lin(b), 1.0)


def material(name, rgba, rough, metal):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    p = m.node_tree.nodes.get("Principled BSDF")
    p.inputs["Base Color"].default_value = rgba
    p.inputs["Roughness"].default_value = rough
    p.inputs["Metallic"].default_value = metal
    return m


def box(bm, x0, x1, y0, y1, z0, z1):
    v = [bm.verts.new((x, y, z)) for z in (z0, z1) for y in (y0, y1) for x in (x0, x1)]
    faces = [(0, 2, 3, 1), (4, 5, 7, 6), (0, 1, 5, 4), (2, 6, 7, 3), (0, 4, 6, 2), (1, 3, 7, 5)]
    for f in faces:
        bm.faces.new([v[i] for i in f])


def d_profile(w, wall, segments):
    """The box's section in (y, z): straight walls, then a half round top."""
    r = w / 2.0
    pts = [(-r, 0.0), (r, 0.0), (r, wall)]
    for k in range(1, segments):
        a = math.pi * k / segments
        pts.append((r * math.cos(a), wall + r * math.sin(a)))
    pts.append((-r, wall))
    return pts


def extrude(bm, profile, x0, x1, z, cap0=True, cap1=True, inflate=0.0):
    ring0, ring1 = [], []
    for y, zz in profile:
        s = 1.0 + inflate
        ring0.append(bm.verts.new((x0, y * s, z + zz * s - inflate * 0.01)))
        ring1.append(bm.verts.new((x1, y * s, z + zz * s - inflate * 0.01)))
    n = len(profile)
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new((ring0[i], ring0[j], ring1[j], ring1[i]))
    if cap0:
        bm.faces.new(list(reversed(ring0)))
    if cap1:
        bm.faces.new(ring1)


def mesh_object(name, build, mat):
    me = bpy.data.meshes.new(name)
    bm = bmesh.new()
    build(bm)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(me)
    bm.free()
    for poly in me.polygons:
        poly.use_smooth = False
    me.materials.append(mat)
    ob = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(ob)
    return ob


def build_mailbox(box_rgb=(28, 28, 30), post_rgb=(226, 224, 218)):
    m_box = material("tint1_box", srgb(*box_rgb), 0.45, 0.0)
    m_post = material("tint2_post", srgb(*post_rgb), 0.7, 0.0)
    m_flag = material("flag", srgb(196, 32, 28), 0.5, 0.0)
    h = POST / 2
    obs = []
    obs.append(mesh_object("post", lambda bm: box(bm, -h, h, -h, h, -POST_DEPTH, FLOOR - ARM_H), m_post))
    obs.append(mesh_object("arm", lambda bm: box(bm, -h - 0.02, -h - 0.02 + ARM_L, -ARM_W / 2, ARM_W / 2, FLOOR - ARM_H, FLOOR), m_post))
    prof = d_profile(BOX_W, BOX_WALL, ROUND_SEGMENTS)
    obs.append(mesh_object("box", lambda bm: extrude(bm, prof, BOX_X0, BOX_X0 + BOX_L - 0.006, FLOOR), m_box))
    # The door: a slightly larger lid on the road end, with a pull tab at its top.
    def door(bm):
        extrude(bm, prof, BOX_X0 + BOX_L - 0.006, BOX_X0 + BOX_L + 0.004, FLOOR, inflate=0.06)
        box(bm, BOX_X0 + BOX_L + 0.004, BOX_X0 + BOX_L + 0.024, -0.02, 0.02, FLOOR + BOX_WALL + 0.02, FLOOR + BOX_WALL + 0.045)
    obs.append(mesh_object("door", door, m_box))
    # The flag on the street side (+Y), down: an arm along the box with a plate at its end.
    def flag(bm):
        y = BOX_W / 2 + 0.006
        box(bm, BOX_X0 + 0.10, BOX_X0 + 0.30, y, y + 0.006, FLOOR + 0.05, FLOOR + 0.07)
        box(bm, BOX_X0 + 0.24, BOX_X0 + 0.32, y, y + 0.006, FLOOR + 0.05, FLOOR + 0.11)
    obs.append(mesh_object("flag", flag, m_flag))
    return obs


def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def export(path):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    bpy.ops.export_scene.gltf(filepath=path, export_format="GLB", export_yup=True, export_apply=True,
                              export_materials="EXPORT", export_texcoords=True, export_normals=True)


def tris():
    n = 0
    for ob in bpy.context.scene.objects:
        if ob.type == "MESH":
            n += sum(len(p.vertices) - 2 for p in ob.data.polygons)
    return n


def render(path, px=1024):
    """The sheet's look: grey ground, a sun from behind the camera's left, a 1.8 m bar of 0.3 m
    stripes, camera 35 degrees round and 25 degrees up, 30 degree lens."""
    scene = bpy.context.scene
    ground = material("ground", (0.18, 0.18, 0.18, 1), 0.9, 0.0)
    bpy.ops.mesh.primitive_plane_add(size=200, location=(0, 0, 0))
    bpy.context.object.data.materials.append(ground)
    for k in range(6):
        c = material("bar%d" % k, (0.02, 0.02, 0.02, 1) if k % 2 else (0.9, 0.9, 0.9, 1), 0.6, 0.0)
        bpy.ops.mesh.primitive_cylinder_add(radius=0.03, depth=0.3, location=(0.3, -0.6, 0.15 + 0.3 * k))
        bpy.context.object.data.materials.append(c)
    bpy.ops.object.light_add(type="SUN", rotation=(math.radians(40), 0, math.radians(-145 + 90)))
    bpy.context.object.data.energy = 4.0
    world = bpy.data.worlds.new("sky")
    world.use_nodes = True
    world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.35, 0.38, 0.42, 1)
    world.node_tree.nodes["Background"].inputs["Strength"].default_value = 0.8
    scene.world = world
    az, el = math.radians(35.0), math.radians(25.0)   # Unreal's -35 deg (its Y is Blender's -Y)
    target = (0.1, -0.1, 0.75)
    dist = 5.2
    loc = (target[0] + dist * math.cos(el) * math.cos(az), target[1] + dist * math.cos(el) * math.sin(az), target[2] + dist * math.sin(el))
    bpy.ops.object.camera_add(location=loc)
    cam = bpy.context.object
    cam.data.lens_unit = "FOV"
    cam.data.angle = math.radians(30)
    direction = [target[i] - loc[i] for i in range(3)]
    import mathutils
    cam.rotation_euler = mathutils.Vector(direction).to_track_quat("-Z", "Y").to_euler()
    scene.camera = cam
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 64
    scene.render.resolution_x = scene.render.resolution_y = px
    scene.view_settings.view_transform = "AgX" if "AgX" in [v.identifier for v in scene.view_settings.bl_rna.properties["view_transform"].enum_items] else "Standard"
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True)


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--render", default="")
    a = ap.parse_args(argv)
    clear()
    build_mailbox()
    count = tris()
    export(a.out)
    print("MAILBOX", a.out, "tris", count)
    if a.render:
        os.makedirs(a.render, exist_ok=True)
        # The colour variants the game paints (OsdsStreetFurniture BoxColours x PostColours).
        variants = [("black_white", (28, 28, 30), (226, 224, 218)), ("white_wood", (200, 200, 196), (96, 72, 52)),
                    ("grey_black", (90, 92, 94), (40, 40, 42)), ("green_white", (40, 60, 46), (226, 224, 218))]
        for name, b, p in variants:
            clear()
            build_mailbox(b, p)
            render(os.path.join(os.path.abspath(a.render), "OSDS_Mailbox_%s.png" % name))
        print("RENDERED", len(variants))


main()
