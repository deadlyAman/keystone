"""Models the Keystone faceplate + settings drawer in Blender and path traces them (Cycles).

blender -b -P render.py -- <outdir> [--preview] [--only main|drawer] [--skip-frames] [--buttons-only]
Writes linear float crops; post.py adds bloom + tone map.
"""
import bpy, bmesh, sys, os, math, time
import numpy as np
from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from layout import *

argv = sys.argv[sys.argv.index("--") + 1:]
OUT = argv[0]
PREVIEW = "--preview" in argv
ONLY = argv[argv.index("--only") + 1] if "--only" in argv else None
SKIP_FRAMES = "--skip-frames" in argv
BUTTONS_ONLY = "--buttons-only" in argv    # main background + button states, knob frames kept
STYLE = "mix"       # blue ring on the big knobs, silver on the small ones
os.makedirs(OUT, exist_ok=True)

FONT = None
MARGIN = 40  # extra logical-render px around crops, for bloom in post


def P(px, py, H_, z=0.0):
    return Vector((px / 100.0, (H_ - py) / 100.0, z))


# ---------------------------------------------------------------- materials
def mat(name, base=(0.5, 0.5, 0.5), metal=0.0, rough=0.5, emit=None, strength=0.0,
        coat=0.0, aniso=0.0, spec=0.5):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*base, 1)
    b.inputs["Metallic"].default_value = metal
    b.inputs["Roughness"].default_value = rough
    b.inputs["Specular IOR Level"].default_value = spec
    b.inputs["Coat Weight"].default_value = coat
    b.inputs["Coat Roughness"].default_value = 0.06
    if emit:
        b.inputs["Emission Color"].default_value = (*emit, 1)
        b.inputs["Emission Strength"].default_value = strength
    if aniso:
        b.inputs["Anisotropic"].default_value = aniso
        t = m.node_tree.nodes.new("ShaderNodeTangent")
        t.direction_type = "RADIAL"
        t.axis = "Z"
        m.node_tree.links.new(t.outputs["Tangent"], b.inputs["Tangent"])
    return m


def add_grain(m, scale, bump, rough_lo=None, rough_hi=None, rings=False):
    nt = m.node_tree
    b = nt.nodes["Principled BSDF"]
    tc = nt.nodes.new("ShaderNodeTexCoord")
    noise = nt.nodes.new("ShaderNodeTexNoise")
    noise.inputs["Scale"].default_value = scale
    noise.inputs["Detail"].default_value = 3.0
    if rings:  # spun-metal: noise driven by radius only
        ln = nt.nodes.new("ShaderNodeVectorMath"); ln.operation = "LENGTH"
        mul = nt.nodes.new("ShaderNodeVectorMath"); mul.operation = "MULTIPLY"
        mul.inputs[1].default_value = (1, 1, 0)
        comb = nt.nodes.new("ShaderNodeCombineXYZ")
        nt.links.new(tc.outputs["Object"], mul.inputs[0])
        nt.links.new(mul.outputs[0], ln.inputs[0])
        nt.links.new(ln.outputs["Value"], comb.inputs["X"])
        nt.links.new(comb.outputs[0], noise.inputs["Vector"])
    else:
        nt.links.new(tc.outputs["Object"], noise.inputs["Vector"])
    bp = nt.nodes.new("ShaderNodeBump")
    bp.inputs["Strength"].default_value = bump
    bp.inputs["Distance"].default_value = 0.01
    nt.links.new(noise.outputs["Fac"], bp.inputs["Height"])
    nt.links.new(bp.outputs["Normal"], b.inputs["Normal"])
    if rough_lo is not None:
        mr = nt.nodes.new("ShaderNodeMapRange")
        mr.inputs["From Min"].default_value = 0.3
        mr.inputs["From Max"].default_value = 0.7
        mr.inputs["To Min"].default_value = rough_lo
        mr.inputs["To Max"].default_value = rough_hi
        nt.links.new(noise.outputs["Fac"], mr.inputs["Value"])
        nt.links.new(mr.outputs[0], b.inputs["Roughness"])


M = {}


def make_materials():
    M["panel"] = mat("panel", (0.0065, 0.0068, 0.0078), metal=0.55, rough=0.42, spec=0.35)
    add_grain(M["panel"], 38.0, 0.22, 0.36, 0.5)
    M["cheek"] = mat("cheek", (0.014, 0.015, 0.017), metal=1.0, rough=0.3)
    add_grain(M["cheek"], 60.0, 0.15)
    M["chrome"] = mat("chrome", (0.55, 0.57, 0.6), metal=1.0, rough=0.16)
    M["darkchrome"] = mat("darkchrome", (0.09, 0.095, 0.11), metal=1.0, rough=0.2)
    M["knobside"] = mat("knobside", (0.22, 0.23, 0.25), metal=1.0, rough=0.26)
    M["knobtop"] = mat("knobtop", (0.34, 0.35, 0.38), metal=1.0, rough=0.3, aniso=0.75)
    add_grain(M["knobtop"], 90.0, 0.12, 0.22, 0.38, rings=True)
    if STYLE != "classic":
        for key, col in (("knobside", (0.035, 0.038, 0.045)), ("knobtop", (0.052, 0.056, 0.066))):
            M[key].node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (*col, 1)
        M["ringsilver"] = mat("ringsilver", (0.75, 0.78, 0.82), metal=1.0, rough=0.22,
                              emit=(0.7, 0.78, 0.9), strength=0.35)
        M["ringblue"] = mat("ringblue", (0.02, 0.1, 0.4), rough=0.3, emit=(0.015, 0.25, 1.0), strength=4.0)
    M["skirt"] = mat("skirt", (0.012, 0.012, 0.014), metal=0.8, rough=0.25)
    M["glass"] = mat("glass", (0.0018, 0.0022, 0.0032), rough=0.07, spec=0.18, coat=0.15)
    M["lcd"] = mat("lcd", (0.001, 0.0016, 0.003), rough=0.1, spec=0.2)
    M["off"] = mat("notch_off", (0.014, 0.022, 0.045), metal=0.5, rough=0.28, coat=0.25, spec=0.3)
    M["blue"] = mat("notch_blue", (0.02, 0.12, 0.5), rough=0.3, emit=(0.015, 0.22, 1.0), strength=7.5)
    M["red"] = mat("notch_red", (0.4, 0.02, 0.02), rough=0.3, emit=(1.0, 0.012, 0.012), strength=8.0)
    M["orange"] = mat("led_orange", (0.45, 0.14, 0.01), rough=0.3, emit=(1.0, 0.23, 0.004), strength=8.0)
    M["green"] = mat("led_green", (0.01, 0.3, 0.1), rough=0.3, emit=(0.01, 1.0, 0.22), strength=5.5)
    M["violet"] = mat("led_violet", (0.12, 0.03, 0.4), rough=0.3, emit=(0.28, 0.07, 1.0), strength=8.5)
    M["bluedim"] = mat("blue_trim", (0.01, 0.05, 0.2), rough=0.3, emit=(0.015, 0.2, 1.0), strength=1.8)
    M["ink"] = mat("ink", (0.42, 0.45, 0.5), metal=0.3, rough=0.4, emit=(0.6, 0.66, 0.75), strength=0.06)
    M["inkdim"] = mat("inkdim", (0.17, 0.19, 0.23), metal=0.3, rough=0.4, emit=(0.5, 0.6, 0.8), strength=0.025)
    M["logo"] = mat("logo", (0.8, 0.83, 0.88), metal=1.0, rough=0.32, emit=(0.55, 0.66, 0.85), strength=0.42)
    M["btn"] = mat("btn", (0.03, 0.032, 0.037), metal=0.9, rough=0.3)
    add_grain(M["btn"], 120.0, 0.08)


# ---------------------------------------------------------------- geometry
def link(o):
    bpy.context.scene.collection.objects.link(o)
    return o


def mesh_obj(name, bm, material, smooth=False):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    me.materials.append(material)
    if smooth:
        for p in me.polygons:
            p.use_smooth = True
        me.set_sharp_from_angle(angle=math.radians(38))
    return link(bpy.data.objects.new(name, me))


def bevel(o, width, seg=3):
    md = o.modifiers.new("bev", "BEVEL")
    md.width = width
    md.segments = seg
    md.limit_method = "ANGLE"
    md.angle_limit = math.radians(40)
    md.harden_normals = False
    return o


def rrect_pts(w, h, r, n=8):
    r = min(r, w / 2 - 1e-4, h / 2 - 1e-4)
    pts = []
    for cx, cy, a0 in ((w/2 - r, h/2 - r, 0), (-w/2 + r, h/2 - r, 90),
                       (-w/2 + r, -h/2 + r, 180), (w/2 - r, -h/2 + r, 270)):
        for i in range(n + 1):
            a = math.radians(a0 + 90 * i / n)
            pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts


def prism(name, pts, z0, z1, material, bev=0.0):
    bm = bmesh.new()
    lo = [bm.verts.new((x, y, z0)) for x, y in pts]
    hi = [bm.verts.new((x, y, z1)) for x, y in pts]
    n = len(pts)
    bm.faces.new(hi)
    bm.faces.new(lo[::-1])
    for i in range(n):
        bm.faces.new((lo[i], lo[(i+1) % n], hi[(i+1) % n], hi[i]))
    o = mesh_obj(name, bm, material, smooth=True)
    if bev:
        bevel(o, bev)
    return o


def box(name, cx, cy, w, h, z0, z1, r, material, H_, bev=0.0):
    o = prism(name, rrect_pts(w/100, h/100, r/100), z0, z1, material, bev)
    o.location = P(cx, cy, H_)
    return o


def frame(name, cx, cy, w, h, t, z0, z1, r, material, H_, bev=0.012):
    """Rounded rectangular ring (bezel); w/h are the inner opening."""
    inner = rrect_pts(w/100, h/100, r/100)
    outer = rrect_pts((w + 2*t)/100, (h + 2*t)/100, (r + t)/100)
    bm = bmesh.new()
    n = len(inner)
    vs = [[bm.verts.new((x, y, z)) for x, y in pts] for pts, z in
          ((inner, z0), (inner, z1), (outer, z1), (outer, z0))]
    for k in range(4):
        a, b = vs[k], vs[(k+1) % 4]
        for i in range(n):
            bm.faces.new((a[i], a[(i+1) % n], b[(i+1) % n], b[i]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    o = mesh_obj(name, bm, material, smooth=True)
    bevel(o, bev)
    o.location = P(cx, cy, H_)
    return o


def revolve(name, profile, material, seg=128, ribs=0, rib_depth=0.0, rib_range=None):
    """Surface of revolution from [(r, z)], optional knurl ribs on a z range."""
    bm = bmesh.new()
    rings = []
    for r, z in profile:
        ring = []
        for i in range(seg):
            a = 2 * math.pi * i / seg
            rr = r
            if ribs and rib_range and rib_range[0] <= z <= rib_range[1]:
                rr = r * (1 - rib_depth * (0.5 - 0.5 * math.cos(a * ribs)) ** 3)
            ring.append(bm.verts.new((rr * math.cos(a), rr * math.sin(a), z)))
        rings.append(ring)
    for a, b in zip(rings, rings[1:]):
        for i in range(seg):
            bm.faces.new((a[i], a[(i+1) % seg], b[(i+1) % seg], b[i]))
    bm.faces.new(rings[-1])
    bm.faces.new(rings[0][::-1])
    return mesh_obj(name, bm, material, smooth=True)


def text(body, px, py, size, material, H_, z=0.004, align="CENTER", spacing=1.08, extrude=0.003):
    cu = bpy.data.curves.new("t", "FONT")
    cu.body = body
    cu.font = FONT
    cu.size = size / 100
    cu.align_x = align
    cu.align_y = "CENTER"
    cu.space_character = spacing
    cu.extrude = extrude
    cu.materials.append(material)
    o = link(bpy.data.objects.new("t", cu))
    o.location = P(px, py, H_, z)
    return o


def screw(px, py, H_):
    loc = P(px, py, H_)
    w = revolve("washer", [(0.085, 0.0), (0.085, 0.012), (0.07, 0.02)], M["darkchrome"], 48)
    w.location = loc
    h = revolve("screw", [(0.06, 0.018), (0.058, 0.04), (0.048, 0.052), (0.02, 0.055)], M["chrome"], 48)
    h.location = loc
    cut = prism("hex", [(0.026*math.cos(i*math.pi/3), 0.026*math.sin(i*math.pi/3)) for i in range(6)],
                0.052, 0.058, M["skirt"])
    cut.location = loc
    cut.rotation_euler.z = (px * 7 + py) % 60 * math.pi / 180


# ---------------------------------------------------------------- controls
KNOB = {}


def knob(name, H_):
    cx, cy, kind, notches, frames, _ = KNOBS[name]
    g = GEOM[kind]
    big, small = kind == "big", kind == "small"
    R = g["cap"] / 100
    ring = g["ring"] / 100
    hgt = dict(big=0.36, small=0.22)[kind]
    loc = P(cx, cy, H_)
    line = None
    style = "ring" if small else "glow"

    base = revolve("base", [(R*1.2, 0.0), (R*1.19, 0.025), (R*1.14, 0.04), (R*1.07, 0.045)], M["darkchrome"])
    base.location = loc
    trim = revolve("trim", [(R*1.105, 0.04), (R*1.09, 0.052), (R*1.075, 0.04)], M["chrome"])
    trim.location = loc

    cap = revolve("cap", [(R*1.02, 0.04), (R*1.0, 0.07), (R*0.985, 0.075), (R*0.96, hgt*0.93),
                          (R*0.92, hgt*0.985), (R*0.86, hgt)],
                  M["knobside"], seg=384, ribs=dict(big=48, small=30)[kind], rib_depth=0.075,
                  rib_range=(0.072, hgt*0.95))
    cap.location = loc
    top = revolve("top", [(R*0.845, hgt - 0.01), (R*0.83, hgt + 0.012), (R*0.78, hgt + 0.022),
                          (R*0.4, hgt + 0.03), (R*0.02, hgt + 0.032)], M["knobtop"])
    top.location = loc

    if style in ("ring", "glow"):
        line = revolve("edgeline", [(R*0.835, hgt + 0.008), (R*0.815, hgt + 0.03), (R*0.77, hgt + 0.032),
                                    (R*0.75, hgt + 0.012)], M["ringsilver" if style == "ring" else "ringblue"])
        line.location = loc

    # red pointer set into the cap ("edge": a slim line out at the rim)
    pw, pl = (R * 0.085, R * 0.36) if style == "edge" else (R * 0.11, R * 0.42)
    slot = prism("slot", rrect_pts(pw * 1.7, pl * 1.14, pw * 0.8), 0, 0.006, M["skirt"])
    ptr = prism("ptr", rrect_pts(pw, pl, pw * 0.5), 0, 0.012, M["red"])

    segs = []
    for i in range(notches):
        a = math.radians(225 - 270 * i / (notches - 1))
        nl = dict(big=0.135, small=0.08)[kind]
        nw = dict(big=0.046, small=0.026)[kind]
        d = Vector((math.cos(a), math.sin(a), 0))
        hold = prism("hold", rrect_pts(nl + 0.026, nw + 0.022, (nw + 0.022) / 2), 0.0, 0.016, M["darkchrome"], 0.004)
        hold.location = loc + d * ring
        hold.rotation_euler.z = a
        s = prism("seg", rrect_pts(nl, nw, nw / 2), 0.012, 0.034, M["off"], 0.008)
        s.location = loc + d * ring
        s.rotation_euler.z = a
        segs.append(s)

    KNOB[name] = dict(loc=loc, R=R, hgt=hgt, ptr=ptr, slot=slot, segs=segs,
                      spin=[cap, top], notches=notches, frames=frames, line=line,
                      lit="blue",
                      pr=0.62 if style == "edge" else (0.46 if style in ("ring", "glow") else 0.56))

    for side, lbl in zip((-1, 1), END_LABELS.get(name, ())):
        text(lbl, cx + side * 66, cy + 74, 8.5, M["inkdim"], H_, spacing=1.2)

    set_knob(name, 0.5)


def set_knob(name, v):
    k = KNOB[name]
    a = math.radians(225 - 270 * v)
    for o in k["spin"]:
        o.rotation_euler.z = a
    d = Vector((math.cos(a), math.sin(a), 0))
    for o, z in ((k["slot"], k["hgt"] + 0.022), (k["ptr"], k["hgt"] + 0.024)):
        o.location = k["loc"] + d * (k["R"] * k["pr"]) + Vector((0, 0, z))
        o.rotation_euler.z = a - math.pi / 2
    cur = int(v * (k["notches"] - 1) + 0.5)
    for i, s in enumerate(k["segs"]):
        s.data.materials[0] = M["red"] if i == cur else (M[k["lit"]] if i < cur else M["off"])


BTN = {}


def button(name, H_):
    cx, cy, w, h, panel, label, colour, states = BUTTONS[name]
    frame("bfr", cx, cy, w, h, 3.5, 0.0, 0.045, 7, M["darkchrome"], H_, 0.01)
    box("bcap", cx, cy, w - 4, h - 4, 0.0, 0.065, 6, M["btn"], H_, 0.016)
    leds, inks = [], []
    if panel == "drawer":    # note key: a lamp under the letter
        inks.append(text(label, cx, cy - 5, 12.5, M["ink"], H_, z=0.068))
        leds.append(box("led", cx, cy + 9, 18, 4, 0.06, 0.08, 2, M["off"], H_, 0.005))
    else:
        leds.append(box("led", cx - w/2 + 14, cy, 6, h - 16, 0.06, 0.08, 3, M["off"], H_, 0.006))
        inks.append(text(label, cx + 7, cy, 12.5, M["ink"], H_, z=0.068))
    BTN[name] = dict(leds=leds, states=states, colour=colour)
    set_button(name, 0)


def set_button(name, state):
    leds = BTN[name]["leds"]
    leds[0].data.materials[0] = M[BTN[name]["colour"]] if state else M["off"]


# ---------------------------------------------------------------- panels
def faceplate(w, H_):
    box("plate", w/2, H_/2, w + 6, H_ + 6, -0.5, 0.0, 4, M["panel"], H_, 0.02)
    frame("rim", w/2, H_/2, w - 10, H_ - 8, 3, -0.02, 0.022, 10, M["cheek"], H_, 0.012)
    for x in (17, w - 17):
        for y in (17, H_ - 17):
            screw(x, y, H_)


def dome(r, base, corner, n=72):
    """Half-disc outline around the needle pivot, flat along the bottom."""
    pts = [(r * math.cos(math.pi * i / n) / 100, r * math.sin(math.pi * i / n) / 100) for i in range(n + 1)]
    for cx, a0 in ((-r + corner, 180), (r - corner, 270)):
        for i in range(9):
            a = math.radians(a0 + 90 * i / 8)
            pts.append(((cx + corner * math.cos(a)) / 100, (-base + corner + corner * math.sin(a)) / 100))
    return pts


def dome_frame(name, r, base, corner, t, z0, z1, material, H_, bev):
    inner, outer = dome(r, base, corner), dome(r + t, base + t, corner + t)
    bm = bmesh.new()
    n = len(inner)
    vs = [[bm.verts.new((x, y, z)) for x, y in pts] for pts, z in ((inner, z0), (inner, z1), (outer, z1), (outer, z0))]
    for k in range(4):
        a, b = vs[k], vs[(k+1) % 4]
        for i in range(n):
            bm.faces.new((a[i], a[(i+1) % n], b[(i+1) % n], b[i]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    o = mesh_obj(name, bm, material, smooth=True)
    bevel(o, bev)
    o.location = P(METER[0], METER[1], H_)
    return o


def build_main():
    faceplate(W, H)
    mx, my, mr, mb = METER
    glass = prism("glass", dome(mr + 2, mb + 2, 7), -0.02, 0.006, M["glass"])
    glass.location = P(mx, my, H)
    dome_frame("bz1", mr + 1, mb + 1, 7, 6, -0.02, 0.085, M["darkchrome"], H, 0.022)
    dome_frame("bz2", mr + 8, mb + 8, 13, 2.2, -0.02, 0.05, M["chrome"], H, 0.008)
    dome_frame("glow", mr + 12, mb + 12, 16, 1.1, 0.0, 0.006, M["bluedim"], H, 0.001)
    # the needle's hub
    hub = revolve("hub", [(0.17, 0.0), (0.165, 0.05), (0.14, 0.085), (0.13, 0.09)], M["darkchrome"])
    hub.location = P(mx, my, H)
    cap = revolve("hubcap", [(0.105, 0.088), (0.1, 0.105), (0.05, 0.115), (0.003, 0.117)], M["knobtop"])
    cap.location = P(mx, my, H)
    halo = revolve("hubring", [(0.125, 0.085), (0.122, 0.098), (0.112, 0.098), (0.108, 0.085)], M["ringsilver"])
    halo.location = P(mx, my, H)

    text("K E Y S T O N E", W/2, 31, 21, M["logo"], H, z=0.006, spacing=1.0, extrude=0.008)
    for n, (rx, ry, rw, rh) in DROPDOWNS.items():
        box("lcd", rx, ry, rw, rh, -0.02, 0.006, 7, M["glass"], H)
        frame("dbz", rx, ry, rw, rh, 4.5, -0.02, 0.06, 7, M["darkchrome"], H, 0.016)
        frame("dbz2", rx, ry, rw + 11, rh + 11, 1.4, -0.02, 0.035, 12, M["chrome"], H, 0.005)
        text(KNOB_LABELS[n], rx, ry + rh / 2 + 15, 10.5, M["ink"], H, spacing=1.35)
        arrow = prism("arrow", [(-0.055, 0.03), (0.0, -0.035), (0.055, 0.03)][::-1], 0.004, 0.02, M["blue"])
        arrow.location = P(rx + rw / 2 - 16, ry, H)
    for n, (rx, ry, rw, rh) in READOUTS.items():
        box("lcd", rx, ry, rw, rh, -0.02, 0.006, 6, M["lcd"], H)
        frame("lbz", rx, ry, rw, rh, 4, -0.02, 0.05, 6, M["darkchrome"], H, 0.014)
        text(KNOB_LABELS[n], rx, ry + rh / 2 + 13, 11, M["ink"], H, spacing=1.35)
    for n, k in KNOBS.items():
        if k[5] == "main":
            knob(n, H)
            if k[2] == "small":
                text(KNOB_LABELS[n], k[0], k[1] + 47, 10, M["ink"], H, spacing=1.2)
    for n, b in BUTTONS.items():
        if b[4] == "main":
            button(n, H)


def build_drawer():
    faceplate(DRAWER_W, H)
    for x0, x1, y0, y1, title in MODULES:
        cx, cy, w = (x0 + x1) / 2, (y0 + y1) / 2, x1 - x0
        box("well", cx, cy, w, y1 - y0, -0.03, 0.004, 9, M["cheek"], H, 0.006)
        frame("mfr", cx, cy, w - 4, y1 - y0 - 4, 2, -0.02, 0.028, 8, M["darkchrome"], H, 0.008)
        text(title, cx, y0 + 17, 11.5, M["ink"], H, z=0.012, spacing=1.4)
        box("uline", cx, y0 + 28, 44, 1.6, 0.0, 0.012, 0.6, M["bluedim"], H)
    for n, k in KNOBS.items():
        if k[5] == "drawer":
            knob(n, H)
            text(KNOB_LABELS[n], k[0], k[1] + 47, 9.5, M["ink"], H, z=0.012, spacing=1.15)
    for n, b in BUTTONS.items():
        if b[4] == "drawer":
            button(n, H)


# ---------------------------------------------------------------- scene
def area(name, loc, size, energy, color, aim, shape="RECTANGLE", sy=None):
    l = bpy.data.lights.new(name, "AREA")
    l.shape = shape
    l.size = size
    l.size_y = sy or size
    l.energy = energy
    l.color = color
    o = link(bpy.data.objects.new(name, l))
    o.location = loc
    o.rotation_euler = (Vector(aim) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
    o.visible_camera = False
    return o


def setup(W, H_):
    sc = bpy.context.scene
    sc.render.engine = "CYCLES"
    prefs = bpy.context.preferences.addons["cycles"].preferences
    for kind in ("HIP", "OPTIX", "CUDA"):
        try:
            prefs.compute_device_type = kind
        except TypeError:
            continue
        prefs.get_devices()
        devs = [d for d in prefs.devices if d.type == kind]
        if devs:
            for d in prefs.devices:
                d.use = d.type == kind and "9060" in d.name
            if not any(d.use for d in prefs.devices):
                devs[0].use = True
            sc.cycles.device = "GPU"
            print("GPU:", [d.name for d in prefs.devices if d.use])
            break

    s = SCALE if not PREVIEW else 1
    sc.render.resolution_x = W * s
    sc.render.resolution_y = H_ * s
    sc.render.resolution_percentage = 100
    sc.cycles.use_denoising = True
    sc.cycles.denoiser = "OPENIMAGEDENOISE"
    sc.cycles.denoising_use_gpu = True
    sc.cycles.use_adaptive_sampling = True
    sc.cycles.adaptive_threshold = 0.008
    sc.cycles.max_bounces = 8
    sc.cycles.sample_clamp_indirect = 8.0
    sc.cycles.filter_width = 1.3
    sc.render.use_persistent_data = True
    sc.view_settings.view_transform = "Standard"
    sc.render.image_settings.file_format = "OPEN_EXR"
    sc.render.image_settings.color_mode = "RGB"
    sc.render.image_settings.color_depth = "16"

    cam = bpy.data.cameras.new("cam")
    cam.lens = 150
    cam.sensor_width = 36
    cam.sensor_fit = "HORIZONTAL"
    co = link(bpy.data.objects.new("cam", cam))
    co.location = (W / 200, H_ / 200, W / 100 * 150 / 36)
    sc.camera = co

    world = bpy.data.worlds.new("w")
    sc.world = world
    world.use_nodes = True
    nt = world.node_tree
    bg = nt.nodes["Background"]
    env = nt.nodes.new("ShaderNodeTexEnvironment")
    env.image = bpy.data.images.load(os.path.join(
        bpy.utils.system_resource("DATAFILES"), "studiolights", "world", "studio.exr"))
    tc = nt.nodes.new("ShaderNodeTexCoord")
    mp = nt.nodes.new("ShaderNodeMapping")
    mp.inputs["Rotation"].default_value = (math.radians(35), math.radians(-20), math.radians(70))
    nt.links.new(tc.outputs["Generated"], mp.inputs["Vector"])
    nt.links.new(mp.outputs["Vector"], env.inputs["Vector"])
    nt.links.new(env.outputs["Color"], bg.inputs["Color"])
    bg.inputs["Strength"].default_value = 0.34

    cx, cy = W / 200, H_ / 200
    area("key", (cx - 4.0, cy + 4.2, 5.2), 3.4, 230, (1.0, 0.95, 0.9), (cx - 1.0, cy, 0))
    area("fill", (cx + 5.0, cy - 1.5, 3.8), 1.2, 75, (0.72, 0.82, 1.0), (cx + 1.5, cy, 0), sy=7.0)
    area("strip", (cx, H_ / 100 + 2.3, 2.2), 6.0, 60, (0.85, 0.9, 1.0), (cx, H_ / 100 - 2.2, 0), sy=0.5)


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    KNOB.clear()
    BTN.clear()
    M.clear()
    global FONT
    FONT = bpy.data.fonts.load(r"C:\Windows\Fonts\bahnschrift.ttf")
    make_materials()


def render(samples):
    """Render the whole panel; return linear float RGB, top row first."""
    sc = bpy.context.scene
    sc.cycles.samples = samples
    tmp = os.path.join(OUT, "_tmp.exr")
    sc.render.filepath = tmp
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(tmp, check_existing=False)
    w, h = img.size
    arr = np.empty(w * h * 4, np.float32)
    img.pixels.foreach_get(arr)
    bpy.data.images.remove(img)
    return arr.reshape(h, w, 4)[::-1, :, :3].astype(np.float16)


def crop(arr, path, rect):
    """Cut a logical-px rect plus bloom margin out of a full render."""
    s = SCALE if not PREVIEW else 1
    H_px, W_px = arr.shape[:2]
    x0, y0, x1, y1 = [int(v * s) for v in rect]
    a, b = max(0, x0 - MARGIN), max(0, y0 - MARGIN)
    c, d = min(W_px, x1 + MARGIN), min(H_px, y1 + MARGIN)
    np.savez(path, img=arr[b:d, a:c], meta=np.array([a, b, x0, y0, x1, y1], np.int32))


for panel, W_, build in (("main", W, build_main), ("drawer", DRAWER_W, build_drawer)):
    if ONLY and ONLY != panel:
        continue
    reset()
    build()
    setup(W_, H)
    # background notches stay dark: all their light comes from the knob crops
    for n in (() if "--lit" in argv else KNOB):   # --lit: mock-up with the notches on
        for seg in KNOB[n]["segs"]:
            seg.data.materials[0] = M["off"]
    np.savez(os.path.join(OUT, f"bg_{panel}.npz"), img=render(48 if PREVIEW else 320),
             meta=np.array([], np.int32))
    if PREVIEW or SKIP_FRAMES:
        continue
    # controls never overlap, so every full render advances all of them at once
    knobs = {n: k for n, k in KNOBS.items() if k[5] == panel}
    buttons = {n: b for n, b in BUTTONS.items() if b[4] == panel}
    total = 2 if BUTTONS_ONLY else max(k[4] for k in knobs.values())
    for f in range(total):
        for n, k in knobs.items():
            set_knob(n, min(f, k[4] - 1) / (k[4] - 1))
        for n, b in buttons.items():
            set_button(n, min(f, b[7] - 1))
        t0 = time.time()
        img = render(64)
        for n, k in knobs.items():
            if f < k[4] and not BUTTONS_ONLY:
                half = GEOM[k[2]]["half"]
                crop(img, os.path.join(OUT, f"k_{n}_{f:03d}.npz"), (k[0] - half, k[1] - half, k[0] + half, k[1] + half))
        for n, b in buttons.items():
            if f < b[7]:
                cx, cy, w, h = b[0], b[1], b[2], b[3]
                crop(img, os.path.join(OUT, f"b_{n}_{f}.npz"), (cx - w/2 - BUTTON_PAD, cy - h/2 - BUTTON_PAD,
                                                             cx + w/2 + BUTTON_PAD, cy + h/2 + BUTTON_PAD))
        print("FRAME", panel, f + 1, "/", total, round(time.time() - t0, 2), "s", flush=True)
print("ALL DONE")
