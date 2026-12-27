"""Regression cases for the equipped rig, including a subframe soil collision."""

import json
import unittest

import numpy as np
from unit07_intervals import PartMotion, certify_motion
from verify_unit07 import DEFAULT, SPEC, pivots
from verify_unit07_modes import CLODS, DIRECTORY, MODES, ModeGLB, verify_modes


def read(mode):
    asset = ModeGLB(DIRECTORY / f"unit-07-{mode}.glb")
    asset.read_motion(mode)
    return asset


class ModeTests(unittest.TestCase):
    def setUp(self):
        self.base = json.loads(DEFAULT.with_suffix(".manifest.json").read_text())
        self.joints = pivots(json.loads(SPEC.read_text()))

    def test_delivery(self):
        result = verify_modes(DIRECTORY)
        self.assertEqual(set(result), set(MODES))
        self.assertGreater(result["terraforming"]["continuous_clod_gap_mm"], 0)

    def test_locked_boom(self):
        asset = read("combat")
        asset.rotation["Boom.R"] = asset.rotation["Head"]
        with self.assertRaisesRegex(ValueError, "locked Z"):
            asset.rig("combat", self.base, self.joints)

    def test_mirrored_hinge(self):
        asset = read("flight")
        asset.rotation["JawInner.L"] = asset.rotation["JawInner.R"]
        with self.assertRaisesRegex(ValueError, "jaw angle"):
            asset.rig("flight", self.base, self.joints)

    def test_missing_jet(self):
        asset = read("flight")
        asset.offset["jet.R"] += [100, 0, 0]
        with self.assertRaisesRegex(ValueError, "nozzle alignment"):
            asset.equipment("flight")

    def test_unbalanced_hover(self):
        asset = read("flight")
        # Turn the palm and every attached exhaust layer together so the
        # axis test sees drift while the nozzle itself stays well aligned.
        angle = -0.008
        c, s = np.cos(angle), np.sin(angle)
        tilt = np.array([[c, 0, s, 0], [0, 1, 0, 0], [-s, 0, c, 0], [0, 0, 0, 1]])
        for key in ["Palm.R", *(p for p in asset.points if asset.parent[p] == "Palm.R")]:
            asset.world[key] = tilt @ asset.world[key]
        with self.assertRaisesRegex(ValueError, "unbalanced hover"):
            asset.equipment("flight")

    def test_wide_but_inactive_nozzle(self):
        asset = read("flight")
        asset.slots["bell.L"].discard("Ion core")
        with self.assertRaisesRegex(ValueError, "inactive flight bell"):
            asset.equipment("flight")

    def test_untracked_braking_force(self):
        asset = read("flight")
        asset.translation["Root"][25, 1] += 3
        with self.assertRaisesRegex(ValueError, "thrust disagrees"):
            asset.equipment("flight")

    def test_foot_drag(self):
        asset = read("combat")
        asset.world["sole_fore.R"][58, 0, 3] += 0.11
        with self.assertRaisesRegex(ValueError, "sliding sole"):
            asset.bounds("combat")

    def test_closed_stance(self):
        asset = read("combat")
        for k in asset.points:
            if k.endswith(".L") and k.startswith(("toe_", "sole_", "heel_", "instep.", "spat_", "hub_")):
                asset.world[k][:, 0, 3] -= 80
        with self.assertRaisesRegex(ValueError, "narrow or uneven guard"):
            asset.guard_shape()

    def test_blunt_shield(self):
        asset = read("combat")
        p = asset.points["shield"]
        p[p[:, 2] < p[:, 2].min() + 1, 0] *= 4
        with self.assertRaisesRegex(ValueError, "blunt shield tip"):
            asset.guard_shape()

    def test_lost_mantle(self):
        asset = read("combat")
        del asset.parent["mantle_bearing_1"]
        with self.assertRaisesRegex(ValueError, "incomplete breast"):
            asset.equipment("combat")

    def test_short_inner_shoulder_guard(self):
        asset = read("combat")
        asset.points["crest_spar.R"][:, 2] *= 0.6
        with self.assertRaisesRegex(ValueError, "short inner shoulder guard"):
            asset.equipment("combat")

    def test_missing_helmet_stripe(self):
        asset = read("combat")
        asset.slots["helm_band_-1"].discard("Helmet / Safety orange")
        with self.assertRaisesRegex(ValueError, "incomplete helmet stripe"):
            asset.equipment("combat")

    def test_dark_lattice(self):
        asset = read("combat")
        asset.pointers["Field / Hex light", "emissiveStrength"][:] = 0
        with self.assertRaisesRegex(ValueError, "unlit lattice"):
            asset.equipment("combat")

    def test_fused_slots(self):
        asset = read("combat")
        asset.world["charge_1"] = asset.world["charge_0"].copy()
        with self.assertRaisesRegex(ValueError, "charge spacing"):
            asset.equipment("combat")

    def test_incomplete_helmet(self):
        asset = read("combat")
        del asset.parent["helm_casque"]
        with self.assertRaisesRegex(ValueError, "missing shell"):
            asset.armor()

    def test_spawn_in_place(self):
        asset = read("combat")
        asset.translation["Armor.Thigh.R"][:15] = 0
        with self.assertRaisesRegex(ValueError, "launch offset"):
            asset.armor()

    def test_floating_after_latch(self):
        asset = read("combat")
        asset.translation["Armor.Wing.L"][66, 0] += 1.4
        with self.assertRaisesRegex(ValueError, "latch or rebound"):
            asset.armor()

    def test_launch_without_blue_effect(self):
        asset = read("combat")
        asset.pointers["Crest.L / Safety orange", "emissiveFactor"][:] = 0
        with self.assertRaisesRegex(ValueError, "blue flash"):
            asset.armor()

    def test_armor_opaque_from_start(self):
        asset = read("combat")
        asset.pointers["Helmet / Transit / Ivory edge", "baseColorFactor"][:, 3] = 1
        with self.assertRaisesRegex(ValueError, "materialization"):
            asset.armor()

    def test_visor_stays_dark_during_discharge(self):
        asset = read("combat")
        asset.pointers["Visor", "emissiveFactor"][34] = 0
        with self.assertRaisesRegex(ValueError, "Visor: missing full-body blue flash"):
            asset.blue_switch()

    def test_color_does_not_recover(self):
        asset = read("combat")
        tint = asset.pointers["Safety orange", "baseColorFactor"]
        tint[42:, :3] = tint[35, :3]
        with self.assertRaisesRegex(ValueError, "wrong finish after switch"):
            asset.blue_switch()

    def test_underplates_stay_white(self):
        asset = read("combat")
        tint = asset.pointers["Liner Porcelain", "baseColorFactor"]
        tint[42:, :3] = tint[0, :3]
        with self.assertRaisesRegex(ValueError, "wrong finish after switch"):
            asset.blue_switch()

    def test_discharge_starts_abruptly(self):
        asset = read("combat")
        asset.pointers["Graphite", "emissiveFactor"][30:34] = 0
        with self.assertRaisesRegex(ValueError, "abrupt or missing discharge"):
            asset.blue_switch()

    def test_material_spill(self):
        asset = read("combat")
        asset.pointers["Porcelain", "baseColorFactor"][69, 0] = 0.1
        with self.assertRaisesRegex(ValueError, "blue spill"):
            asset.blue_switch()

    def test_shell_overlap(self):
        asset = read("combat")
        asset.pointers["Helmet / Transit / Ivory edge", "baseColorFactor"][35, 3] = 1
        with self.assertRaisesRegex(ValueError, "old shell overlaps"):
            asset.armor()

    def test_double_serial_before_switch(self):
        asset = read("combat")
        asset.pointers["Plastron / Combat / Inlay", "baseColorFactor"][16:24, 3] = 1
        with self.assertRaisesRegex(ValueError, "combat shell timing"):
            asset.armor()

    def test_missing_combat_wing(self):
        asset = read("combat")
        asset.pointers["Wing.R / Combat / Porcelain", "baseColorFactor"][35:, 3] = 0
        with self.assertRaisesRegex(ValueError, "combat shell timing"):
            asset.armor()

    def test_split_mount(self):
        asset = read("combat")
        asset.parent["guard_inlay.L"] = "Armor.Wing.R"
        with self.assertRaisesRegex(ValueError, "mismatched mounting rail"):
            asset.blue_switch()

    def test_missing_shell_tag(self):
        asset = read("combat")
        del asset.nodes["greave_apron.L"]["extras"]["shell"]
        with self.assertRaisesRegex(ValueError, "missing or unexpected combat shell"):
            asset.blue_switch()

    def test_interpolated_swap(self):
        asset = ModeGLB(DIRECTORY / "unit-07-combat.glb")
        clip = asset.doc["animations"][0]
        for channel in clip["channels"]:
            sampler = clip["samplers"][channel["sampler"]]
            if sampler["interpolation"] == "STEP":
                sampler["interpolation"] = "LINEAR"
                break
        with self.assertRaisesRegex(ValueError, "wrong material interpolation"):
            asset.read_motion("combat")

    def test_tools_spawn_on_hands(self):
        for name in ("Optic", "Projector"):
            with self.subTest(name):
                asset = read("combat")
                asset.translation[name][:] = 0
                with self.assertRaisesRegex(ValueError, "launch offset"):
                    asset.armor()

    def test_missing_collar(self):
        asset = read("combat")
        asset.points["collar_ridge_-1"][:, 2] *= 0.4
        with self.assertRaisesRegex(ValueError, "short collar ridge"):
            asset.equipment("combat")

    def test_eyes_frozen(self):
        asset = read("flight")
        asset.pointers["Iris tips", "baseColorFactor"][:, 3] = 1
        with self.assertRaisesRegex(ValueError, "missing blink"):
            asset.optics("flight")

    def test_combat_eyes_stay_round(self):
        asset = read("combat")
        asset.pointers["Cyan", "baseColorFactor"][:, 3] = 1
        with self.assertRaisesRegex(ValueError, "alert slit"):
            asset.optics("combat")

    def test_missing_pulse(self):
        asset = read("combat")
        asset.pointers["Emitter / Arc white", "emissiveStrength"][55] = 2
        with self.assertRaisesRegex(ValueError, "emitter flash timing"):
            asset.armor()

    def test_dust_lingers(self):
        asset = read("terraforming")
        asset.pointers["Fines 00", "baseColorFactor"][-1, 3] = 0.1
        with self.assertRaisesRegex(ValueError, "dust timing"):
            asset.equipment("terraforming")

    def test_deposit_inherits_recovery(self):
        asset = read("terraforming")
        asset.world["Deposit"][46:] = asset.world["Applicator"][46:]
        with self.assertRaisesRegex(ValueError, "moving deposit"):
            asset.equipment("terraforming")

    def test_hover_height(self):
        asset = read("flight")
        asset.world["Root"][23, 2, 3] += 9
        with self.assertRaisesRegex(ValueError, "hover cycle"):
            asset.bounds("flight")

    def test_heel_lifts_during_recoil(self):
        asset = read("combat")
        asset.world["sole_heel.L"][27, 2, 3] += 2
        with self.assertRaisesRegex(ValueError, "planted sole"):
            asset.bounds("combat")

    def test_tool_slips_from_other_hand(self):
        asset = read("terraforming")
        asset.world["applicator_front_grip"][35, 0, 3] += 2
        with self.assertRaisesRegex(ValueError, "off-center grip"):
            asset.grips("terraforming")

    def test_guard_loses_transparency(self):
        asset = read("combat")
        shield = next(m for m in asset.doc["materials"] if m["name"] == "Field / Hex field")
        shield["alphaMode"] = "OPAQUE"
        with self.assertRaisesRegex(ValueError, "alpha map"):
            asset.equipment("combat")

    def test_guard_loses_curvature(self):
        asset = read("combat")
        asset.points["shield"][:, 1] = 0
        with self.assertRaisesRegex(ValueError, "flat shield"):
            asset.equipment("combat")

    def test_guard_stance(self):
        asset = read("combat")
        asset.world["Ankle.R"][:, 1, 3] = asset.world["Ankle.L"][:, 1, 3]
        with self.assertRaisesRegex(ValueError, "foot stagger"):
            asset.equipment("combat")

    def test_socket_loses_sidewall(self):
        asset = read("combat")
        del asset.parent["emitter_skirt_1"]
        with self.assertRaisesRegex(ValueError, "incomplete hand socket"):
            asset.equipment("combat")

    def test_feed_marker_intrudes_into_bore(self):
        asset = read("terraforming")
        # Narrow the opening without touching any animation channels.
        asset.world["feed_arc_4"][:, :3, 3] = asset.world["Rotor"][:, :3, 3]
        with self.assertRaisesRegex(ValueError, "blocked feed bore"):
            asset.equipment("terraforming")

    def test_load_must_decrease_during_burst(self):
        asset = read("terraforming")
        asset.translation["Supply"][35, 2] = 0
        with self.assertRaisesRegex(ValueError, "hopper level"):
            asset.equipment("terraforming")

    def test_level_barrel(self):
        asset = read("terraforming")
        asset.world["Applicator"][:, 2, 0] = 0
        with self.assertRaisesRegex(ValueError, "applicator inclination"):
            asset.equipment("terraforming")

    def test_floating_stack(self):
        asset = read("terraforming")
        # The top grain still comes to rest and follows the original free
        # flight. Raise its entire stationary tail off the supporting grain.
        grain = max(CLODS, key=lambda k: asset.world[k][-1, 2, 3])
        steps = np.linalg.norm(np.diff(asset.translation[grain], axis=0), axis=1)
        landing = np.flatnonzero(steps > 0.001)[-1] + 1
        asset.world[grain][landing:, 2, 3] += 9
        with self.assertRaisesRegex(ValueError, "without ground contact"):
            asset.soil()

    def test_clod_levitates(self):
        asset = read("terraforming")
        asset.world["clod_01"][-1, 2, 3] += 10
        with self.assertRaisesRegex(ValueError, "ground contact"):
            asset.soil()

    def test_clod_acceleration(self):
        asset = read("terraforming")
        asset.world["clod_00"][28, 0, 3] += 1
        with self.assertRaisesRegex(ValueError, "gravity"):
            asset.soil()

    def test_clod_crosses_turning_feed_between_frames(self):
        # A fast grain can pass the entire rotor in one sample. Steer it through
        # one of the turning teeth while both recorded frames still have a gap.
        asset = read("terraforming")
        grain, tooth = "clod_37", "feed_arc_6"
        asset.points = {k: asset.points[k] for k in (grain, tooth)}
        rotor = PartMotion(asset, asset.rotation, "Applicator", tooth)
        center = rotor.vertices[33:35].mean(axis=(0, 1))
        path = np.tile(center, (96, 1))
        path[:34, 0] += 44
        path[34:, 0] -= 44
        shifts = {grain: path}
        clod = PartMotion(asset, asset.rotation, "Deposit", grain, shifts)
        separation = np.maximum(rotor.box[0] - clod.box[1], clod.box[0] - rotor.box[1])
        self.assertTrue(np.all(separation[:, 0] > 0))
        with self.assertRaisesRegex(ValueError, "no interval separation after frame 34"):
            certify_motion(asset, asset.rotation, [], translations=shifts)

    def test_same_parent_crossing(self):
        # Exchange two real particles in the first interval. Both samples have a gap.
        asset = read("terraforming")
        names = ["clod_00", "clod_01"]
        asset.points = {k: asset.points[k] for k in names}
        a, b = [asset.offset[k] for k in names]
        paths = {names[0]: np.tile(b, (96, 1)), names[1]: np.tile(a, (96, 1))}
        paths[names[0]][0], paths[names[1]][0] = a, b
        p, q = [PartMotion(asset, {}, "Deposit", k, paths) for k in names]
        gap = np.maximum(p.box[0] - q.box[1], q.box[0] - p.box[1])
        self.assertTrue(np.all(gap.max(axis=1) > 0))
        with self.assertRaisesRegex(ValueError, "no interval separation after frame 1"):
            certify_motion(asset, {}, [], translations=paths)


if __name__ == "__main__":
    unittest.main()
