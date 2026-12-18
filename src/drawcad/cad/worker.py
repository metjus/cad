"""Entry point of the CAD worker process.

    python -I -m drawcad.cad.worker --model model.py --out versions/0007
        [--params overrides.json] [--analysis analysis.json]
        [--views views.json] [--mesh] [--brep]
        [--export step=exports/part.step --export stl:fine=exports/part.stl]

The worker always writes <out>/result.json and exits with code 0, also when
model.py fails; the failure is described in result.json. A non-zero exit code
means the worker itself crashed or was killed (time limit).

result.json:
  {
    "ok": bool,                 # built, valid and (if --analysis) verified
    "stage": "load" | "build" | "validate" | "verify" | "export" | "done",
    "error": str | null,        # one-line message
    "traceback": str | null,    # only for errors raised inside model.py
    "params": [{name, value, dim}],
    "build": {"seconds", "bbox": {...}, "volume"} | null,
    "validity": {...} | null,
    "verify": {...} | null,
    "verify_summary": str | null,
    "mesh": {...} | null,
    "exports": {"step": "path", ...},
    "export_checks": {"step": {"ok", "problems", ...}, ...},   # round trip of each file
    "measurements": [{"spec": {...}, "value": float} | {"spec": {...}, "error": str}] | null,
    "views": [{view, id, model_size_mm, png, overlay?, coverage_pct?, mm_per_px?, ...}] | null
  }
"""

from __future__ import annotations

import argparse
import json
import sys
import time
import traceback
from pathlib import Path
from types import ModuleType

MODEL_MODULE_NAME = "drawcad_model"


class ModelError(RuntimeError):
    """model.py raised or broke the contract."""

    def __init__(self, message: str, tb: str | None = None):
        super().__init__(message)
        self.tb = tb


def _model_traceback(exc: BaseException, model_path: Path) -> str:
    """Traceback limited to frames inside model.py (what Claude needs to fix it)."""
    frames = [f for f in traceback.extract_tb(exc.__traceback__) if f.filename == str(model_path)]
    lines = traceback.format_list(frames) if frames else []
    lines += traceback.format_exception_only(type(exc), exc)
    return "".join(lines).rstrip()


def load_model(source: str, model_path: Path) -> ModuleType:
    from drawcad_kit import reset_features

    reset_features()
    module = ModuleType(MODEL_MODULE_NAME)
    module.__file__ = str(model_path)
    sys.modules[MODEL_MODULE_NAME] = module
    try:
        code = compile(source, str(model_path), "exec")
        exec(code, module.__dict__)  # noqa: S102 - running model.py is the purpose
    except SyntaxError as exc:
        raise ModelError(f"syntax error on line {exc.lineno}: {exc.msg}") from exc
    except Exception as exc:
        raise ModelError(
            f"model.py failed while loading: {type(exc).__name__}: {exc}",
            _model_traceback(exc, model_path),
        ) from exc
    if not callable(getattr(module, "build", None)):
        raise ModelError("model.py must define a function build() that returns the part")
    return module


def build_part(module: ModuleType, model_path: Path):
    from build123d import Shape

    try:
        part = module.build()
    except Exception as exc:
        raise ModelError(
            f"build() failed: {type(exc).__name__}: {exc}", _model_traceback(exc, model_path)
        ) from exc
    if hasattr(part, "part") and not isinstance(part, Shape):  # a BuildPart was returned
        part = part.part
    if not isinstance(part, Shape):
        raise ModelError(f"build() must return a build123d Part, got {type(part).__name__}")
    return part


def collect_checks(module: ModuleType) -> list[dict]:
    from drawcad_kit.check import Check

    checks = getattr(module, "CHECKS", None)
    if checks is None:
        raise ModelError("model.py must define CHECKS (a list of drawcad_kit.check declarations)")
    if not isinstance(checks, list | tuple) or not all(isinstance(c, Check) for c in checks):
        raise ModelError("CHECKS must be a list of drawcad_kit.check declarations")
    return [c.to_dict() for c in checks]


def _parse_export(spec: str) -> tuple[str, str, Path]:
    key, _, path = spec.partition("=")
    fmt, _, quality = key.partition(":")
    if not path:
        raise argparse.ArgumentTypeError(f"--export expects FORMAT[:QUALITY]=PATH, got {spec!r}")
    return fmt.lower(), quality or "standard", Path(path)


def run(args: argparse.Namespace) -> dict:
    from drawcad.cad.params import ParamsError, apply_overrides, parse_params
    from drawcad.export.exporters import ExportError

    result: dict = {
        "ok": False,
        "stage": "load",
        "error": None,
        "traceback": None,
        "params": [],
        "build": None,
        "validity": None,
        "verify": None,
        "verify_summary": None,
        "mesh": None,
        "exports": {},
    }
    model_path = Path(args.model).resolve()
    try:
        source = model_path.read_text(encoding="utf-8")
        if args.params:
            overrides = json.loads(Path(args.params).read_text(encoding="utf-8"))
            source = apply_overrides(source, overrides)
        result["params"] = [
            {"name": p.name, "value": p.value, "dim": p.dim} for p in parse_params(source)
        ]
        module = load_model(source, model_path)
        checks = collect_checks(module)

        result["stage"] = "build"
        start = time.perf_counter()
        part = build_part(module, model_path)
        bb = part.bounding_box(optimal=True)
        result["build"] = {
            "seconds": round(time.perf_counter() - start, 3),
            "bbox": {
                "min": [bb.min.X, bb.min.Y, bb.min.Z],
                "max": [bb.max.X, bb.max.Y, bb.max.Z],
                "size": [bb.size.X, bb.size.Y, bb.size.Z],
            },
            "volume": float(part.volume),
            "checks": checks,
        }

        result["stage"] = "validate"
        from drawcad.cad.validity import check_validity

        validity = check_validity(part)
        if not validity.ok:  # e.g. two solids that only touch, or a tiny gap OCCT can close
            from drawcad.cad.validity import heal

            healed, how = heal(part)
            if healed is not None:
                part, validity = healed, check_validity(healed)
                validity.healed = how
        result["validity"] = validity.to_dict()
        ok = validity.ok

        if args.analysis:
            result["stage"] = "verify"
            from drawcad.cad.verify import verify
            from drawcad.core.analysis_schema import load_analysis

            report = verify(part, checks, load_analysis(Path(args.analysis)))
            result["verify"] = report.to_dict()
            result["verify_summary"] = report.summary()
            ok = ok and report.ok

        if args.measure:
            from drawcad.cad.measure import MeasureError, measure_check

            specs = json.loads(Path(args.measure).read_text(encoding="utf-8"))
            result["measurements"] = []
            for spec in specs:
                try:
                    value = measure_check(part, spec)
                    result["measurements"].append({"spec": spec, "value": value})
                except (MeasureError, KeyError, TypeError, ValueError) as exc:
                    result["measurements"].append({"spec": spec, "error": str(exc)})

        out = Path(args.out)
        out.mkdir(parents=True, exist_ok=True)
        if args.views:
            from drawcad.cad.drawviews import draw_views

            specs = json.loads(Path(args.views).read_text(encoding="utf-8"))
            result["views"] = draw_views(part, specs, out / "views")
        if args.printability:
            from drawcad.cad.printability import DEFAULT_PRINTER_MM, MIN_WALL_MM, check_printability

            opts = json.loads(Path(args.printability).read_text(encoding="utf-8"))
            report = check_printability(
                part,
                tuple(opts.get("printer") or DEFAULT_PRINTER_MM),
                float(opts.get("min_wall") or MIN_WALL_MM),
            )
            result["printability"] = report.to_dict()
            (out / "printability.json").write_text(
                json.dumps(result["printability"], indent=2), encoding="utf-8"
            )
        if args.brep:
            from build123d import export_brep

            export_brep(part, out / "shape.brep")
        if args.mesh:
            from drawcad.cad.tessellate import tessellate
            from drawcad_kit import recorded_features

            result["mesh"] = tessellate(part, out, recorded_features())

        if args.export:
            result["stage"] = "export"
            from drawcad.export.exporters import export_checked

            result["export_checks"] = {}
            for fmt, quality, path in args.export:
                written, report = export_checked(part, fmt, path, quality)
                result["exports"][fmt] = str(written)
                result["export_checks"][fmt] = report

        result["stage"] = "done"
        result["ok"] = ok
    except ModelError as exc:
        result["error"] = str(exc)
        result["traceback"] = exc.tb
    except ParamsError as exc:
        result["error"] = f"parameter block: {exc}"
    except ExportError as exc:
        result["error"] = str(exc)
    except Exception as exc:  # anything else is a DrawCAD problem, keep full details
        result["error"] = f"{type(exc).__name__}: {exc}"
        result["traceback"] = traceback.format_exc()
    return result


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="drawcad.cad.worker")
    parser.add_argument("--model", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--params")
    parser.add_argument("--analysis")
    parser.add_argument("--measure", help="JSON file with a list of measurement specs")
    parser.add_argument("--views", help="JSON file with a list of 2D view specs (drawviews)")
    parser.add_argument("--printability", help="JSON file with printer volume and min. wall")
    parser.add_argument("--mesh", action="store_true")
    parser.add_argument("--brep", action="store_true")
    parser.add_argument("--export", action="append", type=_parse_export, default=[])
    args = parser.parse_args(argv)

    result = run(args)
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
