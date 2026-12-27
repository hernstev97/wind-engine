"""Combat assembly contract. Distances are local to the moving joint, in mm."""

# Mount, joint, local offset, appearance frame, latch frame. The first six
# plates still hang in the air as the helmet lights up. The delay between
# landings leads the eye upward, ending at the change of expression.
MOUNTS = {}
for side, sign in (("L", 1), ("R", -1)):
    for key, joint, x, y, z, birth, latch in (
        ("Boot", "Ankle", 1, -169, 8, 5, 23),
        ("Shin", "Knee", 0, -135, 16, 7, 25),
        ("Hub", "Ankle", -116, 0, 7, 6, 24),
        ("Spat", "Ankle", 150, 0, 9, 6, 24),
        ("Kneecap", "Knee", 8, -125, 61, 8, 26),
        ("Thigh", "Hip", 126, -64, -72, 9, 27),
        ("Breast", "Chest", 0, -122, 8, 11, 29),
        ("Wing", "Boom", 139, -65, 48, 12, 32),
        ("Crest", "Boom", 0, 0, 154, 13, 34),
    ):
        # Lead with the cannon side and let the shield follow. Register
        # the toe and the ankle together before committing the knee.
        stagger = 1 if key in ("Thigh", "Breast") else 2
        delay = stagger if side == "L" else 0
        MOUNTS[f"Armor.{key}.{side}"] = (
            f"{joint}.{side}" if joint != "Chest" else joint,
            (x * sign, y, z),
            birth + delay,
            latch + delay,
        )
MOUNTS.update(
    {
        "Armor.Plastron": ("Chest", (0, -170, -7), 12, 32),
        "Armor.Belt": ("Pelvis", (0, -117, 4), 10, 28),
        "Armor.Helmet": ("Head", (0, -96, 123), 15, 36),
        "Armor.Collar.L": ("Head", (47, -134, 43), 14, 33),
        "Armor.Collar.R": ("Head", (-47, -134, 43), 13, 32),
    }
)


# Two tool heads close independently after the sockets wrap the hands.
TOOL_MOUNTS = {
    "Optic": ("Emitter", (0, -114, 0), 29, 39),
    "Projector": ("Barrier", (0, -122, 0), 36, 46),
}


# A compact transit casing and the final armor ride the same hard stop.
# At full discharge the renderer exchanges the two shells in one sample.
SWAP = 36
SHELLS = {
    "helm_transit": (
        "helm_casque",
        "helm_peak",
        "helm_recess",
        "helm_catch",
        "helm_ridge",
        "helm_pin_0",
        "helm_pin_1",
    ),
    "guard_transit": (
        "guard_plate",
        "guard_inlay",
        "guard_bolt_0",
        "guard_bolt_1",
        "guard_vent",
        "guard_vane_0",
        "guard_vane_1",
        "guard_keel",
    ),
    "cuirass_transit": ("cuirass_facet", "cuirass_side", "cuirass_trim", "cuirass_bolt"),
    "knee_transit": ("knee_insert", "knee_return", "knee_spur"),
    "greave_transit": (
        "greave_apron",
        "greave_seal",
        "greave_mark",
        "greave_slit_0",
        "greave_slit_1",
        "greave_notch",
    ),
    "plastron_transit": (
        "plastron",
        "plastron_facet_1",
        "plastron_facet_-1",
        "plastron_pin_1",
        "plastron_pin_-1",
        "plastron_7",
        "plastron_0",
    ),
}


def shell_pairs():
    for travel, mounted in SHELLS.items():
        for suffix in ("",) if travel.startswith(("helm_", "plastron_")) else (".L", ".R"):
            yield travel + suffix, tuple(part + suffix for part in mounted)


def shell_forms():
    forms = {}
    for travel, mounted in shell_pairs():
        forms[travel] = "Transit"
        forms.update(dict.fromkeys(mounted, "Combat"))
    return forms


def switched_finish(name):
    fields = name.split(" / ")
    return fields[1] if len(fields) == 3 else None
