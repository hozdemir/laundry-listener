#!/usr/bin/env python3
"""Shaded PNG renders of the case for the docs.

    .venv/bin/python cad/render.py

Builds the case with the current parameters in cad/case.py and writes
docs/images/render-*.png. Rerun it after you change the design.
"""

import sys
from pathlib import Path

import cadquery as cq
import vtk
from vtk.util.numpy_support import numpy_to_vtk, numpy_to_vtkIdTypeArray
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import case  # noqa: E402

SIZE = (1400, 1000)
BACKGROUND = ((0.97, 0.98, 1.0), (0.84, 0.88, 0.94))  # top, bottom
EDGE_COLOR = (0.15, 0.18, 0.22)
EXTRA_COLORS = {
    "panel": (1.0, 1.0, 1.0),
    "plug": (0.12, 0.12, 0.13),
    "cable": (0.12, 0.12, 0.13),
}


def polydata(shape, tol=0.02):
    """Triangulate a CadQuery shape into VTK polydata."""
    verts, tris = shape.tessellate(tol, 0.1)
    pts = vtk.vtkPoints()
    pts.SetData(numpy_to_vtk(np.array([v.toTuple() for v in verts], dtype=float), deep=True))
    tri = np.asarray(tris, dtype=np.int64)
    cells = np.hstack([np.full((len(tri), 1), 3, dtype=np.int64), tri]).ravel()
    arr = vtk.vtkCellArray()
    arr.ImportLegacyFormat(numpy_to_vtkIdTypeArray(cells, deep=True))
    pd = vtk.vtkPolyData()
    pd.SetPoints(pts)
    pd.SetPolys(arr)
    return pd


def actors(shape, color, edges=True):
    """A smooth-shaded body plus dark feature edges, like a CAD screenshot."""
    pd = polydata(shape)
    normals = vtk.vtkPolyDataNormals()
    normals.SetInputData(pd)
    normals.SetFeatureAngle(35)
    normals.SplittingOn()
    mapper = vtk.vtkPolyDataMapper()
    mapper.SetInputConnection(normals.GetOutputPort())
    body = vtk.vtkActor()
    body.SetMapper(mapper)
    prop = body.GetProperty()
    prop.SetColor(*color)
    prop.SetAmbient(0.25)
    prop.SetDiffuse(0.75)
    prop.SetSpecular(0.25)
    prop.SetSpecularPower(30)
    out = [body]
    if edges:
        fe = vtk.vtkFeatureEdges()
        fe.SetInputData(pd)
        fe.BoundaryEdgesOn()
        fe.FeatureEdgesOn()
        fe.SetFeatureAngle(35)
        fe.ManifoldEdgesOff()
        fe.NonManifoldEdgesOff()
        em = vtk.vtkPolyDataMapper()
        em.SetInputConnection(fe.GetOutputPort())
        em.ScalarVisibilityOff()
        line = vtk.vtkActor()
        line.SetMapper(em)
        line.GetProperty().SetColor(*EDGE_COLOR)
        line.GetProperty().SetLineWidth(1.6)
        line.GetProperty().SetOpacity(0.55)
        out.append(line)
    return out


def render(items, path, direction, up=(0, 0, 1), zoom=1.0, frame=None):
    """items: list of (shape, color, edges). direction: from the target to the
    camera. frame: (xmin, xmax, ymin, ymax, zmin, zmax) to fit in view;
    default is everything."""
    ren = vtk.vtkRenderer()
    ren.GradientBackgroundOn()
    ren.SetBackground2(*BACKGROUND[0])
    ren.SetBackground(*BACKGROUND[1])
    for shape, color, edges in items:
        for a in actors(shape, color, edges):
            ren.AddActor(a)
    kit = vtk.vtkLightKit()
    kit.SetKeyLightIntensity(0.85)
    kit.AddLightsToRenderer(ren)

    fit = (lambda: ren.ResetCamera(*frame)) if frame else ren.ResetCamera
    fit()
    cam = ren.GetActiveCamera()
    fx, fy, fz = cam.GetFocalPoint()
    d = np.array(direction, dtype=float)
    d /= np.linalg.norm(d)
    cam.SetPosition(fx + d[0] * 400, fy + d[1] * 400, fz + d[2] * 400)
    cam.SetViewUp(*up)
    cam.SetViewAngle(18)
    fit()
    cam.Zoom(zoom)

    win = vtk.vtkRenderWindow()
    win.SetOffScreenRendering(1)
    win.SetMultiSamples(8)
    win.SetSize(*SIZE)
    win.AddRenderer(ren)
    win.Render()
    grab = vtk.vtkWindowToImageFilter()
    grab.SetInput(win)
    grab.ReadFrontBufferOff()
    grab.Update()
    writer = vtk.vtkPNGWriter()
    writer.SetFileName(str(path))
    writer.SetInputConnection(grab.GetOutputPort())
    writer.Write()
    print(f"wrote {path}")


def color(name):
    return case.COLORS["magnet" if name.startswith("magnet") else name]


def cable(L):
    """A USB-C plug and a short cable leaving the port, in case coordinates."""
    p = L.p
    x_out = -p.WALL - 0.2
    plug = (cq.Workplane("YZ").center(L.usb_cy, L.usb_cz).rect(12.0, 6.0)
            .extrude(16.0).translate((x_out - 16.0, 0, 0)).edges("|X").fillet(2.0))
    wire = (cq.Workplane("YZ").center(L.usb_cy, L.usb_cz).circle(1.8)
            .extrude(90.0).translate((x_out - 106.0, 0, 0)))
    return plug, wire


def main():
    L, parts = case.build()
    img = case.IMG_DIR
    shapes = {n: wp.val() for n, wp in parts.items() if wp is not None}

    # 1. Closed, seen from the USB-C end.
    render([(shapes["base"], color("base"), True), (shapes["lid"], color("lid"), True)],
           img / "render-closed.png", (-1.0, -1.25, 0.95), zoom=1.05)

    # 2. Exploded: lid, microphone and board lifted out of the base.
    lift = {"esp32": 10.0, "mic": 24.0, "gasket": 28.0, "lid": 34.0}
    items = [(s.translate(cq.Vector(0, 0, lift.get(n, 0.0))), color(n), n in ("base", "lid"))
             for n, s in shapes.items()]
    render(items, img / "render-exploded.png", (-1.0, -1.3, 0.75), zoom=1.0)

    # 3. Mounted upright on the side of a machine, USB-C end down, cable hanging.
    #    Rotating -90 degrees about Y turns +X (toward the far end) into up and
    #    puts the back face against the panel.
    plug, wire = cable(L)
    rot = lambda s: s.rotate(cq.Vector(0, 0, 0), cq.Vector(0, 1, 0), -90)  # noqa: E731
    panel = cq.Workplane("XY").box(3, 110, 120).translate((1.5, L.in_y / 2, -15)).val()
    items = [
        (panel, EXTRA_COLORS["panel"], False),
        (rot(shapes["base"]), color("base"), True),
        (rot(shapes["lid"]), color("lid"), True),
        (rot(plug.val()), EXTRA_COLORS["plug"], False),
        (rot(wire.val()), EXTRA_COLORS["cable"], False),
    ]
    case_bb = rot(shapes["base"]).fuse(rot(shapes["lid"])).BoundingBox()
    frame = (case_bb.xmin - 5, case_bb.xmax + 5, case_bb.ymin - 8, case_bb.ymax + 8,
             case_bb.zmin - 30, case_bb.zmax + 6)  # the case and the top of the cable
    render(items, img / "render-mounted.png", (-1.0, -0.55, 0.3), zoom=1.0, frame=frame)


if __name__ == "__main__":
    main()
