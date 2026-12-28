"""Rebuild the WIND-25 rock camera in Cycles from geometry and hydraulic fields only."""
import json
from pathlib import Path

import bpy
import numpy as np


def mesh(name, xyz, material, normals=None, uv=None, faces=None):
    data = bpy.data.meshes.new(name)
    if faces is None:
        faces = np.arange(len(xyz)).reshape(-1, 3)
    data.from_pydata(xyz.tolist(), [], faces.tolist())
    data.materials.append(material)
    if uv is not None:
        data.uv_layers.new().data.foreach_set("uv", uv.astype("f").ravel())
    if normals is not None:
        data.polygons.foreach_set("use_smooth", np.ones(len(faces), dtype=bool))
        data.normals_split_custom_set_from_vertices(normals.tolist())
    obj = bpy.data.objects.new(name, data)
    bpy.context.collection.objects.link(obj)
    return data


def river(folder, principled):
    report = json.loads((folder/"report.json").read_text())
    root = Path(".cache/pbr/imported")
    maps = Path(".cache/pbr/nature-source/textures")
    materials = {}

    def material(name):
        if name in materials:
            return materials[name]
        mat, shader = principled(name, [.18]*3, .7)
        nodes, links = mat.node_tree.nodes, mat.node_tree.links

        def texture(slot):
            t = nodes.new("ShaderNodeTexImage")
            t.image = bpy.data.images.load(str(maps/f"{name}_{slot}_4k.jpg"))
            if slot != "diff":
                t.image.colorspace_settings.name = "Non-Color"
            return t.outputs["Color"]

        links.new(texture("diff"), shader.inputs["Base Color"])
        split = nodes.new("ShaderNodeSeparateColor")
        links.new(texture("arm"), split.inputs["Color"])
        links.new(split.outputs["Green"], shader.inputs["Roughness"])
        normal = nodes.new("ShaderNodeNormalMap")
        links.new(texture("nor_gl"), normal.inputs["Color"])
        links.new(normal.outputs["Normal"], shader.inputs["Normal"])
        materials[name] = mat
        return mat

    for rock in report["river_rocks"]:
        name = rock["asset"]
        corners = np.fromfile(root/name/f"lod{rock['lod']}.mesh", "<f4").reshape(-1, 12)
        center = np.fromfile(root/name/"proxy.bin", "<f4", count=9)[6:]
        a = rock["yaw_rad"]
        rotation = np.array([[np.cos(a), np.sin(a), 0], [-np.sin(a), np.cos(a), 0], [0, 0, 1]])
        xyz = (corners[:, :3]-center) @ rotation * rock["scale"] + rock["center_m"]
        uv = corners[:, 6:8].copy()
        uv[:, 1] = 1-uv[:, 1]
        mesh(name, xyz, material(name), corners[:, 3:6] @ rotation, uv)

    terrain = np.fromfile(folder/"terrain.f32", "<f4").reshape(-1, 3, 6)
    bed = (terrain[:, :, 2].mean(1) < -.18) & (terrain[:, :, 5].mean(1) > .8)
    for mask, name, scale in [(bed, "ganges_river_pebbles", 1.24), (~bed, "mossy_rock", 3.64)]:
        corners = terrain[mask].reshape(-1, 6)
        xyz, n = corners[:, :3], corners[:, 3:]
        axis = np.argmax(abs(n), axis=1)
        uv = np.column_stack([xyz[np.arange(len(axis)), (axis+1) % 3],
                              xyz[np.arange(len(axis)), (axis+2) % 3]]) / scale
        mesh(name, xyz, material(name), n, uv)

    # Reconstruct the free surface at the captured tick. The reference uses
    # a dielectric interface and a diffuse foam mixture, no spray billboards.
    field = np.fromfile(folder/"shore.f32", "<f4").reshape(-1, 4)
    detail = np.fromfile(folder/"details.f32", "<f4").reshape(-1, 4)
    k = np.arange(238**2)
    xyz = np.column_stack([((k % 238)-118.5)*.04, ((k // 238)-118.5)*.04, field[:, 0]+field[:, 1]])
    cells = k[(k % 238 < 237) & (k // 238 < 237)]
    faces = (cells[:, None]+[0, 1, 239, 0, 239, 238]).reshape(-1, 3)
    faces = faces[(field[faces, 1].max(1) > .001) & (np.ptp(xyz[faces, 2], axis=1) < .25)]
    water, shader = principled("Water", [.55, .81, .87], .12)
    shader.inputs["IOR"].default_value = 1.333
    nodes, links = water.node_tree.nodes, water.node_tree.links
    foam = nodes.new("ShaderNodeAttribute")
    foam.attribute_name = "foam"
    invert = nodes.new("ShaderNodeMath")
    invert.operation = "SUBTRACT"
    invert.inputs[0].default_value = 1
    links.new(foam.outputs["Fac"], invert.inputs[1])
    links.new(invert.outputs[0], shader.inputs["Transmission Weight"])
    surface = mesh("Water", xyz, water, faces=faces)
    surface.attributes.new("foam", "FLOAT", "POINT").data.foreach_set("value", detail[:, 0].copy())
    pose = report["views"][1]["camera_pose"]
    return [dict(eye_mm=np.rint(np.array(pose["eye_m"])*1000).tolist(),
                 target_mm=np.rint(np.array(pose["target_m"])*1000).tolist(),
                 vertical_fov_deg=pose["vertical_fov_deg"])]
