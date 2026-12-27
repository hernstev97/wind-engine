"""Camera plans shared by the CPU capture and sheet builders."""

# Target, azimuth, elevation, height, width, distance, roll and lens shifts.
# The action lenses keep the entire animated silhouette inside the film
# gate. The single-frame studies move in on the fully assembled character.
CAMERAS = {
    "combat": ((0, -0.125, 0.486), 8, 7.1, 1.336, 1.62992, 3.55, 0, -0.02648, 0.02747),
    "flight": ((0, -0.16, 0.64), 10, -8, 1.46324, 1.82905, 2.71, 2.5, -0.01577, -0.00147),
    "terraforming": ((-0.21, -0.37, 0.455), -9, 3, 1.15433, 1.70841, 3.3, 0, -0.09037, -0.0231),
}
HERO = {
    "combat": (51, ((0, -0.125, 0.486), 9.68, 7.88, 1.11172, 1.3563, 4.31, 0.61, 0.05702, -0.00622)),
    "flight": (25, ((0, -0.16, 0.64), 10, -8, 1.34535, 1.68169, 3.7, 2.5, -0.0418, 0.0187)),
    "terraforming": (39, ((-0.21, -0.37, 0.455), -9, 3, 1.13018, 1.67267, 3.3, 0, -0.02645, -0.02266)),
}
ASSEMBLY = {
    1: "READY",
    17: "MATERIALIZE",
    24: "BOOT LOCK",
    32: "ARMOR",
    35: "DISCHARGE",
    36: "SHELL SWITCH",
    43: "REVEAL",
    51: "GUARD",
    56: "PULSE",
}
ANGLES = {20: -53, 37: 68, 74: 161}
