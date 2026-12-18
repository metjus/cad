# DrawCAD

<img src="docs/logo.png" width="96" align="right" alt="DrawCAD logo">

Windows desktop app that turns a technical drawing (or a photo) into an exact,
parametric 3D model. The modelling is done by an AI assistant you already pay for,
through its official command line tool and your subscription login. The app never
calls an AI API and never uses an API key.

| AI | Tool | Sign-in | Default model |
|---|---|---|---|
| Claude | Claude Code (`claude -p`) | Claude Pro, Max, Team, Enterprise | `opus` |
| ChatGPT | Codex CLI (`codex exec`) | ChatGPT Plus, Pro, Business, Edu, Enterprise | `gpt-6.3-astra` |

Choose the AI in Settings (or click the AI badge at the top right); each AI keeps its own
model and reasoning effort. A project can switch AI: the new one starts a fresh session and
reads the analysis and model first.

Settings also show whether each AI is signed in (with Sign in and Test connection), and hold
the units shown (mm or inch), the default general tolerance, the default export format and
mesh quality, update checks, a light or dark look and the text size. **Export log** in the
header saves one zip with everything needed to look into a problem. To point out a mistake
in a finished model, tick "This is a mistake in the model" in the chat, describe where, and
attach a picture or the current 3D view: the AI checks it against the drawing before it
changes anything.

Status: **0.4.0, phases 1 to 3 done.**

- Phase 1: drawing to verified model, viewer, STEP/STL, installer.
- Phase 2: overlay of the model on the drawing, editable dimension table, chat changes,
  independent check, live preview.
- Phase 3 (0.4.0): ChatGPT support, photo mode, 3MF/OBJ/GLB export, 3D print check,
  version history with restore, new look and logo.

### How DrawCAD keeps the models free of errors

1. Every `model.py` the AI sends is cleaned (Markdown fences, typographic quotes and
   minus signs, tabs, missing imports) and checked before it is saved: syntax, the
   parameter block, `build()`, one `CHECKS` entry per dimension, and only geometry code
   (no file, network or process access).
2. Every build checks the solid: one valid closed body with positive volume, plus warnings
   for slivers and tiny edges (features that miss each other by a hair). Touching bodies or
   small tolerance problems are healed automatically only when the volume stays the same.
3. Every dimension of the drawing is measured on the solid (max. 0.01 mm). The app repeats
   this check itself after the AI finishes and sends failures back with the traceback and a
   hint for the likely cause (up to 3 repair rounds).
4. Only a verified version can be exported, and every exported file is read back:
   STEP must re-import as one valid solid with the same volume; STL, 3MF, OBJ and GLB must be
   watertight, consistently oriented and enclose the solid's volume. A file that fails is
   deleted, never handed over.

## Architecture

Full design (in Slovak): [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

| Module | Purpose |
|---|---|
| `src/drawcad/ui` | PySide6 windows and widgets, English UI, no logic |
| `src/drawcad/core` | workflow state machine, project folder, versions, `analysis.json` schema |
| `src/drawcad/agent_runner` | starts and parses `claude -p` (stream-json) and `codex exec --json`; replaceable |
| `src/drawcad/agent_tools` | MCP server `drawcad` that Claude Code uses to write and check the model |
| `src/drawcad/cad` | CAD worker process, parameters, measuring, verification, ISO standards |
| `src/drawcad/viewer` | VTK 3D viewer |
| `src/drawcad/export` | STEP, STL, 3MF, OBJ, GLB, each checked after writing |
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
