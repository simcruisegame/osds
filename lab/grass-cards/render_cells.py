"""Renders the grass-card cells from Poly Haven plants (CC0). Run by make_cards.py in Blender:
blender -b --factory-startup -P render_cells.py -- <plant folder> <output folder>
Each cell is a side view of a clump: many plants set in a strip, drawn with their albedo alone (no light)."""
import bpy, math, os, random, sys
from mathutils import Matrix, Vector

SRC, OUT = sys.argv[sys.argv.index("--") + 1:][:2]
W, VARIANTS = 0.8, 4                                  # metres across a card
# row: (height of the card in metres, [(plant, name part, dry colours, weight, scale lo, scale hi)], plants a card, strip share)
ROWS = [
    ("field", 0.70, [("grass_medium_01", "tall", 0, 5, 1.6, 2.4), ("grass_medium_01", "large", 0, 2, 1.1, 1.6), ("grass_medium_02", "", 0, 5, 1.2, 1.75),
                     ("grass_medium_01", "mid", 0, 2, 1.4, 2.2)], 34, 0.60),
    ("cured", 0.60, [("grass_medium_01", "tall", 1, 6, 1.5, 2.1), ("grass_medium_02", "", 1, 5, 1.1, 1.6), ("grass_medium_01", "large", 1, 2, 1.1, 1.6)], 28, 0.62),
    ("bunch", 0.35, [("grass_medium_01", "large", 1, 4, 0.9, 1.15), ("grass_medium_01", "large", 0, 2, 0.8, 1.1), ("grass_medium_02", "e", 1, 3, 0.7, 0.85),
                     ("grass_medium_01", "tiny", 1, 3, 1.0, 1.6)], 13, 0.50),
    ("weeds", 0.70, [("dandelion_01", "", 0, 3, 1.2, 1.7), ("weed_plant_02", "", 0, 4, 1.2, 1.9), ("celandine_01", "", 0, 1, 1.0, 1.4), ("nettle_plant", "tall", 0, 1.5, 1.8, 2.6),
                     ("grass_medium_01", "large", 0, 3, 0.9, 1.3), ("grass_medium_02", "", 0, 3, 0.9, 1.3)], 22, 0.52),
]

bpy.ops.object.select_all(action="SELECT"); bpy.ops.object.delete()
scene = bpy.context.scene
scene.render.engine = "CYCLES"; scene.cycles.device = "CPU"; scene.cycles.samples = 24
scene.cycles.transparent_max_bounces = 64; scene.cycles.max_bounces = 0
scene.render.film_transparent = True
scene.view_settings.view_transform = "Standard"
scene.render.image_settings.file_format = "PNG"; scene.render.image_settings.color_mode = "RGBA"

def material(plant, dry):
    folder = os.path.join(SRC, plant, "textures")
    diff = os.path.join(folder, "dry_diff.png") if dry else os.path.join(folder, plant + "_diff_1k.jpg")
    m = bpy.data.materials.new(plant + str(dry)); m.use_nodes = True
    n, l = m.node_tree.nodes, m.node_tree.links; n.clear()
    col = n.new("ShaderNodeTexImage"); col.image = bpy.data.images.load(diff)
    alpha = n.new("ShaderNodeTexImage"); alpha.image = bpy.data.images.load(os.path.join(folder, "Alpha.png")); alpha.image.colorspace_settings.name = "Non-Color"
    em, tr, mix, out = n.new("ShaderNodeEmission"), n.new("ShaderNodeBsdfTransparent"), n.new("ShaderNodeMixShader"), n.new("ShaderNodeOutputMaterial")
    l.new(col.outputs["Color"], em.inputs["Color"]); l.new(alpha.outputs["Color"], mix.inputs[0])
    l.new(tr.outputs[0], mix.inputs[1]); l.new(em.outputs[0], mix.inputs[2]); l.new(mix.outputs[0], out.inputs["Surface"])
    return m

plants, materials = {}, {}
for plant in sorted({p[0] for r in ROWS for p in r[2]}):
    bpy.ops.import_scene.gltf(filepath=os.path.join(SRC, plant, plant + "_1k.gltf"))
    for o in list(bpy.context.selected_objects):
        if o.type == "MESH":
            me = o.data.copy(); me.transform(Matrix(o.matrix_world.to_3x3().to_4x4()))
            zs = [v.co.z for v in me.vertices]; cx = sum(v.co.x for v in me.vertices) / len(zs); cy = sum(v.co.y for v in me.vertices) / len(zs)
            me.transform(Matrix.Translation((-cx, -cy, -min(zs))))
            plants.setdefault(plant, []).append((o.name[len(plant):], me, max(zs) - min(zs)))
        bpy.data.objects.remove(o)

cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam")); scene.collection.objects.link(cam); scene.camera = cam
cam.data.type = "ORTHO"; cam.data.ortho_scale = W; cam.rotation_euler = (math.pi / 2, 0, 0)
for ri, (row, H, kinds, count, share) in enumerate(ROWS):
    for v in range(VARIANTS):
        rnd = random.Random(1000 * ri + v); made = []
        for _ in range(count):
            plant, part, dry, _, lo, hi = rnd.choices(kinds, [k[3] for k in kinds])[0]
            choice = [p for p in plants[plant] if part in p[0].replace("LOD0", "")] or plants[plant]
            _, me, h = rnd.choice(choice)
            if (plant, dry) not in materials: materials[(plant, dry)] = material(plant, dry)
            o = bpy.data.objects.new("p", me.copy()); o.data.materials.clear(); o.data.materials.append(materials[(plant, dry)])
            s = min(rnd.uniform(lo, hi), 0.96 * H / max(h, 0.01))
            x = rnd.gauss(0, 0.45) * share * W / 2
            x = max(-share * W / 2, min(share * W / 2, x))
            # the outer plants lean out, as a clump does
            o.matrix_world = Matrix.Translation((x, rnd.uniform(-0.12, 0.12), -0.01)) @ Matrix.Rotation(x / W * 0.7, 4, "Y") @ Matrix.Rotation(rnd.uniform(0, 2 * math.pi), 4, "Z") @ Matrix.Scale(s, 4)
            scene.collection.objects.link(o); made.append(o)
        cam.location = (0, -5, H / 2)
        scene.render.resolution_x = 1024; scene.render.resolution_y = round(1024 * H / W); scene.render.resolution_percentage = 100
        scene.render.filepath = os.path.join(OUT, f"{ri}-{v}-{row}.png"); bpy.ops.render.render(write_still=True)
        for o in made:
            me = o.data; bpy.data.objects.remove(o); bpy.data.meshes.remove(me)
