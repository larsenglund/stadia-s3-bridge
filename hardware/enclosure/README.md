# Enclosure

A two-part printable case for the Stadia S3 Bridge: a plain Seeed Studio XIAO ESP32S3 plus the flat FPC antenna
that comes with it. The base and lid snap together, and neither part needs supports.

![Case exploded and assembled, with the XIAO ESP32S3 and antenna in place](render.png)

- **Outside:** 21.5 × 65.1 × 7.6 mm. The board sits at the USB end, and the antenna lies in a bay behind it,
  away from the USB connector.
- **USB-C:** the receptacle sticks out about 0.3 mm past the end wall, so any cable's overmould seats against
  it. The case doesn't need to be shaped for a particular plug.
- **BOOT (B):** a flexible tab in the lid with a pin underneath. Press the tab to press the button, for first
  install or the 5 s "forget all pads" hold.
- **LED:** the user LED shines through a 1.6 mm hole in the BOOT tab. It is on while a controller is
  connected.
- **RESET (R):** a 2.0 mm hole with a funnel on top and a guide tube down to the button. Press it with a
  straightened paper clip. The first print's 1.3 mm hole was too small for a clip.
- **No labels:** B is the long tab and R is the round hole. Debossed letters were too faint to read on the
  first print, so they were removed.
- **No metal.** The case is plastic, and the antenna sits next to the board, not over it.

The case is about three times the board's length because the antenna is 37.4 mm long. It is light, but use
it on a short USB cable or extension rather than as a stick in a port at the back of the PC.

## Files

| File | What |
|---|---|
| `out/stadia-s3-bridge-case-P1S.3mf` | Bambu Studio project, ready to slice: P1S 0.4 mm, Textured PEI plate, Bambu PLA Basic, 0.20 mm Standard with 3 walls, no supports. Slices to about 17 min and 6.7 g. It still has the first version's lid, with the small RESET hole and the letters, so use `stadia-s3-bridge-case.3mf` until it is updated. |
| `out/stadia-s3-bridge-case.3mf` | Both parts as plain geometry with no print settings, written by `enclosure.py`. |
| `out/base.stl`, `out/lid.stl` | The same parts as STL, in print orientation. |
| `out/base.step`, `out/lid.step` | CAD, in assembled position. |
| `enclosure.py` | The parametric build123d model. Every size and clearance is in `Params` at the top. |
| `render.py` | Collision check with Seeed's 3D model of the board, plus the renders in `out/renders/`. |

To rebuild after changing a parameter (PowerShell, in this folder):

```powershell
uv venv .venv --python 3.12; uv pip install --python .venv\Scripts\python.exe -r requirements.txt
.venv\Scripts\python.exe -E enclosure.py   # writes out/*.3mf, *.stl, *.step
.venv\Scripts\python.exe -E render.py      # downloads Seeed's model to .cache/, checks fit, renders
```

## Printing (Bambu Lab P1S)

- PLA or PETG, 0.4 mm nozzle, 0.2 mm layers, 3 walls, 15 % infill, no supports. Don't use carbon-fibre or
  metal-filled filament: it detunes the antenna.
- Open `out/stadia-s3-bridge-case-P1S.3mf` for these settings. Both 3MFs already have the parts in the right orientation: the base on its floor, and the lid upside down with
  its top face on the plate.
- Clearances are set for a P1S: 0.25 mm between the board and the walls, 0.15 mm between the lid lip and the
  walls, and 0.3 mm of snap interference. If the lid is too tight or too loose on another printer, change
  `snap` in `Params`.

## Assembly

1. Plug the antenna's U.FL connector onto the board. Press straight down until it clicks.
2. Drop the board into the base, component side up, with the USB-C receptacle in the slot at the end. The rib
   behind the board holds it in place when you plug in a cable.
3. Peel the backing off the antenna and stick it flat on the floor of the bay, with the coax end towards the
   board. The 65 mm coax has slack: lay it in a loose loop on top of the antenna. Don't fold or pinch it.
4. Snap the lid on, USB end first. The lid's side lips press the board down. To open the case, put a
   fingernail in the notch at the far end.

## Where the measurements come from

The model is built from Seeed's own files, not from photos:

- **Outline and part positions:** Seeed's KiCad project for the XIAO ESP32S3 (v1.5, linked from the
  [wiki's Resources section](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/#resources)). The
  board is 17.78 × 21.135 mm. With USB-C at the top, R and B sit beside the connector at x = ∓5.84 mm and
  y = +8.92 mm from the centre. The yellow user LED (GPIO21) is next to B at (+5.89, +6.71), and the U.FL is at
  the far end at (−4.85, −8.84).
- **Heights:** Seeed's 3D model (`seeed-studio-xiao-esp32s3-3d_model.zip`, also from the wiki). The PCB is
  1.25 mm thick. Above the PCB top, the USB-C receptacle stands 3.21 mm, the shield 2.0 mm, the U.FL 1.25 mm and
  the buttons 0.73 mm. The receptacle sticks out 1.53 mm past the board edge.
- **Antenna:** Seeed's spec for the A-02 FPC antenna, which is 37.4 × 17.5 mm with a 65 mm, Ø1.13 mm coax
  ([product page](https://www.seeedstudio.com/2-4GHz-FPC-Antenna-1-16dBi-for-XIAO-ESP32S3-p-6440.html)).

`render.py` downloads Seeed's 3D model and reports any overlap between the board and either part. It reports
none. The board's 3D model isn't stored in this repo.

One version has been printed: the RESET hole was too small and the letters too faint, and both are fixed. The
other fits weren't reported on. If something doesn't fit, adjust it in `Params` and open an issue.

## Existing cases that were checked

None of these met all the requirements under a licence that allows copying it into an MIT repo, so this case
is a new design. They are worth a look if you want something different:

- [Seeed ESP32-C3/C6/S3 case with room for antenna](https://makerworld.com/en/models/1997724) by Choffa
  (MakerWorld, MakerWorld Exclusive Licence). A well-reviewed snap case for Bluetooth proxies that fits the
  FPC antenna. It has no BOOT access and no LED window.
- [Seeed Studio Antenna Case](https://makerworld.com/en/models/2145189) by Weltraumpenner (MakerWorld,
  MakerWorld Exclusive Licence). A sliding lid. One user reports that the antenna fits only tightly.
- [XIAO ESP32-S3 Sleek HID Dongle Case](https://makerworld.com/en/models/2495153) by ARUIKI (MakerWorld,
  MakerWorld Exclusive Licence). A dongle shape with no place for the antenna.
- [Parametric XIAO ESP32 Sensor Case](https://makerworld.com/en/models/1646669) by kaipai (MakerWorld,
  CC BY-SA 4.0). An OpenSCAD case that also holds two Adafruit sensors, so it is the wrong shape here.
- [XIAO ESP32S3 Case (V2) / Project Babble](https://www.thingiverse.com/thing:6994436) by T1MAT1C
  (Thingiverse, CC BY-NC). A face-tracker case for the Sense camera board.
- On Printables: [Case for Seeed XIAO ESP32S3 and the default antenna](https://www.printables.com/model/1445678-case-for-seeed-xiao-esp32s3-and-the-default-antenn),
  [Seeed Studio XIAO-ESP32-S3 Case](https://www.printables.com/model/664858-seeed-studio-xiao-esp32-s3-case)
  and [Seeed XIAO ESP32-S3 Case](https://www.printables.com/model/571033-seeed-xiao-esp32-s3-case). Printables
  blocked automated access, so their licences and details weren't checked.

## Licence

MIT, like the rest of the repo. This is an original design; no other case's files or geometry were used.
