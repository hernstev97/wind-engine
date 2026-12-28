"""Run inside headless Blender. Independent SI-scale reference using the original glTF."""
import json
import math
import os
from pathlib import Path
import sys

import bpy
import numpy as np
from mathutils import Vector

ROOT = Path.cwd()
SOURCE = ROOT / ".cache/pbr/source"
OUTPUT = Path(sys.argv[sys.argv.index("--output-dir") + 1]).resolve()
SAMPLES = int(sys.argv[sys.argv.index("--samples") + 1])
RAPIDS = Path(sys.argv[sys.argv.index("--rapids") + 1]) if "--rapids" in sys.argv else None
FIXTURE = Path("examples/gi" if "--gi" in sys.argv else "examples/pbr")
ELEVATION = 51 if RAPIDS else 25
angle = math.radians(ELEVATION)
SUN = np.array([-.8 * math.cos(angle), -.6 * math.cos(angle), math.sin(angle)])
SOLAR = np.array([11.0, 10.6, 10.2])
EYE_HEIGHT_KM = .2
EARTH = 6360.


def atmosphere():
    """Integrate optical depth in km on a spherical planet, independent of GPU tables."""
    def distance(h, mu):
        r = EARTH + h
        return np.sqrt((r * mu)**2 + (100 - h) * (2 * EARTH + 100 + h)) - r * mu

    def densities(h):
        return np.stack((np.exp(-h / 8), np.exp(-h / 1.2), np.maximum(0, 1 - abs(h - 25) / 15)), -1)

    extinction = np.array([[.005802, .013558, .0331], [.00888] * 3, [.000650, .001881, .000085]])

    def solar_depth(h, mu):
        ds = distance(h, mu) / 32
        radius = EARTH + h
        depth = 0
        for i in range(32):
            t = (i + .5) * ds
            depth += densities(np.sqrt(radius**2 + t * (2 * radius * mu + t)) - EARTH)
        return depth @ extinction * np.asarray(ds)[..., None]

    # The world texture is linear. The finite sun is a separate Cycles light.
    res = 512
    phi = (.5 - (np.arange(res) + .5) / res) * (2 * math.pi)
    theta = ((np.arange(res // 2) + .5) / (res // 2) - .5) * math.pi
    mu = np.maximum(0, np.sin(theta))[:, None]
    cos_angle = np.sqrt(1 - mu**2) * (np.cos(phi) * SUN[0] + np.sin(phi) * SUN[1]) + mu * SUN[2]
    rayleigh = 3 / (16 * math.pi) * (1 + cos_angle**2)
    g = .8
    mie = rayleigh * (2 * (1 - g**2) / ((2 + g**2) * (1 + g*g - 2*g*cos_angle)**1.5))
    radiance = 0
    optical = 0
    radius = EARTH + EYE_HEIGHT_KM
    path = distance(EYE_HEIGHT_KM, mu)
    # Tabulate the solar leg, then interpolate independently along each view ray.
    alt = np.linspace(0, 100, 401)[:, None]
    angles = np.linspace(.20, .90 if RAPIDS else .65, 281 if RAPIDS else 181)
    tab = solar_depth(alt, angles)
    for i in range(96):
        ds = path * ((i+1)**2 - i**2) / 96**2
        t = path * i**2 / 96**2 + ds / 2
        h = np.sqrt(radius**2 + t * (2 * radius * mu + t)) - EARTH
        local_mu = (radius * SUN[2] + t * cos_angle) / (EARTH + h)
        a = np.clip(h * 4, 0, 399.9999)
        b = np.clip((local_mu - .20) * 400, 0, len(angles)-1.0001)
        ia, ib = a.astype(int), b.astype(int)
        frac = (b - ib)[..., None]
        lower = tab[ia, ib] * (1 - frac) + tab[ia, ib+1] * frac
        upper = tab[ia+1, ib] * (1 - frac) + tab[ia+1, ib+1] * frac
        sun_path = lower + (upper - lower) * (a - ia)[..., None]
        rho = densities(h)
        step = rho @ extinction * ds[..., None]
        incoming = SOLAR * np.exp(-sun_path - optical - .5 * step)
        source = (rho[..., 0:1] * extinction[0] * rayleigh[..., None] +
                  rho[..., 1:2] * .007992 * mie[..., None])
        radiance += source * incoming * ds[..., None]
        optical += step
    # Continue the near-horizon atmosphere beyond the finite 64 m calibration plane.
    # Fade to the average reflected ground radiance over 3.4 degrees.
    f = np.clip(-np.sin(theta) / .06, 0, 1)
    f = (f*f*(3-2*f))[:, None, None]
    radiance += f * (np.array([.106, .056, .025]) - radiance)
    rgba = np.ones((*radiance.shape[:2], 4), dtype=np.float32)
    rgba[:, :, :3] = radiance
    env = bpy.data.images.new("Spectral bands", width=res, height=res // 2, float_buffer=True)
    env.colorspace_settings.name = "Non-Color"
    env.pixels.foreach_set(rgba.ravel())
    env.update()
    world = bpy.data.worlds.new("Atmosphere")
    scene.world = world
    if bpy.app.version < (5, 0, 0):
        world.use_nodes = True
    nodes = world.node_tree.nodes
    tex = nodes.new("ShaderNodeTexEnvironment")
    tex.image = env
    bg = nodes.get("Background")
    world.node_tree.links.new(tex.outputs["Color"], bg.inputs["Color"])
    direct = SOLAR * np.exp(-solar_depth(EYE_HEIGHT_KM, SUN[2]))
    bpy.ops.object.light_add(type="SUN")
    sun = bpy.context.object
    sun.rotation_euler = Vector(SUN).to_track_quat("Z", "Y").to_euler()
    sun.data.angle = math.radians(.533)
    sun.data.energy = float(max(direct))
    sun.data.color = direct / max(direct)
    return direct.tolist()


def principled(name, color, roughness, metallic=0.0):
    mat = bpy.data.materials.new(name)
    if bpy.app.version < (5, 0, 0):
        mat.use_nodes = True
    shader = mat.node_tree.nodes.get("Principled BSDF")
    shader.inputs["Base Color"].default_value = (*color, 1)
    shader.inputs["Roughness"].default_value = roughness
    shader.inputs["Metallic"].default_value = metallic
    return mat, shader


def earth():
    bpy.ops.mesh.primitive_plane_add(size=64)
    plane = bpy.context.object
    # glTF uses top-left UVs, Blender uses bottom-left. Orient +Y along increasing Blender V.
    uv = plane.data.uv_layers.active
    for loop in plane.data.loops:
        p = plane.data.vertices[loop.vertex_index].co
        uv.data[loop.index].uv = p.x / 2.17, p.y / 2.17
    mat, shader = principled("Ground", [1] * 3, .8)
    plane.data.materials.append(mat)
    links, nodes = mat.node_tree.links, mat.node_tree.nodes

    def tex(slot):
        t = nodes.new("ShaderNodeTexImage")
        t.image = bpy.data.images.load(str(SOURCE / f"textures/stony_dirt_path_{slot}_4k.jpg"))
        if slot != "diff":
            t.image.colorspace_settings.name = "Non-Color"
        return t.outputs["Color"]

    links.new(tex("diff"), shader.inputs["Base Color"])
    split = nodes.new("ShaderNodeSeparateColor")
    links.new(tex("arm"), split.inputs["Color"])
    links.new(split.outputs["Green"], shader.inputs["Roughness"])
    normal = nodes.new("ShaderNodeNormalMap")
    links.new(tex("nor_gl"), normal.inputs["Color"])
    links.new(normal.outputs["Normal"], shader.inputs["Normal"])


def place(cmd):
    prefab = cmd["prefab"]
    p = Vector(cmd["position_mm"]) * .001
    if prefab == "boulder_01":
        bpy.ops.import_scene.gltf(filepath=str(SOURCE / "boulder_01_4k.gltf"))
        obj = bpy.context.selected_objects[0]
        obj.location = p
        assert np.allclose(obj.dimensions, [1.27214, 1.83033, 1.00383], atol=.0001)
    elif prefab == "gray-card":
        bpy.ops.mesh.primitive_plane_add(size=.23, location=p, rotation=(math.pi / 2, 0, 0))
        obj = bpy.context.object
        obj.data.materials.append(principled(prefab, [.18] * 3, .85)[0])
    else:
        metal = prefab.startswith("metal-")
        color = [.955, .638, .538] if metal else [.62, .62, .62]
        rough = int(prefab.split("-")[1]) / 100
        bpy.ops.mesh.primitive_uv_sphere_add(segments=64, ring_count=32, radius=.094, location=p)
        obj = bpy.context.object
        bpy.ops.object.shade_smooth()
        obj.data.materials.append(principled(prefab, color, rough, float(metal))[0])
    obj.name = cmd["id"]


assert not Path("/dev/dri").exists() and not list(Path("/dev").glob("nvidia*"))
assert not os.getenv("DISPLAY") and not os.getenv("WAYLAND_DISPLAY")
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.render.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = SAMPLES
scene.cycles.use_adaptive_sampling = False
scene.cycles.use_denoising = False
scene.cycles.max_bounces = 8
scene.cycles.seed = 7
scene.view_settings.view_transform = "AgX"
scene.view_settings.look = "None"
scene.view_settings.exposure = 0
scene.render.dither_intensity = 0
scene.render.resolution_x = 960
scene.render.resolution_y = 540
scene.render.resolution_percentage = 100
scene.render.image_settings.color_mode = "RGB"
views = json.loads((FIXTURE / "views.json").read_text())["views"]
bpy.ops.object.camera_add()
camera = bpy.context.object
camera.data.sensor_fit = "VERTICAL"
camera.data.sensor_height = 24
scene.camera = camera
if RAPIDS:
    sys.path.insert(0, str(ROOT / "scripts"))
    from reference_rapids import river
    views = river(RAPIDS, principled)
else:
    for command in json.loads((FIXTURE / "scene.json").read_text())["commands"]:
        if command["op"] == "place":
            place(command)
    earth()
energy = atmosphere()
# The reverse pose sees the unlit side of the same thin card. Only the
# camera changes between the two independent path traces.
for index, suffix in ([(0, "")] if RAPIDS else [(0, ""), (2, "-rear")]):
    view = views[index]
    camera.location = Vector(view["eye_mm"]) * .001
    look = Vector(view["target_mm"]) * .001 - camera.location
    camera.rotation_euler = look.to_track_quat("-Z", "Y").to_euler()
    camera.data.lens = 12 / math.tan(math.radians(view["vertical_fov_deg"]) / 2)
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_depth = "8"
    scene.render.filepath = str(OUTPUT / f"cycles{suffix}.png")
    bpy.ops.render.render(write_still=True)
    scene.render.image_settings.file_format = "OPEN_EXR"
    scene.render.image_settings.color_depth = "32"
    bpy.data.images["Render Result"].save_render(str(OUTPUT / f"linear{suffix}.exr"), scene=scene)
(OUTPUT / "cycles.json").write_text(json.dumps({
    "blender": bpy.app.version_string, "engine": scene.render.engine, "device": scene.cycles.device,
    "samples": scene.cycles.samples, "bounces": scene.cycles.max_bounces, "seed": scene.cycles.seed,
    "view_transform": scene.view_settings.view_transform, "look": scene.view_settings.look,
    "camera": views[0], "rear_camera": views[2] if not RAPIDS else None, "sun_elevation_deg": ELEVATION,
    "to_sun": SUN.tolist(), "normal_irradiance": energy,
    "gpu_device_nodes": [], "objects": {o.name: {"location": list(o.location), "size": list(o.dimensions)}
                                        for o in scene.objects if o.type == "MESH"}
}, indent=2) + "\n")
