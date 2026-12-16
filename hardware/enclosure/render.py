"""Fit check and renders of the case with the XIAO ESP32S3 in place.

Downloads Seeed's own XIAO ESP32S3 3D model into .cache/ (not committed),
checks the board, antenna and coax for collisions with the case, and writes
renders to out/renders/ (assembled, open, exploded) plus render.png.

Run:  .venv/Scripts/python -E render.py
"""

import io
import urllib.request
import zipfile
from pathlib import Path

import numpy as np
import pyvista as pv
from build123d import (
    Axis,
    Box,
    Circle,
    Compound,
    Plane,
    Pos,
    Spline,
    export_stl,
    import_step,
    sweep,
)

from enclosure import Params, make_base, make_lid

HERE = Path(__file__).parent
CACHE = HERE / ".cache"
OUT = HERE / "out" / "renders"
MODEL_URL = (
    "https://files.seeedstudio.com/wiki/SeeedStudio-XIAO-ESP32S3/res/"
    "seeed-studio-xiao-esp32s3-3d_model.zip"
)
STEP_NAME = "XIAO-ESP32S3 v2.step"

# STEP frame: X along the board (USB at +X), Y up, Z across. The board is
# rotated into the case frame and centred on its PCB body.


def board_step():
    CACHE.mkdir(exist_ok=True)
    f = CACHE / STEP_NAME
    if not f.exists():
        data = urllib.request.urlopen(MODEL_URL, timeout=60).read()
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            f.write_bytes(z.read(STEP_NAME))
    return import_step(f)


def board_parts(p: Params):
    """Board sub-parts placed in the case frame: list of (name, shape)."""
    root = board_step().children[0]
    parts = []
    for c in root.children:
        # (x, y, z)_step -> (z, x, y): Rx(90) then Rz(90), a proper rotation
        shape = Compound(c.solids())
        shape = shape.rotate(Axis.X, 90).rotate(Axis.Z, 90)
        parts.append((c.label, shape))
    # find the translation from the PCB body bounding box
    pcb = [s for n, s in parts if n == "SOLID"][0]
    bb = pcb.bounding_box()
    dx = -(bb.min.X + bb.max.X) / 2
    dy = -(bb.min.Y + bb.max.Y) / 2
    dz = p.floor - bb.min.Z
    return [(n, Pos(dx, dy, dz) * s) for n, s in parts]


def antenna_and_coax(p: Params):
    t = 0.3
    yc = p.y_stop0 - p.stop_t - p.bay_l / 2
    ant = Pos(0, yc, p.floor) * Box(p.ant_w, p.ant_l, t)
    ant = Pos(0, 0, t / 2) * ant
    # coax: from the U.FL plug (rear-left of the board) to the antenna feed at
    # the antenna's near end, with a loose loop over the antenna for the slack
    ufl = (-4.85, -8.84, p.z_pcb_top + 1.9)
    z1 = p.floor + t + 0.75
    pts = [
        ufl,
        (-4.85, -12.0, ufl[2] - 0.6),
        (-5.5, -17, z1 + 1.6),
        (-3, -26, z1 + 2.2),
        (4, -30, z1 + 2.3),
        (5.5, -24, z1 + 1.8),
        (3.5, -17.5, z1 + 0.6),
        (0, yc + p.ant_l / 2 - 1.5, z1),
    ]
    path = Spline(*pts)
    coax = sweep(Plane(path @ 0, z_dir=path % 0) * Circle(0.565), path)
    return ant, coax


COLOURS = {
    "SOLID": "#1b1b1b",
    "Shield": "#c9ccd1",
    "USB TYPE C PORT": "#a7abb0",
    "SKTAAAE010 v1": "#e8e8e8",
    "U.FL-R-SMT-1_10_ v1": "#d4af37",
}


def to_mesh(shape, tol=0.02):
    tmp = CACHE / "_tmp.stl"
    export_stl(shape, tmp, tolerance=tol, angular_tolerance=0.2)
    return pv.read(tmp)


def render(meshes, fname, cam, size=(1400, 1000), title=None):
    pl = pv.Plotter(off_screen=True, window_size=size)
    pl.set_background("white")
    for mesh, colour, opacity in meshes:
        pl.add_mesh(mesh, color=colour, opacity=opacity, smooth_shading=False,
                    specular=0.3, show_edges=False)
    pl.enable_anti_aliasing("ssaa")
    pl.camera_position = cam
    pl.camera.zoom(1.0)
    if title:
        pl.add_text(title, font_size=14, color="#333333", position="upper_left")
    pl.screenshot(fname)
    pl.close()


def main():
    p = Params()
    CACHE.mkdir(exist_ok=True)
    OUT.mkdir(parents=True, exist_ok=True)
    base, lid = make_base(p), make_lid(p)
    board = board_parts(p)
    ant, coax = antenna_and_coax(p)

    # --- fit check ---
    print("fit check (volume of overlap, mm^3):")
    for n, s in board + [("antenna", ant), ("coax", coax)]:
        for pn, part in (("base", base), ("lid", lid)):
            v = (s & part).volume
            flag = "  <-- COLLISION" if v > 0.01 else ""
            print(f"  {n:22s} x {pn}: {v:8.3f}{flag}")
    bmin = {n: s.bounding_box() for n, s in board}
    print("PCB top z:", round(bmin["SOLID"].max.Z, 2),
          " USB top z:", round(bmin["USB TYPE C PORT"].max.Z, 2),
          " USB mouth y:", round(bmin["USB TYPE C PORT"].max.Y, 2),
          " case front y:", round(p.y_front_out, 2))
    for n in ("SKTAAAE010 v1", "U.FL-R-SMT-1_10_ v1"):
        b = bmin[n]
        print(f"  {n}: x {b.min.X:.2f}..{b.max.X:.2f}  y {b.min.Y:.2f}..{b.max.Y:.2f}  top z {b.max.Z:.2f}")

    # --- meshes ---
    case_col, lid_col = "#3d6fb6", "#5b8ed6"
    m_base, m_lid = to_mesh(base), to_mesh(lid)
    m_board = [(to_mesh(s), COLOURS.get(n, "#444444")) for n, s in board]
    m_ant, m_coax = to_mesh(ant), to_mesh(coax)

    def placed(dz_lid=0.0, dz_board=0.0, dz_ant=0.0, lid_on=True, lid_alpha=1.0):
        ms = [(m_base, case_col, 1.0)]
        ms += [(m.translate((0, 0, dz_board), inplace=False), c, 1.0) for m, c in m_board]
        ms += [(m_ant.translate((0, 0, dz_ant), inplace=False), "#c8892b", 1.0)]
        # coax is drawn only assembled (it would stretch when exploded)
        if dz_board == 0:
            ms += [(m_coax, "#7a7a7a", 1.0)]
        if lid_on:
            ms += [(m_lid.translate((0, 0, dz_lid), inplace=False), lid_col, lid_alpha)]
        return ms

    iso = [(70, 55, 60), (0, -18, 3), (0, 0, 1)]
    iso_far = [(95, 75, 95), (0, -18, 10), (0, 0, 1)]
    top = [(0, -21, 140), (0, -21, 0), (0, 1, 0)]
    under = [(-60, 60, -50), (0, -18, 3), (0, 0, 1)]

    render(placed(), OUT / "assembled.png", iso)
    render(placed(lid_on=False), OUT / "open.png", iso)
    render(placed(lid_on=False), OUT / "open-top.png", top, size=(900, 1400))
    render(placed(dz_lid=22, dz_board=11, dz_ant=5), OUT / "exploded.png", iso_far)
    render([(m_lid, lid_col, 1.0)], OUT / "lid-underside.png", under)

    # one combined image for the READMEs
    import imageio.v3 as iio  # bundled with pyvista
    def crop(img, pad=30):
        ink = np.where((img < 250).any(axis=2))
        y0, y1 = max(ink[0].min() - pad, 0), ink[0].max() + pad
        x0, x1 = max(ink[1].min() - pad, 0), ink[1].max() + pad
        return img[y0:y1, x0:x1]

    a = crop(iio.imread(OUT / "exploded.png")[:, :, :3])
    b = crop(iio.imread(OUT / "assembled.png")[:, :, :3])
    h = max(a.shape[0], b.shape[0])
    a, b = (np.pad(i, ((0, h - i.shape[0]), (0, 0), (0, 0)), constant_values=255) for i in (a, b))
    iio.imwrite(HERE / "render.png", np.concatenate([a, b], axis=1))
    print("renders in", OUT)


if __name__ == "__main__":
    main()
