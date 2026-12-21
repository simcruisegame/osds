"""Runs inside the Unreal Editor (-ExecutePythonScript): one picture per CARLA mesh for the
street-prop contact sheets. Started by scripts/carla-prop-sheets.ps1; not part of the game.

Each mesh stands on a neutral grey ground (linear albedo 0.18) beside a 1.8 m scale bar
(six 0.3 m stripes, white and dark), seen from the 3/4 front at the same light and exposure.
Writes <out>/<kind>/<mesh>.png and <out>/meta.json (triangles, size in m, materials, textures).

Settings come from environment variables:
  OSDS_SHEET_JOB  JSON file {"out": dir, "kinds": {kind: [object path, ...]}}
  OSDS_SHEET_PX   picture size in pixels (default 1024)
"""
import json
import math
import os
import time
import traceback

import sys

import unreal

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import boxes  # noqa: E402  (today's code-built furniture, for the candidate sheet)

JOB = json.load(open(os.environ["OSDS_SHEET_JOB"], encoding="utf-8-sig"))
OUT = JOB["out"]
PX = int(os.environ.get("OSDS_SHEET_PX", "1024"))
WARM_FRAMES = int(JOB.get("warm_frames", 45))
FOV = 30.0
AZIMUTH = float(JOB.get("azimuth", -35.0))   # degrees from +X, around Z
ELEVATION = float(JOB.get("elevation", 25.0))  # the horizon stays out of the frame
LOG = open(os.path.join(OUT, "render-log.txt"), "a", encoding="utf-8")


def log(msg):
    line = time.strftime("%H:%M:%S ") + str(msg)
    LOG.write(line + "\n")
    LOG.flush()
    unreal.log("OSDS_SHEET " + str(msg))


def world():
    return unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()


def actors():
    return unreal.get_editor_subsystem(unreal.EditorActorSubsystem)


def flat_material():
    """M_SheetFlat: a vector parameter Color into base colour, roughness 0.85."""
    path = "/Game/Sheet/M_SheetFlat"
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        return unreal.load_asset(path)
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    mat = tools.create_asset("M_SheetFlat", "/Game/Sheet", unreal.Material, unreal.MaterialFactoryNew())
    mel = unreal.MaterialEditingLibrary
    col = mel.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -300, 0)
    col.set_editor_property("parameter_name", "Color")
    col.set_editor_property("default_value", unreal.LinearColor(0.18, 0.18, 0.18, 1))
    rough = mel.create_material_expression(mat, unreal.MaterialExpressionConstant, -300, 200)
    rough.set_editor_property("r", 0.85)
    mel.connect_material_property(col, "", unreal.MaterialProperty.MP_BASE_COLOR)
    mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    mel.recompile_material(mat)
    return mat


def mid(component, base, color):
    m = component.create_dynamic_material_instance(0, base)
    m.set_vector_parameter_value("Color", color)
    return m


def spawn_mesh(mesh_path, loc, scale=unreal.Vector(1, 1, 1)):
    a = actors().spawn_actor_from_class(unreal.StaticMeshActor, loc, unreal.Rotator(0, 0, 0))
    c = a.static_mesh_component
    c.set_mobility(unreal.ComponentMobility.MOVABLE)
    c.set_static_mesh(unreal.load_asset(mesh_path))
    a.set_actor_scale3d(scale)
    return a


class Stage:
    def __init__(self):
        lvl = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
        lvl.load_level("/Engine/Maps/Entry")
        for a in actors().get_all_level_actors():
            if not isinstance(a, (unreal.WorldSettings,)):
                try:
                    actors().destroy_actor(a)
                except Exception:
                    pass
        self.flat = flat_material()
        # Ground: 200 m plane, neutral grey.
        g = spawn_mesh("/Engine/BasicShapes/Plane", unreal.Vector(0, 0, 0), unreal.Vector(200, 200, 1))
        mid(g.static_mesh_component, self.flat, unreal.LinearColor(0.18, 0.18, 0.18, 1))
        # Sun: low-ish and from the camera's side, so faces read and the shadow falls behind.
        sun = actors().spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 500),
                                              unreal.Rotator(0, -40, AZIMUTH + 145))
        sc = sun.light_component
        sc.set_mobility(unreal.ComponentMobility.MOVABLE)
        sc.set_intensity(float(JOB.get("sun_lux", 8.0)))
        sc.set_editor_property("atmosphere_sun_light", False)
        sky = actors().spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0, 0, 300), unreal.Rotator(0, 0, 0))
        k = sky.light_component
        k.set_mobility(unreal.ComponentMobility.MOVABLE)
        k.set_editor_property("source_type", unreal.SkyLightSourceType.SLS_SPECIFIED_CUBEMAP)
        k.set_editor_property("cubemap", unreal.load_asset("/Engine/MapTemplates/Sky/DaylightAmbientCubemap"))
        k.set_editor_property("intensity", float(JOB.get("sky_intensity", 1.0)))
        k.set_editor_property("lower_hemisphere_is_black", False)
        k.recapture_sky()
        # Camera.
        self.rt = unreal.RenderingLibrary.create_render_target2d(world(), PX, PX, unreal.TextureRenderTargetFormat.RTF_RGBA8)
        cam = actors().spawn_actor_from_class(unreal.SceneCapture2D, unreal.Vector(0, 0, 200), unreal.Rotator(0, 0, 0))
        cc = cam.capture_component2d
        cc.set_editor_property("fov_angle", FOV)
        cc.set_editor_property("texture_target", self.rt)
        cc.set_editor_property("capture_source", unreal.SceneCaptureSource.SCS_FINAL_COLOR_LDR)
        cc.set_editor_property("capture_every_frame", True)
        cc.set_editor_property("capture_on_movement", True)
        cc.set_editor_property("always_persist_rendering_state", True)
        pp = cc.get_editor_property("post_process_settings")
        for name, value in [
            ("auto_exposure_method", unreal.AutoExposureMethod.AEM_MANUAL),
            ("auto_exposure_bias", float(JOB.get("exposure_bias", 0.0))),
            ("auto_exposure_apply_physical_camera_exposure", False),
            ("motion_blur_amount", 0.0),
            ("bloom_intensity", 0.0),
            ("vignette_intensity", 0.0),
            ("lens_flare_intensity", 0.0),
            ("local_exposure_highlight_contrast_scale", 1.0),
            ("local_exposure_shadow_contrast_scale", 1.0),
        ]:
            try:
                pp.set_editor_property("override_" + name, True)
                pp.set_editor_property(name, value)
            except Exception as e:
                log("post process %s: %s" % (name, e))
        cc.set_editor_property("post_process_settings", pp)
        cc.set_editor_property("post_process_blend_weight", 1.0)
        self.cam = cam
        # Scale bar: six 0.3 m stripes, 6 cm thick.
        self.bar = []
        for i in range(6):
            s = spawn_mesh("/Engine/BasicShapes/Cylinder", unreal.Vector(0, 0, 0), unreal.Vector(0.06, 0.06, 0.3))
            col = unreal.LinearColor(0.8, 0.8, 0.8, 1) if i % 2 == 0 else unreal.LinearColor(0.02, 0.02, 0.02, 1)
            mid(s.static_mesh_component, self.flat, col)
            self.bar.append(s)

    def place_bar(self, x, y):
        for i, s in enumerate(self.bar):
            s.set_actor_location(unreal.Vector(x, y, 15 + 30 * i), False, False)

    def aim(self, center, radius):
        dist = radius / math.sin(math.radians(FOV / 2)) * 1.04
        az, el = math.radians(AZIMUTH), math.radians(ELEVATION)
        d = unreal.Vector(math.cos(az) * math.cos(el), math.sin(az) * math.cos(el), math.sin(el))
        loc = center + d * dist
        rot = unreal.MathLibrary.find_look_at_rotation(loc, center)
        self.cam.set_actor_location_and_rotation(loc, rot, False, False)


def finish_loading():
    """Shaders, textures and meshes finished, as before an automation screenshot."""
    try:
        unreal.AutomationLibrary.finish_loading_before_screenshot()
        return True
    except Exception as e:
        log("finish_loading_before_screenshot: %s" % e)
        return False


def material_textures(mi):
    """Textures a material shows: an instance's texture parameters down its parent chain, then
    the base material's own textures for the slots no instance overrides."""
    out, names = [], set()
    cur = mi
    while isinstance(cur, unreal.MaterialInstance):
        try:
            for v in cur.get_editor_property("texture_parameter_values"):
                n = str(v.get_editor_property("parameter_info").get_editor_property("name"))
                t = v.get_editor_property("parameter_value")
                if n not in names and t is not None:
                    names.add(n)
                    out.append(t)
        except Exception as e:
            log("texture parameters of %s: %s" % (cur.get_path_name(), e))
        cur = cur.get_editor_property("parent")
    if isinstance(cur, unreal.Material) and not out:
        try:
            out += [t for t in unreal.MaterialEditingLibrary.get_used_textures(cur) if t is not None]
        except Exception as e:
            log("textures of %s: %s" % (cur.get_path_name(), e))
    return out


def collision_meta(sm):
    """Simple shapes and the complexity flag (for the asset map's collide rule)."""
    out = {}
    for lib in (getattr(unreal, "EditorStaticMeshLibrary", None),
                unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem) if hasattr(unreal, "StaticMeshEditorSubsystem") else None):
        if lib is None:
            continue
        try:
            out["simple"] = int(lib.get_simple_collision_count(sm))
            out["complexity"] = str(lib.get_collision_complexity(sm)).split(".")[-1]
            break
        except Exception:
            pass
    return out


def mesh_meta(sm):
    meta = {}
    try:
        meta["tris"] = int(sm.get_num_triangles(0))
    except Exception:
        meta["tris"] = None
    try:
        meta["lods"] = int(sm.get_num_lods())
        meta["lod_tris"] = [int(sm.get_num_triangles(i)) for i in range(meta["lods"])]
    except Exception:
        pass
    try:
        meta["nanite"] = bool(sm.get_editor_property("nanite_settings").enabled)
    except Exception:
        pass
    box = sm.get_bounding_box()
    meta["size_m"] = [round((box.max.x - box.min.x) / 100, 3), round((box.max.y - box.min.y) / 100, 3),
                      round((box.max.z - box.min.z) / 100, 3)]
    mats, texs, missing = [], {}, []
    for slot in sm.get_editor_property("static_materials"):
        mi = slot.get_editor_property("material_interface")
        if mi is None:
            missing.append(str(slot.get_editor_property("material_slot_name")))
            continue
        p = mi.get_path_name()
        mats.append(p)
        if "WorldGridMaterial" in p or "DefaultMaterial" in p:
            missing.append(p)
        for t in material_textures(mi):
            try:
                texs[t.get_path_name()] = [int(t.blueprint_get_size_x()), int(t.blueprint_get_size_y())]
            except Exception:
                texs[t.get_path_name()] = None
    meta["collision"] = collision_meta(sm)
    meta["materials"] = mats
    meta["textures"] = texs
    meta["missing_materials"] = missing
    sizes = [max(v) for v in texs.values() if v]
    meta["max_texture"] = max(sizes) if sizes else 0
    return meta


class Runner:
    def __init__(self):
        self.queue = [(k, p) for k, paths in JOB["kinds"].items() for p in paths]
        self.queue += [("_box", "box:" + b) for b in JOB.get("boxes", [])]
        # Picture names: the mesh name, or name__folder when one kind has two meshes of that name.
        self.names = {}
        for k, paths in JOB["kinds"].items():
            short = [p.rsplit(".", 1)[-1] for p in paths]
            for p, n in zip(paths, short):
                self.names[(k, p)] = n if short.count(n) == 1 else n + "__" + p.split(".")[0].split("/")[-2]
        self.meta = {}
        meta_path = os.path.join(OUT, "meta.json")
        if os.path.exists(meta_path):
            self.meta = json.load(open(meta_path, encoding="utf-8"))
        self.stage = None
        self.cur = None
        self.wait = 0
        self.done = 0
        self.busy = False
        self.handle = unreal.register_slate_post_tick_callback(self.tick)
        log("queue %d meshes" % len(self.queue))

    def finish(self):
        json.dump(self.meta, open(os.path.join(OUT, "meta.json"), "w", encoding="utf-8"), indent=1)
        unreal.unregister_slate_post_tick_callback(self.handle)
        log("done %d" % self.done)
        open(os.path.join(OUT, "DONE"), "w").write(str(self.done))
        unreal.SystemLibrary.quit_editor()

    def tick(self, dt):
        # Loading a level or finishing compiles can pump Slate, which calls this again: skip those.
        if self.busy:
            return
        self.busy = True
        try:
            self._tick()
        except Exception:
            log(traceback.format_exc())
            if self.cur:
                for a in (self.cur[2] if isinstance(self.cur[2], list) else [self.cur[2]]):
                    try:
                        actors().destroy_actor(a)
                    except Exception:
                        pass
                self.cur = None
        finally:
            self.busy = False

    def frame(self, ex, ey, ez):
        """Bar on the camera's left, just clear of a footprint of half-extents ex, ey; aim at both."""
        az = math.radians(AZIMUTH)
        # The camera looks along yaw AZIMUTH+180; its left (seen in the picture) is (-sin az, cos az).
        off = math.hypot(ex, ey) + 25
        bx, by = -math.sin(az) * off, math.cos(az) * off
        self.stage.place_bar(bx, by)
        lo = unreal.Vector(min(-ex, bx - 5), min(-ey, by - 5), 0)
        hi = unreal.Vector(max(ex, bx + 5), max(ey, by + 5), max(ez, 180))
        self.stage.aim((lo + hi) * 0.5, (hi - lo).length() * 0.5)

    def start_box(self, kind, path):
        name = path[4:]
        parts = boxes.BOXES[name]()
        made = []
        ex = ey = ez = 0.0
        for shape, cx, cy, z0, z1, sx, sy, rgb in parts:
            h = max(z1 - z0, 0.005)
            mesh = "/Engine/BasicShapes/Cube" if shape == "box" else "/Engine/BasicShapes/Cylinder"
            # Engine shapes are 1 m, centred on their middle.
            a = spawn_mesh(mesh, unreal.Vector(cx * 100, cy * 100, (z0 + h / 2) * 100), unreal.Vector(sx, sy, h))
            col = unreal.LinearColor.from_srgb_color(unreal.Color(r=rgb[0], g=rgb[1], b=rgb[2], a=255)) if hasattr(unreal.LinearColor, "from_srgb_color")                 else unreal.LinearColor((rgb[0] / 255) ** 2.2, (rgb[1] / 255) ** 2.2, (rgb[2] / 255) ** 2.2, 1)
            mid(a.static_mesh_component, self.stage.flat, col)
            made.append(a)
            ex, ey, ez = max(ex, abs(cx) * 100 + sx * 50), max(ey, abs(cy) * 100 + sy * 50), max(ez, z1 * 100)
        self.meta.setdefault(kind, {})["box_" + name] = {"path": "code:" + name, "parts": len(parts),
                                                 "size_m": [round(ex / 50, 3), round(ey / 50, 3), round(ez / 100, 3)]}
        self.frame(ex, ey, ez)
        finish_loading()
        self.cur = (kind, path.replace(":", "_"), made)
        self.wait = WARM_FRAMES

    def _tick(self):
        if self.stage is None:
            # Let the editor finish starting (asset registry, startup level) first.
            self.boot = getattr(self, "boot", 0) + 1
            if self.boot < 120:
                return
            self.stage = Stage()
            log("finish loading available: %s" % finish_loading())
            self.wait = 30
            return
        if self.wait > 0:
            self.wait -= 1
            # An idle editor world does not tick its captures: take the picture by hand.
            self.stage.cam.capture_component2d.capture_scene()
            return
        if self.cur is not None:
            kind, path, actor = self.cur
            name = self.names.get((kind, path), path.rsplit(".", 1)[-1])
            d = os.path.join(OUT, kind)
            os.makedirs(d, exist_ok=True)
            unreal.RenderingLibrary.export_render_target(world(), self.stage.rt, d, name + ".png")
            for a in (actor if isinstance(actor, list) else [actor]):
                actors().destroy_actor(a)
            self.cur = None
            self.done += 1
            if self.done % 20 == 0:
                json.dump(self.meta, open(os.path.join(OUT, "meta.json"), "w", encoding="utf-8"), indent=1)
                unreal.SystemLibrary.collect_garbage()
            return
        while self.queue:
            kind, path = self.queue.pop(0)
            name = self.names.get((kind, path), path.rsplit(".", 1)[-1])
            if path.startswith("box:"):
                self.start_box(kind, path)
                return
            if os.path.exists(os.path.join(OUT, kind, name + ".png")) and name in self.meta.get(kind, {}):
                continue
            sm = unreal.load_asset(path)
            if sm is None or not isinstance(sm, unreal.StaticMesh):
                log("cannot load %s" % path)
                self.meta.setdefault(kind, {})[name] = {"path": path, "error": "cannot load"}
                continue
            meta = mesh_meta(sm)
            meta["path"] = path
            self.meta.setdefault(kind, {})[name] = meta
            box = sm.get_bounding_box()
            cx, cy = (box.max.x + box.min.x) / 2, (box.max.y + box.min.y) / 2
            ex, ey, ez = (box.max.x - box.min.x) / 2, (box.max.y - box.min.y) / 2, box.max.z - box.min.z
            a = spawn_mesh(path, unreal.Vector(-cx, -cy, -box.min.z))
            self.frame(ex, ey, ez)
            finish_loading()
            self.cur = (kind, path, a)
            self.wait = WARM_FRAMES
            return
        self.finish()


RUNNER = Runner()
