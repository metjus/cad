"""Shaded offscreen images of a built version, for Claude (render_views) and reports.

Uses the same mesh and colours as the 3D viewer, without a window. View
directions follow drawcad.cad.drawviews.VIEW_DIRECTIONS.
"""

from __future__ import annotations

from pathlib import Path

from drawcad.cad.drawviews import VIEW_DIRECTIONS

SIZE = (900, 700)


def render_views(
    version_dir: Path,
    out_dir: Path,
    views: list[str],
    estimated_features: set[str] | None = None,
) -> list[Path]:
    import vtkmodules.vtkRenderingOpenGL2  # noqa: F401 - registers the OpenGL backend
    from vtkmodules.vtkIOImage import vtkPNGWriter
    from vtkmodules.vtkRenderingCore import (
        vtkActor,
        vtkLightKit,
        vtkPolyDataMapper,
        vtkRenderer,
        vtkRenderWindow,
        vtkWindowToImageFilter,
    )

    from drawcad.viewer.mesh import load_version

    unknown = [v for v in views if v not in VIEW_DIRECTIONS]
    if unknown:
        raise ValueError(f"unknown views: {', '.join(unknown)}")
    model = load_version(version_dir, estimated_features)
    out_dir.mkdir(parents=True, exist_ok=True)

    renderer = vtkRenderer()
    renderer.SetBackground(1, 1, 1)
    vtkLightKit().AddLightsToRenderer(renderer)
    mapper = vtkPolyDataMapper()
    mapper.SetInputData(model.polydata)
    actor = vtkActor()
    actor.SetMapper(mapper)
    prop = actor.GetProperty()
    prop.SetAmbient(0.25)
    prop.SetDiffuse(0.75)
    prop.SetSpecular(0.15)
    renderer.AddActor(actor)
    edge_mapper = vtkPolyDataMapper()
    edge_mapper.SetInputData(model.edges)
    edge_mapper.SetResolveCoincidentTopologyToPolygonOffset()
    edges = vtkActor()
    edges.SetMapper(edge_mapper)
    edges.GetProperty().SetColor(0.15, 0.17, 0.2)
    edges.GetProperty().SetLineWidth(1.5)
    edges.GetProperty().LightingOff()
    renderer.AddActor(edges)

    window = vtkRenderWindow()
    window.SetOffScreenRendering(1)
    window.SetSize(*SIZE)
    window.AddRenderer(renderer)

    x0, x1, y0, y1, z0, z1 = model.bounds
    centre = ((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2)
    paths = []
    for name in views:
        direction, up = VIEW_DIRECTIONS[name]
        camera = renderer.GetActiveCamera()
        camera.SetFocalPoint(*centre)
        camera.SetPosition(*(c + d for c, d in zip(centre, direction, strict=True)))
        camera.SetViewUp(*up)
        camera.ParallelProjectionOn()
        renderer.ResetCamera()
        camera.Zoom(1.3)
        renderer.ResetCameraClippingRange()
        window.Render()
        grab = vtkWindowToImageFilter()
        grab.SetInput(window)
        grab.ReadFrontBufferOff()
        grab.Update()
        writer = vtkPNGWriter()
        path = out_dir / f"render-{name}.png"
        writer.SetFileName(str(path))
        writer.SetInputConnection(grab.GetOutputPort())
        writer.Write()
        paths.append(path)
    window.Finalize()
    return paths


def render_views_isolated(
    version_dir: Path,
    out_dir: Path,
    views: list[str],
    python: str | None = None,
    timeout_s: float = 60.0,
) -> list[Path]:
    """render_views in a child process.

    OpenGL can crash the whole process on machines without a usable driver
    (remote desktop, some VMs); the MCP server must survive that.
    """
    import subprocess
    import sys

    cmd = [
        python or sys.executable,
        "-I",
        "-X",
        "utf8",
        "-m",
        "drawcad.viewer.render",
        str(version_dir),
        str(out_dir),
        *views,
    ]
    flags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    try:
        proc = subprocess.run(
            cmd,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout_s,
            creationflags=flags,
        )
    except subprocess.TimeoutExpired as exc:
        raise RuntimeError("rendering did not finish in time") from exc
    paths = [out_dir / f"render-{v}.png" for v in views]
    if proc.returncode != 0 or not all(p.exists() for p in paths):
        last = (proc.stderr.strip().splitlines() or [f"exit code {proc.returncode}"])[-1]
        raise RuntimeError(f"OpenGL rendering failed ({last})")
    return paths


if __name__ == "__main__":
    import sys

    render_views(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3:])
