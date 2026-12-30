"""The part "status" of our controllers' render models: where SteamVR's dashboard draws a controller's battery and side.

The dashboard draws both on that part of the model (systemui.js, SteamVR 2.19.3: a panel whose rendermodel_component_name is
"status"). Valve's Frame and Index controllers have it; the Oculus and Windows Mixed Reality models have none, and SteamVR then
left the icons in the air at the corner of its panels, a hand and a battery seen each time one opened (user, 2026-12-26, #203).
Ours is a point in the handle, too small to see. Not a real place yet: on a patch of the handle's top as large as the Frame
controller's (3 x 4 cm) SteamVR drew its whole page instead of the two icons (#204).
Used by mkrendermodel.py and mkwmrmodel.py."""

AT = (0.0, 0.0, 0.09)  # metres, in the handle of every model we have
SIZE = 0.00001


def add(folder, model, mtl, material):
    """Writes the part into a model's folder and adds it to the model's description."""
    x, y, z = AT
    with open("%s/status.obj" % folder, "w", encoding="ascii", newline="\n") as f:
        f.write("# made by statusmesh.py\nmtllib %s\no status\n" % mtl)
        for u, v in ((0, 1), (1, 1), (0, 0), (1, 0)):
            f.write("v %.6f %.6f %.6f\nvt %d %d\nvn 0 1 0\n" % (x + u * SIZE, y, z + (1 - v) * SIZE, u, v))
        f.write("usemtl %s\nf 1/1/1 3/3/3 2/2/2\nf 2/2/2 3/3/3 4/4/4\n" % material)
    model["components"]["status"] = {
        "filename": "status.obj", "component_local": {"origin": list(AT), "rotate_xyz": [90.0, 0.0, 0.0]},
        "visibility": {"default": False}}  # not drawn with the model, only where SteamVR asks for it
