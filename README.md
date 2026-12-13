# DrawCAD

Windows desktop app that turns a technical drawing into an exact, parametric
3D model. The modelling is done by the locally installed Claude Code CLI
(`claude -p`), signed in with the user's Claude subscription. The app never
calls the Anthropic API and never uses an API key.

Status: **phase 2.** Phase 1 (drawing to verified model, viewer, STEP/STL,
installer) is done. Phase 2 adds:

- `draw_views`: 2D views with hidden lines in the drawing's projection, drawn over
  the drawing's own view region, with a proportion check; Claude uses it after
  verification, and the user sees it with "Compare with drawing".
- `render_views`: shaded images of the model for Claude.
- Editable dimension table: change a value, "Apply changes" rewrites the
  parameter and rebuilds and verifies without Claude; derived dimensions follow.
  A change that breaks the solid is undone.
- Changes in words ("Ask Claude for a change") and "Fix with Claude".
- Optional independent check: a separate Claude session that sees only the
  drawing and the model's views (not `model.py`) and reports differences.
- "Live preview" switch: update the 3D view after every build, or only at the end.

## Architecture

Full design (in Slovak): [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

| Module | Purpose |
|---|---|
| `src/drawcad/ui` | PySide6 windows and widgets, English UI, no logic |
| `src/drawcad/core` | workflow state machine, project folder, versions, `analysis.json` schema |
| `src/drawcad/agent_runner` | starts and parses `claude -p` (stream-json); replaceable |
| `src/drawcad/agent_tools` | MCP server `drawcad` that Claude Code uses to write and check the model |
| `src/drawcad/cad` | CAD worker process, parameters, measuring, verification, ISO standards |
| `src/drawcad/viewer` | VTK 3D viewer |
| `src/drawcad/export` | STEP, STL (later 3MF, OBJ, GLB) |
| `src/drawcad_kit` | small library imported by generated `model.py` files |

The flow: drawing → `analysis.json` (dimension table, features, missing data)
→ user resolves missing data → Claude writes `model.py` feature by feature →
an independent verifier measures the solid against the dimension table
(max. deviation 0.01 mm) → viewer and export.

## Development

Requirements: Python 3.12, [uv](https://docs.astral.sh/uv/).

```bash
uv venv -p 3.12
uv pip install -e ".[dev]"
uv run pytest
uv run ruff check src tests
```

Run the CAD worker on a model by hand:

```bash
python -I -m drawcad.cad.worker --model tests/fixtures/bracket/model.py \
    --analysis tests/fixtures/bracket/analysis.json --out out --mesh \
    --export step=out/part.step --export stl:fine=out/part.stl
```

`out/result.json` then holds the build, validity and verification results.

## Writing a model.py

See `tests/fixtures/bracket/model.py`. Rules:

- all dimensions are named UPPER_CASE numbers between `# === PARAMETERS (mm) ===`
  and `# === END PARAMETERS ===`, tagged with their dimension id, e.g. `# [D4]`
- `build()` returns the part
- `CHECKS` tells the verifier where to measure each dimension of `analysis.json`

## Updates and releases

Installed copies of DrawCAD check GitHub Releases at start-up (and on "Check for updates"
in the status bar). When a newer version exists, a bar offers "Update now". If the
bundled libraries are unchanged (same runtime fingerprint), the app downloads only its
own wheel (~1 MB), swaps the `drawcad` and `drawcad_kit` packages and restarts. Otherwise
it downloads the installer, which installs over the current version without questions
(progress window only) and starts DrawCAD again. Projects and settings are kept.

To publish a version: raise `__version__` in `src/drawcad/__init__.py` and merge. Then
run the "Windows installer" workflow on `main` with "release" ticked (or push the tag
`vX.Y.Z`, which must match). It builds the installer and creates the release.
