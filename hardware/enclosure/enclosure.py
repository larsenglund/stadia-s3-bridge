"""Two-part printable case for the Stadia S3 Bridge dongle.

Board: Seeed Studio XIAO ESP32S3 (plain), component side up, USB-C at the +Y end.
Antenna: Seeed's flat FPC antenna (A-02, 37.4 x 17.5 mm, 65 mm coax to U.FL),
stuck to the floor of a bay behind the board, away from the USB connector.

Coordinates: X across the board, Y along it (+Y = USB end), Z up, origin at the
board centre on the outside bottom of the case. Positions of the buttons, LEDs
and U.FL come from Seeed's KiCad PCB (XIAO ESP32S3 v1.5) and heights from
Seeed's STEP model; see README.md.

Run:  .venv/Scripts/python -E enclosure.py      -> out/*.stl, out/*.3mf, out/*.step
"""

from dataclasses import dataclass
from pathlib import Path

from build123d import (
    Align,
    Box,
    Cone,
    Cylinder,
    Mesher,
    Pos,
    RectangleRounded,
    Rot,
    export_step,
    export_stl,
    extrude,
)


@dataclass
class Params:
    # --- board (Seeed KiCad v1.5 Edge.Cuts / STEP) ---
    board_w: float = 17.78  # X
    board_l: float = 21.135  # Y
    pcb_t: float = 1.25  # STEP: PCB body -0.25..1.0
    usb_overhang: float = 1.53  # receptacle mouth beyond the board edge
    usb_w: float = 8.94  # receptacle width
    usb_z0: float = 0.01  # receptacle bottom above PCB bottom (overhanging part)
    usb_top: float = 4.46  # receptacle top above PCB bottom (STEP 4.21 + 0.25)
    btn_x: float = 5.842  # R at -x, B at +x (KiCad K1/K2)
    btn_y: float = 8.917
    btn_h: float = 0.73  # button top above PCB top
    led_x: float = 5.893  # yellow user LED D3 (GPIO21), next to B
    led_y: float = 6.707
    # --- antenna (Seeed A-02 FPC) ---
    ant_l: float = 37.4
    ant_w: float = 17.5
    # --- fit, tuned for a Bambu P1S with a 0.4 mm nozzle ---
    board_gap: float = 0.25  # board edge to wall, per side
    board_gap_end: float = 0.1  # board edge to front wall / rear stop
    lid_gap: float = 0.15  # lid lip to base wall, per side
    snap: float = 0.30  # snap bump interference
    # --- case ---
    wall: float = 1.6
    front_wall: float = 1.0  # USB end; well under the 1.53 overhang so the plug seats
    floor: float = 1.2
    lid_t: float = 1.6
    lip_t: float = 1.0
    headroom: float = 0.34  # USB top to lid underside
    bay_l: float = 40.0  # antenna bay length (antenna + room for the coax bend)
    stop_t: float = 1.2  # rib behind the board
    corner_r: float = 2.0
    # --- lid features ---
    beam_w: float = 3.8  # B button flexure
    beam_l: float = 10.2
    beam_t: float = 1.0
    slot: float = 0.5
    pin_d: float = 2.0
    pin_gap: float = 0.25  # pin tip above B button
    led_hole_d: float = 1.6
    r_hole_d: float = 2.0  # paper clip for RESET; 1.3 printed too small
    r_sink_d: float = 3.4  # funnel at the top of the RESET hole
    r_tube_od: float = 3.6  # trimmed where it would touch the USB-C or front wall
    r_tube_gap: float = 0.6

    # derived
    @property
    def in_w(self):
        return self.board_w + 2 * self.board_gap

    @property
    def y_front_in(self):
        return self.board_l / 2 + self.board_gap_end

    @property
    def y_front_out(self):
        return self.y_front_in + self.front_wall

    @property
    def y_stop0(self):
        return -self.y_front_in

    @property
    def y_rear_in(self):
        return self.y_stop0 - self.stop_t - self.bay_l

    @property
    def y_rear_out(self):
        return self.y_rear_in - self.wall

    @property
    def out_w(self):
        return self.in_w + 2 * self.wall

    @property
    def z_pcb_top(self):
        return self.floor + self.pcb_t

    @property
    def z_ceiling(self):  # lid underside = top of base walls
        return self.floor + self.usb_top + self.headroom

    @property
    def z_top(self):
        return self.z_ceiling + self.lid_t


def rbox(x0, x1, y0, y1, z0, z1, r):
    w, l = x1 - x0, y1 - y0
    return Pos((x0 + x1) / 2, (y0 + y1) / 2, z0) * extrude(
        RectangleRounded(w, l, min(r, w / 2 - 0.01, l / 2 - 0.01)), amount=z1 - z0
    )


def box(x0, x1, y0, y1, z0, z1):
    return Pos(x0, y0, z0) * Box(x1 - x0, y1 - y0, z1 - z0, align=(Align.MIN,) * 3)


def diamond_bar(x, z, half, y0, y1):
    """Bar along Y with a 45-degree diamond profile; prints without supports."""
    s = half * 2**0.5
    return Pos(x, (y0 + y1) / 2, z) * Rot(0, 45, 0) * Box(s, y1 - y0, s)


def make_base(p: Params):
    hw_in, hw_out = p.in_w / 2, p.out_w / 2
    zc = p.z_ceiling
    base = rbox(-hw_out, hw_out, p.y_rear_out, p.y_front_out, 0, zc, p.corner_r)
    base -= rbox(-hw_in, hw_in, p.y_rear_in, p.y_front_in, p.floor, zc + 1, 1.0)
    # USB-C: U-slot open at the top; the lid closes it. The receptacle mouth
    # sticks out past the wall, so any cable overmould seats against it.
    sw = p.usb_w / 2 + 0.3
    base -= box(-sw, sw, p.y_front_in - 0.5, p.y_front_out + 1, p.floor, zc + 1)
    # rib behind the board: takes the push when the plug goes in
    base += box(-hw_in, hw_in, p.y_stop0 - p.stop_t, p.y_stop0, p.floor, p.z_pcb_top + 0.75)
    # snap grooves along both long walls
    zg = zc - 1.1
    for s in (-1, 1):
        base -= diamond_bar(s * hw_in, zg, 0.5, p.y_rear_in, p.y_front_in)
    # fingernail notch at the rear to lift the lid
    base -= box(-3, 3, p.y_rear_out - 1, p.y_rear_out + 1.0, zc - 0.8, zc + 1)
    return base


def make_lid(p: Params):
    """Lid in assembled position (underside at z_ceiling)."""
    hw_in, hw_out = p.in_w / 2, p.out_w / 2
    zc, zt = p.z_ceiling, p.z_top
    lid = rbox(-hw_out, hw_out, p.y_rear_out, p.y_front_out, zc, zt, p.corner_r)

    # lip on the long sides and rear (none at the USB end: buttons are there)
    lo = hw_in - p.lid_gap
    li = lo - p.lip_t
    y_lip_front = p.y_front_in - 1.3
    yr_o = p.y_rear_in + p.lid_gap
    lip_shallow = zc - 2.0
    # deep part over the board edges holds the PCB down (clears castellations only)
    lip_deep = p.z_pcb_top + 0.05
    ring = rbox(-lo, lo, yr_o, y_lip_front + 5, lip_shallow, zc, 0.8)
    ring -= rbox(-li, li, yr_o + p.lip_t, y_lip_front + 10, lip_shallow - 1, zc + 1, 0.3)
    ring -= box(-lo - 1, lo + 1, y_lip_front, y_lip_front + 10, lip_shallow - 1, zc + 1)
    lid += ring
    yd0, yd1 = -p.board_l / 2 + 0.2, y_lip_front
    for s in (-1, 1):
        x0, x1 = sorted((s * li, s * lo))
        lid += box(x0, x1, yd0, yd1, lip_deep, zc)
    # snap bumps
    zg = zc - 1.1
    for s in (-1, 1):
        for yc in (0.0, (p.y_stop0 + p.y_rear_in) / 2):
            lid += diamond_bar(s * lo, zg, p.lid_gap + p.snap, yc - 4, yc + 4)

    # BOOT: flexure beam cut through the lid, thinned from inside, with a pin
    bx = p.btn_x - 0.3  # beam centre, kept clear of the side lip
    bx0, bx1 = bx - p.beam_w / 2, bx + p.beam_w / 2
    by1 = p.y_front_in - 0.5
    by0 = by1 - p.beam_l
    cut = box(bx0 - p.slot, bx1 + p.slot, by0, by1 + p.slot, zc - 1, zt + 1)
    cut -= box(bx0, bx1, by0 - 1, by1, zc - 2, zt + 2)
    lid -= cut
    lid -= box(bx0, bx1, by0 + 1.5, by1, zc - 1, zt - p.beam_t)  # thin the beam
    z_btn = p.z_pcb_top + p.btn_h
    pin_top = zt - p.beam_t
    pin_len = pin_top - (z_btn + p.pin_gap)
    lid += Pos(p.btn_x, p.btn_y, z_btn + p.pin_gap) * Cylinder(
        p.pin_d / 2, pin_len, align=(Align.CENTER, Align.CENTER, Align.MIN)
    )
    # user LED window in the beam
    lid -= Pos(p.led_x, p.led_y, zc - 3) * Cylinder(
        p.led_hole_d / 2, 10, align=(Align.CENTER, Align.CENTER, Align.MIN)
    )

    # RESET: paper-clip hole with a funnel on top and a guide tube down to the
    # button. The tube is trimmed on the USB-C side and at the front wall.
    rx, ry = -p.btn_x, p.btn_y
    tube_bot = z_btn + p.r_tube_gap
    tube = Pos(rx, ry, tube_bot) * Cylinder(
        p.r_tube_od / 2, zc - tube_bot + 0.1, align=(Align.CENTER, Align.CENTER, Align.MIN)
    )
    tube -= box(-p.usb_w / 2 - 0.25, 0, ry - 5, ry + 5, tube_bot - 1, zc)
    tube -= box(rx - 5, rx + 5, p.y_front_in - 0.15, p.y_front_in + 5, tube_bot - 1, zc)
    lid += tube
    lid -= Pos(rx, ry, tube_bot - 1) * Cylinder(
        p.r_hole_d / 2, 20, align=(Align.CENTER, Align.CENTER, Align.MIN)
    )
    sink_h = (p.r_sink_d - p.r_hole_d) / 2  # 45 degrees, prints upside down
    lid -= Pos(rx, ry, zt - sink_h) * Cone(
        p.r_hole_d / 2, p.r_sink_d / 2 + 0.01, sink_h + 0.01,
        align=(Align.CENTER, Align.CENTER, Align.MIN),
    )
    return lid


def print_layout(p: Params, base, lid):
    """Both parts on the plate: base floor down, lid flipped top face down."""
    lid_flat = Pos(p.out_w + 6, 0, p.z_top) * Rot(180, 0, 0) * lid
    return base, lid_flat


def main():
    p = Params()
    out = Path(__file__).parent / "out"
    out.mkdir(exist_ok=True)
    base = make_base(p)
    lid = make_lid(p)
    base_p, lid_p = print_layout(p, base, lid)
    base_p.label, lid_p.label = "base", "lid"
    export_stl(base_p, out / "base.stl")
    export_stl(Pos(-p.out_w - 6, 0, 0) * lid_p, out / "lid.stl")
    export_step(base, out / "base.step")
    export_step(lid, out / "lid.step")
    m = Mesher()
    m.add_shape(base_p, part_number="base")
    m.add_shape(lid_p, part_number="lid")
    m.write(out / "stadia-s3-bridge-case.3mf")
    bb = base.bounding_box()
    print(f"outside: {bb.size.X:.1f} x {bb.size.Y:.1f} x {p.z_top:.1f} mm")
    print(f"base valid={base.is_valid} vol={base.volume:.0f}  lid valid={lid.is_valid} vol={lid.volume:.0f}")
    return p, base, lid


if __name__ == "__main__":
    main()
