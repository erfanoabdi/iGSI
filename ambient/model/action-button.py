#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prints action-button.usda: the phone that Settings' Action Button page draws, put together from the
one in iOS's own Camera app framework. The page looks its parts up by name; an iPhone without the
button lacks the page's model, not that one. The button itself is drawn here: the page moves it along
+x of its own frame, where the other model has it at -x."""
import math

SOURCE = "./TonTpXiIYiwazjS.usdc"  # the first file of CameraUI.framework/BuddyDeviceModel-alt.usdz
ROOT = "/ipdSsJpfgciJzXX"
MATERIALS = ROOT + "/pxtKRhNGiMIVqLI"
PARTS = ROOT + "/sCpuaeonkNOdUOP/tmDNUxcWuACkjme/kbEJWdBSInzNvSM"
BUTTONS, BODY, GLASS = PARTS + "/quNWGOqgvkiOGsO", PARTS + "/QMqrlTISvvsodsn", PARTS + "/cdFOipFoWmpYudj"
SCREEN, FRONT = PARTS + "/sqBCdveJTBcWytA", PARTS + "/KLxozwQOVMLAoAS"
METAL = "ULVKgSyPRPDWQjm"
GLOW, BUTTON_GLOW = 0.22, 0.34  # as in sRGB

VOLUME = None  # the same metal, brighter by itself

# (the page's name or one of ours, the part there, its material)
MESHES = [
    ("GxnDRwXYWLmLHLg", BODY + "/otCasZfnASnYCux/WibOhsJLWNvdGVb", METAL),   # body
    ("YgbJVdiVqnfLxkd", BODY + "/otCasZfnASnYCux/SyIuqIlmQHEagpq", METAL),   # body, with the holes
    ("Antennas", BODY + "/otCasZfnASnYCux/AJFCBClHtOxDrNd", METAL),
    ("AntennasInner", BODY + "/otCasZfnASnYCux/GjpCivGAEGvAJxs", METAL),
    ("Back", BODY + "/gxOqeWWESVUtEed", "yBnYcnMhrkJplsv"),
    ("cizMJLBqFievSEE", BUTTONS + "/BgkSTfTZAfFlSpc", VOLUME),                # volume
    ("HsvnuuOFelsdpde", BUTTONS + "/CCBrWZtVpgFTbMW", VOLUME),                # volume
    ("Side", BUTTONS + "/pzPSrvAdqKwHDGe", VOLUME),
    ("CameraControl", BUTTONS + "/LjPGJowInHtRMHG/hpmuyXmLFTigqWS", METAL),
    ("CameraControlTop", BUTTONS + "/LjPGJowInHtRMHG/ylXooSBvvKNGLFi", "aGFItBslYYLyKBM"),
    ("CameraControlGlass", BUTTONS + "/LjPGJowInHtRMHG/EaUQchyGkQbnIlW", "xCPfGHACidBBnRc"),
    ("WsgnBpfqdWTTcEN", BUTTONS + "/lpgJlboPYPnnpOw", "nlqJgjsIliBvfDV"),    # behind the button
    ("Inside", PARTS + "/XgDTwNJmtvgzznE", "nlqJgjsIliBvfDV"),
    ("BackGlass", GLASS + "/QEfOkogfkjUAvlD", "HCRKIqkGDnvclgp"),
    ("BackLogo", GLASS + "/TUirrbfcBvNOugB/QPqyvUOZsZWaVQw", "cPwkUeErjlDmmfp"),
    ("qoBNQvAugFFloeW", SCREEN + "/eOcETaSWvCwLRQb", "OjFJaXyYczsxGSY"),     # screen
    ("Bezel", SCREEN + "/vlimNZKxBcZfMNy", "RPDywnTHFfjOHaH"),
    ("Island", SCREEN + "/dpAThZoShRnYojL", "RPDywnTHFfjOHaH"),
    ("Earpiece", SCREEN + "/WdrwBgNeEtLhkLP", "nlqJgjsIliBvfDV"),
    ("IslandCamera", FRONT + "/OBUiPlYAOzRojOq", "RPDywnTHFfjOHaH"),
    ("IslandSensors", FRONT + "/SpnPZidJuJQZfEv", "RPDywnTHFfjOHaH"),
    ("IslandPill", FRONT + "/iVpuQLUxsaJHeos", "RPDywnTHFfjOHaH"),
]

# The page's button is 3.58 from the middle of the phone, the other model's (page's own numbers) 3.795.
SCALE = 3.58 / 3.795
# The button of the other model: its middle along the phone, half its length and width, and how far
# out its base, its edge and its face are.
MIDDLE, LENGTH, WIDTH, BASE, EDGE, FACE = (SCALE * v for v in (4.4093, 0.3457, 0.1174, 3.6705, 3.754, 3.7754))
LEAN = 0.15  # of the button's walls: the page's coloured copy of it, 0.002 further out, must lie outside
STEPS = 32  # in each half circle of the outline


def outline(inset):
    """(along, across, normal along, normal across) around the button."""
    radius = WIDTH - inset
    points = []
    for end in (1, -1):
        for i in range(STEPS + 1):
            a = math.pi * i / STEPS + (0 if end == 1 else math.pi)
            along, across = math.sin(a), math.cos(a)
            points.append((end * (LENGTH - WIDTH) + radius * along, radius * across, along, across))
    return points


def mesh(name, rings, closed):
    """rings: (inset, x, the normal's share outwards). The page's frame: x out of the side, y up."""
    points, normals, uvs, counts, indices = [], [], [], [], []
    for inset, x, out in rings:
        flat = math.sqrt(1 - out * out)
        for along, across, na, nc in outline(inset):
            points.append((x, MIDDLE + along, across))
            normals.append((out, na * flat, nc * flat))
            uvs.append((0.5 + across / (2 * LENGTH), 0.5 + along / (2 * LENGTH)))
    n = 2 * (STEPS + 1)
    for r in range(len(rings) - 1):
        for i in range(n):
            j = (i + 1) % n
            counts.append(4)
            indices += [r * n + i, r * n + j, (r + 1) * n + j, (r + 1) * n + i]
    if closed:
        last = (len(rings) - 1) * n
        for i in range(1, n - 1):
            counts.append(3)
            indices += [last, last + i, last + i + 1]
    # Facing out: the first face's normal against the one given.
    a, b, c = (points[i] for i in indices[:3])
    u, v = [b[i] - a[i] for i in range(3)], [c[i] - a[i] for i in range(3)]
    face = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
    if sum(face[i] * normals[indices[0]][i] for i in range(3)) < 0:
        at = 0
        for count in counts:
            indices[at:at + count] = reversed(indices[at:at + count])
            at += count
    tuples = lambda values: ", ".join("(" + ", ".join(f"{x:.5g}" for x in v) + ")" for v in values)
    return f"""
    def Mesh "{name}" (prepend apiSchemas = ["MaterialBindingAPI"])
    {{
        uniform bool doubleSided = 1
        uniform token subdivisionScheme = "none"
        rel material:binding = </Phone/ButtonMetal>
        int[] faceVertexCounts = {counts}
        int[] faceVertexIndices = {indices}
        point3f[] points = [{tuples(points)}]
        normal3f[] normals = [{tuples(normals)}] (interpolation = "vertex")
        texCoord2f[] primvars:st = [{tuples(uvs)}] (interpolation = "vertex")
    }}
"""


print(f"""#usda 1.0
(
    doc = "SPDX-License-Identifier: GPL-3.0-or-later. Made by action-button.py."
    defaultPrim = "Phone"
    metersPerUnit = 0.01
    upAxis = "Y"
)

def Xform "Phone"
{{
    def Scope "Materials" (prepend references = @{SOURCE}@<{MATERIALS}>)
    {{
        # Lit by the page's surroundings alone, the metal is black where those are missing, as on a
        # Mali G615 (probably SceneKit's compute_specularPreIntegratedDFG_diffuseHammon). So it
        # shines a little by itself.
        over "{METAL}"
        {{
            over "OtfMDWOpvwbYomh"
            {{
                color3f inputs:emissiveColor = ({GLOW}, {GLOW}, {GLOW})
            }}
        }}
    }}

    def Material "VolumeMetal" (prepend references = @{SOURCE}@<{MATERIALS}/{METAL}>)
    {{
        over "OtfMDWOpvwbYomh"
        {{
            color3f inputs:emissiveColor = ({BUTTON_GLOW}, {BUTTON_GLOW}, {BUTTON_GLOW})
        }}
    }}

    def Material "ButtonMetal"
    {{
        token outputs:surface.connect = </Phone/ButtonMetal/Surface.outputs:surface>

        def Shader "Surface"
        {{
            uniform token info:id = "UsdPreviewSurface"
            color3f inputs:diffuseColor = (0.5, 0.5, 0.5)
            color3f inputs:emissiveColor = ({BUTTON_GLOW}, {BUTTON_GLOW}, {BUTTON_GLOW})
            float inputs:metallic = 1
            float inputs:roughness = 0.25
            token outputs:surface
        }}
    }}
""", end="")
fillet = FACE - EDGE
start = math.atan(LEAN)
rings = [(fillet * (1 - math.cos(a)), EDGE + fillet * math.sin(a), math.sin(a))
         for a in (start + (math.pi / 2 - start) * i / 6 for i in range(7))]
inset, x, out = rings[0]
print(mesh("pSGcebnmcFtsOOG", rings, True), end="")
print(mesh("KxLxpHjhdScjmXV", [(inset - LEAN * (x - BASE), BASE, out), (inset, x, out)], False), end="")
s = f"{SCALE:.6f}"
print(f"""
    def Xform "Parts"
    {{
        matrix4d xformOp:transform = ((-{s}, 0, 0, 0), (0, 0, -{s}, 0), (0, -{s}, 0, 0), (0, 0, 0, 1))
        uniform token[] xformOpOrder = ["xformOp:transform"]
""", end="")
for name, part, material in MESHES:
    material = "VolumeMetal" if material is VOLUME else "Materials/" + material
    print(f"""
        def Mesh "{name}" (
            prepend apiSchemas = ["MaterialBindingAPI"]
            prepend references = @{SOURCE}@<{part}>
        )
        {{
            rel material:binding = </Phone/{material}>
        }}
""", end="")
print("    }\n}")
