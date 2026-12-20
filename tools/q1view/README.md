# q1view: the headset's room in 3D on the PC

A looking and debugging tool. It shows what the passthrough sees, in a 3D view on the PC with a free camera:

- **the live view:** what the room view draws, from anywhere. The driver's depth of each camera made into the headset's
  one soft surface for the four (`surface.py`: q1-ptprovider's `camera_surface.h`, ported step for step, and checked
  against it), and the four pictures stitched on it as the headset stitches each eye's picture (`roomview_gpu.h`): the
  cameras in the eye's order, each keeping what it sees well, its picture fading over 40 pixels at its edge and its lens's
  circle, the next ones filling the rest. "camera colours" tints each camera, which shows the seams; "each camera's own
  depth" shows the driver's depth as it is, before the surface (two cameras then put a thing at two distances);
- **the room map:** frame set after frame set, the points within 4 m go into cells of 4 cm (kept once seen twice), so
  the room stays built around you as the head moves. "Clear the map" starts it again;
- **the headset:** its box and the four cameras' frustums, where the headset is. "Head view" (H) puts the camera at the
  headset and follows it;
- the four raw pictures, bottom right.

## Running it

```
python tools/q1view/q1view.py                  # the headset on USB (root@192.168.77.1)
python tools/q1view/q1view.py --host root@IP   # over Wi-Fi
python tools/q1view/q1view.py --fake           # a made-up room, without a headset
```

or `q1view.bat` from the Explorer. It opens <http://127.0.0.1:8765> in the browser (WebGL 2). It needs Python 3.8+ with numpy
(for the surface; without it, each camera's own depth only) and Windows' own ssh (OpenSSH, with the headset's key set up
as for the rest of the project). The page takes its boxes from the address too: `?tint=1&follow=1&map=0`.

Controls: drag to look around; WASD (ZQSD on an AZERTY keyboard: the keys' places count) to move, E / Space up, C / Ctrl
down, Shift faster, the wheel sets the speed; F goes to the headset.

Options: `--step 1` sends full-size pictures (four times the data, 640 x 480); `--fps` caps the frame sets a second
(10); `--voxel` is the map's cell; `--minutes` ends the headset's side (60); `--no-wake`, see below.

## On the headset

Nothing is installed and nothing runs there unless q1view runs. `headset_side.py` goes over ssh on each start and runs
from stdin under `timeout`. It ends with the connection: it writes a status message every second, so its first write
after the PC goes fails. It reads the passthrough's shared memory (`/dev/shm/quest1-depth-views`, `quest1-capture-poses`,
`quest1-cameras`), using 4.7 % of a core.

The depth costs more. The driver computes it only while the room view is shown, so by default the headset's side marks
the room view shown (it dates the existing `/dev/shm/quest1-roomview.shown`, never creates it), and the driver computes
the depth all the same, at the cameras' 30 a second: vrserver went from 15 to 61 % of a core (measured 2026-12-21). It
stops 2 s after q1view does. With `--no-wake`, the depth is there only while the room view is shown in the headset, and the
pictures are placed at 2 m otherwise.

The pictures show your room: q1view writes nothing on the PC; keep screenshots of it out of the repository.

What it leaves out: the cameras' brightness match (q1-ptprovider follows each camera's gain against the others), and the
late depth's turn (here a frame set's depth and pictures are always the same capture).

## How it is checked

`tests/test_q1view.py`:
- the rays are the passthrough's (the same model, the same half pixel);
- `surface.py` gives the vertices `camera_surface.h` itself gives (built in the test with g++), on a made-up room with the
  head turning: at most 0.05 % apart;
- the points of a made-up room land on its surfaces;
- the messages make the round trip, and a depth read while the driver writes is refused;
- the mesh is cut at depth edges, and the map keeps a cell only once it is seen twice.

On the headset (2026-12-21, lying on a desk): the calibration of the four cameras, pictures at 26-30 a second, depth at
30 a second within a second of the start (all 19,764 vertices, 0.8 to 2.7 m), each frame set with its capture pose, and
the room built in the viewer.
