"""Read and rewrite the parameter block of model.py.

The block is delimited by two marker comments:

    # === PARAMETERS (mm) ===
    LENGTH = 120.0          # [D1] overall length
    ...
    # === END PARAMETERS ===

Inside it only assignments of a numeric literal to an UPPER_CASE name are
allowed. A trailing comment may tag the parameter with a dimension id in
square brackets. The block is parsed with `ast`, so rewriting a value never
touches anything else in the file.
"""

from __future__ import annotations

import ast
import io
import re
import tokenize
from dataclasses import dataclass

START_MARKER = re.compile(r"^#\s*===\s*PARAMETERS\b.*===\s*$")
END_MARKER = re.compile(r"^#\s*===\s*END PARAMETERS\s*===\s*$")
NAME_RE = re.compile(r"^[A-Z][A-Z0-9_]*$")
DIM_TAG_RE = re.compile(r"\[(D\d+)\]")


class ParamsError(ValueError):
    """model.py does not follow the parameter block contract."""


@dataclass(frozen=True)
class Param:
    name: str
    value: float
    dim: str | None
    comment: str
    line: int  # 1-based
    col: int  # 0-based start of the literal
    end_col: int  # 0-based end of the literal


def _block_lines(lines: list[str]) -> tuple[int, int]:
    start = end = None
    for i, line in enumerate(lines):
        stripped = line.strip()
        if START_MARKER.match(stripped):
            if start is not None:
                raise ParamsError("the PARAMETERS marker appears more than once")
            start = i
        elif END_MARKER.match(stripped):
            if end is not None:
                raise ParamsError("the END PARAMETERS marker appears more than once")
            end = i
    if start is None or end is None:
        raise ParamsError(
            "parameter block not found: add '# === PARAMETERS (mm) ===' "
            "and '# === END PARAMETERS ===' lines"
        )
    if end < start:
        raise ParamsError("END PARAMETERS comes before PARAMETERS")
    return start, end


def _comments(source: str) -> dict[int, str]:
    result: dict[int, str] = {}
    for tok in tokenize.generate_tokens(io.StringIO(source).readline):
        if tok.type == tokenize.COMMENT:
            result[tok.start[0]] = tok.string.lstrip("#").strip()
    return result


def _literal_value(node: ast.expr) -> float | None:
    if isinstance(node, ast.Constant) and type(node.value) in (int, float):
        return float(node.value)
    if (
        isinstance(node, ast.UnaryOp)
        and isinstance(node.op, ast.USub)
        and isinstance(node.operand, ast.Constant)
        and type(node.operand.value) in (int, float)
    ):
        return -float(node.operand.value)
    return None


def parse_params(source: str) -> list[Param]:
    """Return the parameters in the block, in file order."""
    lines = source.splitlines()
    start, end = _block_lines(lines)
    try:
        tree = ast.parse(source)
    except SyntaxError as exc:
        raise ParamsError(f"model.py has a syntax error on line {exc.lineno}: {exc.msg}") from exc
    comments = _comments(source)

    params: list[Param] = []
    names: set[str] = set()
    for node in tree.body:
        line = node.lineno - 1
        if not (start < line < end):
            continue
        if not isinstance(node, ast.Assign) or len(node.targets) != 1:
            raise ParamsError(f"line {node.lineno}: only 'NAME = number' is allowed in the block")
        target = node.targets[0]
        if not isinstance(target, ast.Name) or not NAME_RE.match(target.id):
            raise ParamsError(f"line {node.lineno}: parameter names must be UPPER_CASE")
        value = _literal_value(node.value)
        if value is None:
            raise ParamsError(
                f"line {node.lineno}: {target.id} must be a plain number; "
                "put derived values below the block"
            )
        if node.end_lineno != node.lineno:
            raise ParamsError(f"line {node.lineno}: a parameter must fit on one line")
        if target.id in names:
            raise ParamsError(f"line {node.lineno}: {target.id} is assigned twice")
        names.add(target.id)
        comment = comments.get(node.lineno, "")
        tag = DIM_TAG_RE.search(comment)
        params.append(
            Param(
                name=target.id,
                value=value,
                dim=tag.group(1) if tag else None,
                comment=comment,
                line=node.lineno,
                col=node.value.col_offset,
                end_col=node.value.end_col_offset,
            )
        )
    dims = [p.dim for p in params if p.dim]
    duplicates = sorted({d for d in dims if dims.count(d) > 1})
    if duplicates:
        raise ParamsError(f"dimension ids tagged more than once: {', '.join(duplicates)}")
    return params


def _format_number(value: float) -> str:
    text = repr(float(value))
    return text


def apply_overrides(source: str, overrides: dict[str, float]) -> str:
    """Return source with new values for the given parameters.

    Keys are parameter names or dimension ids (D1, D2 ...).
    """
    params = parse_params(source)
    by_name = {p.name: p for p in params}
    by_dim = {p.dim: p for p in params if p.dim}
    targets: dict[int, tuple[Param, float]] = {}
    for key, value in overrides.items():
        param = by_name.get(key) or by_dim.get(key)
        if param is None:
            raise ParamsError(f"unknown parameter or dimension id: {key}")
        targets[param.line] = (param, float(value))

    lines = source.splitlines(keepends=True)
    for line_no, (param, value) in targets.items():
        line = lines[line_no - 1]
        # ast column offsets are in UTF-8 bytes
        raw = line.encode("utf-8")
        new = raw[: param.col] + _format_number(value).encode() + raw[param.end_col :]
        lines[line_no - 1] = new.decode("utf-8")
    result = "".join(lines)
    parse_params(result)  # must still be valid
    return result
