"""Race-car cabins for the five race cars (OSDS 4.1): bare, with the right wheel, a display or gauges,
roll cage tubes and belts. Changes the downloaded models in place of data/art/traffic/<dir>/scene.gltf.

    blender -b -P authoring/cars/race_cabins.py -- <dir of the 4.0.0 traffic models> data/art/traffic

The input is the 4.0.0 copy of data/art/traffic (git show v4.0.0:<path>), so the script can be run
again from the same start. All shapes are original (MIT); the sizes are estimates from photographs of
each class: no team, maker or sponsor names are modelled.

Positions are in the Unreal vehicle frame (X forward, Y right, Z up, metres), origin mid-wheelbase
on the ground. The glTF import into Blender has x = -Y, y = -X, z = Z.
"""
import math
import os
import sys

import bmesh
import bpy
from mathutils import Matrix, Vector

SRC, DST = sys.argv[sys.argv.index('--') + 1:][:2]


def bl(p):
    return Vector((-p[1], -p[0], p[2]))


def unreal(v):
    return Vector((-v.y, -v.x, v.z))


def material(name, rgb, metallic=0.0, roughness=0.6):
    m = bpy.data.materials.get(name)
    if m:
        return m
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    s = m.node_tree.nodes['Principled BSDF']
    s.inputs['Base Color'].default_value = (*rgb, 1)
    s.inputs['Metallic'].default_value = metallic
    s.inputs['Roughness'].default_value = roughness
    m.diffuse_color = (*rgb, 1)
    return m


def screen_material():
    """The display: a dark 256 x 128 texture the game draws the live speed on."""
    m = material('cab_screen', (0.01, 0.012, 0.015), 0.0, 0.25)
    nodes = m.node_tree.nodes
    if not any(n.type == 'TEX_IMAGE' for n in nodes):
        img = bpy.data.images.new('cab_screen', 256, 128, alpha=False)
        px = []
        for y in range(128):
            for x in range(256):
                edge = x < 5 or x > 250 or y < 5 or y > 122
                px += [0.09, 0.09, 0.1, 1.0] if edge else [0.012, 0.016, 0.02, 1.0]
        img.pixels = px
        os.makedirs(bpy.app.tempdir, exist_ok=True)
        img.filepath_raw = os.path.join(bpy.app.tempdir, 'cab_screen.png')
        img.file_format = 'PNG'
        img.save()
        t = nodes.new('ShaderNodeTexImage')
        t.image = img
        m.node_tree.links.new(t.outputs['Color'], nodes['Principled BSDF'].inputs['Base Color'])
    return m


def mesh_object(name, bm, mats):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    o = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(o)
    for m in mats:
        me.materials.append(m)
    return o


def add_tube(bm, a, b, radius, slot, sides=12):
    a, b = bl(a), bl(b)
    d = b - a
    rot = d.to_track_quat('Z', 'Y').to_matrix().to_4x4()
    made = bmesh.ops.create_cone(bm, cap_ends=True, segments=sides, radius1=radius, radius2=radius,
                                 depth=d.length, matrix=Matrix.Translation((a + b) / 2) @ rot)
    for f in {f for v in made['verts'] for f in v.link_faces}:
        f.material_index = slot
        f.smooth = len(f.verts) == 4


def add_box(bm, centre, size, slot, pitch=0.0):
    """size = (along X, along Y, up); pitch in degrees, nose up positive."""
    sx, sy, sz = size
    mat = Matrix.Translation(bl(centre)) @ Matrix.Rotation(-math.radians(pitch), 4, 'X') @ Matrix.Diagonal((sy, sx, sz, 1))
    made = bmesh.ops.create_cube(bm, size=1, matrix=mat)
    for f in {f for v in made['verts'] for f in v.link_faces}:
        f.material_index = slot


def add_screen(bm, centre, width, height, tilt, slot):
    """A display face turned toward the driver (leaning back by tilt degrees), with UVs."""
    t = math.radians(tilt)
    up = Vector((math.sin(t), 0, math.cos(t)))  # Unreal frame
    right = Vector((0, 1, 0))
    c = Vector(centre)
    uv = bm.loops.layers.uv.verify()
    corners = [(-1, -1, 0, 0), (1, -1, 1, 0), (1, 1, 1, 1), (-1, 1, 0, 1)]
    verts = [bm.verts.new(bl(c + right * (x * width / 2) + up * (y * height / 2))) for x, y, _, _ in corners]
    face = bm.faces.new(verts)
    face.normal_update()
    if face.normal.dot(bl((-1, 0, 0))) < 0:
        face.normal_flip()
    face.material_index = slot
    at = {v: (u, w) for v, (_, _, u, w) in zip(verts, corners)}
    for loop in face.loops:
        loop[uv].uv = at[loop.vert]


def race_wheel(centre, tilt, display, fit_width=1.0):
    """A rectangular race wheel (about 30 x 18 cm, estimate) on its column; replaces the model's
    round one. The display, when asked for, sits in its middle, as on open-wheel and prototype cars."""
    for o in [o for o in bpy.data.objects if o.name.startswith('steering')]:
        bpy.data.objects.remove(o)
    mats = [material('cab_wheel', (0.012, 0.012, 0.014), 0.2, 0.45), material('cab_grip', (0.02, 0.02, 0.02), 0.0, 0.85),
            screen_material(), material('cab_button_a', (0.55, 0.02, 0.02), 0.0, 0.4), material('cab_button_b', (0.6, 0.45, 0.02), 0.0, 0.4)]
    bm = bmesh.new()
    t = math.radians(tilt)
    n = Vector((-math.cos(t), 0, math.sin(t)))      # toward the driver
    up = Vector((math.sin(t), 0, math.cos(t)))
    right = Vector((0, 1, 0))
    c = Vector(centre)

    def p(y, z, out=0.0):
        return c + right * y + up * z + n * out

    for side in (-1, 1):
        add_tube(bm, p(side * 0.142, -0.075), p(side * 0.142, 0.07), 0.019, 1)          # grips
        add_tube(bm, p(side * 0.142, 0.07), p(side * 0.095, 0.092), 0.012, 0)           # upper horns
        add_tube(bm, p(side * 0.142, -0.075), p(side * 0.09, -0.092), 0.012, 0)         # lower horns
        add_tube(bm, p(side * 0.085, 0.0), p(side * 0.142, 0.0), 0.014, 0)              # arms
        for z, slot in ((0.03, 3), (-0.005, 4), (-0.04, 3)):
            add_tube(bm, p(side * 0.102, z, 0.012), p(side * 0.102, z, 0.024), 0.009, slot, 10)
    add_tube(bm, p(-0.095, 0.092), p(0.095, 0.092), 0.012, 0)
    add_tube(bm, p(-0.09, -0.092), p(0.09, -0.092), 0.012, 0)
    add_tube(bm, p(0, 0, -0.045), p(0, 0, -0.012), 0.03, 0)                          # hub boss on the column
    add_box(bm, p(0, -0.005), (0.026, 0.19, 0.12), 0, pitch=-tilt)  # top away from the driver, as the wheel
    for x in (-0.06, -0.02, 0.02, 0.06):
        add_tube(bm, p(x, -0.066, 0.012), p(x, -0.066, 0.026), 0.009, 4 if x < 0 else 3, 10)
    if display:
        add_screen(bm, p(0, 0.035, 0.016), 0.124, 0.062, tilt, 2)
    # The game fits some models across to the car's track, wheel and all: undo that here, so the wheel
    # keeps its true width on screen.
    for v in bm.verts:
        v.co.x /= fit_width  # Blender x is across the car
    mesh_object('steering wheel', bm, mats)
    # the column: it does not turn
    col = bmesh.new()
    add_tube(col, p(0, 0, -0.03), p(0, 0, -0.24), 0.022, 0)
    mesh_object('cab_column', col, [material('cab_column', (0.03, 0.03, 0.035), 0.6, 0.4)])


def belts(x, y, z_shoulder):
    """A six-point harness lying on the seat: two shoulder straps, the lap belt and its buckle."""
    bm = bmesh.new()
    for side in (-1, 1):
        add_tube(bm, (x - 0.16, y + side * 0.085, z_shoulder), (x - 0.02, y + side * 0.045, z_shoulder - 0.36), 0.016, 0, 6)
        add_tube(bm, (x - 0.02, y + side * 0.045, z_shoulder - 0.36), (x - 0.06, y + side * 0.2, z_shoulder - 0.42), 0.016, 0, 6)
    add_box(bm, (x - 0.01, y, z_shoulder - 0.37), (0.03, 0.07, 0.07), 1)
    mesh_object('cab_belts', bm, [material('cab_belt', (0.25, 0.012, 0.01), 0.0, 0.8),
                                  material('cab_buckle', (0.4, 0.4, 0.42), 1.0, 0.3)])


def tubes(name, radius, *runs):
    """Roll cage tubes: each run is a list of points joined in turn."""
    bm = bmesh.new()
    for run in runs:
        for a, b in zip(run, run[1:]):
            add_tube(bm, a, b, radius, 0)
    mesh_object(name, bm, [material('cab_cage', (0.16, 0.17, 0.18), 0.85, 0.42)])


def panels(name, rgb, roughness, *boxes):
    bm = bmesh.new()
    for centre, size, pitch in boxes:
        add_box(bm, centre, size, 0, pitch)
    mesh_object(name, bm, [material(name, rgb, 0.0, roughness)])


def cut(obj_name, keep):
    """Drop the faces of the objects whose name starts with obj_name for which keep(centre, material) is False."""
    for o in [o for o in bpy.data.objects if o.type == 'MESH' and o.name.startswith(obj_name)]:
        bm = bmesh.new()
        bm.from_mesh(o.data)
        gone = [f for f in bm.faces if not keep(unreal(o.matrix_world @ f.calc_center_median()),
                                               o.data.materials[f.material_index].name)]
        bmesh.ops.delete(bm, geom=gone, context='FACES')
        bm.to_mesh(o.data)
        bm.free()
        print('cut', o.name, len(gone), 'faces')


def stockcar():
    # The window net was drawn with a rusty cloth texture; real nets are black webbing.
    for o in bpy.data.objects:
        if o.type == 'MESH' and o.name == 'net':
            o.data.materials.clear()
            o.data.materials.append(material('cab_net', (0.012, 0.012, 0.012), 0.0, 0.9))
            for f in o.data.polygons:
                f.material_index = 0
    # A flat black gauge panel above the wheel, on the right of the column, as on Gen 4 stock cars.
    panels('cab_panel', (0.012, 0.012, 0.013), 0.55, ((0.54, -0.245, 0.875), (0.03, 0.40, 0.125), 0.0))
    belts(-0.08, -0.39, 0.86)


def ovalcar():
    # Dark window faces lay in front of the mirror glass and showed as black boxes.
    cut('Mirrors', lambda c, m: not m.startswith('ow_Window'))
    race_wheel((0.69, 0.0, 0.565), 15.0, display=True)
    belts(0.24, 0.0, 0.62)


def formulacar():
    race_wheel((0.70, 0.0, 0.65), 15.0, display=True)  # high enough to be in view
    belts(0.25, 0.0, 0.66)


def prototype():
    # A black strut hung from the roof into the middle of the view.
    cut('body', lambda c, m: not (0.2 < c.x < 1.3 and abs(c.y) < 0.22 and c.z > 0.86))
    race_wheel((0.77, 0.0, 0.595), 14.0, display=True, fit_width=1.073)
    # A flat matt dash shelf hides the nose's inside and the body's lettering seen from behind.
    panels('cab_dash', (0.012, 0.012, 0.013), 0.85,
           ((0.99, 0.0, 0.645), (0.22, 0.66, 0.02), 4.0),
           ((0.89, 0.0, 0.535), (0.02, 0.66, 0.2), 0.0))
    tubes('cab_cage', 0.022,
          [(0.93, -0.5, 0.64), (0.7, -0.47, 1.0), (-0.15, -0.44, 1.08)],
          [(0.93, 0.5, 0.64), (0.7, 0.47, 1.0), (-0.15, 0.44, 1.08)],
          [(0.7, -0.47, 1.0), (0.7, 0.47, 1.0)],
          [(0.9, -0.5, 0.66), (0.9, 0.5, 0.66)])
    belts(0.33, 0.0, 0.66)


def gt1():
    race_wheel((0.93, 0.0, 0.61), 14.0, display=True)
    panels('cab_dash', (0.012, 0.012, 0.013), 0.85,
           ((1.14, 0.0, 0.615), (0.22, 0.9, 0.025), 5.0),
           ((1.04, 0.0, 0.51), (0.02, 0.9, 0.19), 0.0))
    tubes('cab_cage', 0.022,
          [(1.12, -0.6, 0.55), (0.78, -0.47, 0.945), (0.1, -0.43, 0.97)],
          [(1.12, 0.6, 0.55), (0.78, 0.47, 0.945), (0.1, 0.43, 0.97)],
          [(1.12, -0.55, 0.585), (1.12, 0.55, 0.585)],
          [(0.95, -0.62, 0.55), (0.1, -0.62, 0.34)],
          [(0.95, 0.62, 0.55), (0.1, 0.62, 0.34)])
    belts(0.52, 0.0, 0.66)


CARS = {'stockcar-1154e18c': stockcar, 'ovalcar-d1584638': ovalcar, 'prototype-8f711f4d': prototype,
        'gt1-9231bfaf': gt1, 'formulacar-de780743': formulacar}

for folder, change in CARS.items():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=os.path.join(SRC, folder, 'scene.gltf'))
    change()
    bpy.ops.export_scene.gltf(filepath=os.path.join(DST, folder, 'scene.gltf'), export_format='GLTF_SEPARATE',
                              export_texture_dir='textures', export_yup=True)
    print('WROTE', folder)
