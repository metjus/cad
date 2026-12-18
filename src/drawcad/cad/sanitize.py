"""Clean and check a model.py before it is saved (both AIs make the same small mistakes).

clean_model_source() repairs what can be repaired without changing the meaning:

- a Markdown code fence around the code (```python ... ```)
- a byte order mark, Windows line ends, tabs used for indentation
- typographic characters outside string literals and comments: curly quotes,
  the Unicode minus sign, non-breaking and zero-width spaces, the multiplication sign
- a missing `from build123d import *` or `from drawcad_kit import check, feature`

check_model_source() then rejects what must be fixed by the AI, with a message
that says exactly what and where:

- syntax errors (with the offending line)
- imports other than build123d, drawcad_kit, math, typing, dataclasses, itertools,
  functools, enum, copy, numpy, OCP (the model must not touch files, the network or
  other processes; it only builds geometry)
- calls of open, exec, eval, compile, __import__, input, breakpoint
- build() missing, not a function, or with required arguments
- CHECKS missing, or not a list at top level
- dimension ids used twice in CHECKS, or unknown to analysis.json
"""

from __future__ import annotations

import ast
import io
import re
import tokenize
from dataclasses import dataclass, field

ALLOWED_IMPORTS = {
    "build123d",
    "drawcad_kit",
    "math",
    "typing",
    "dataclasses",
    "itertools",
    "functools",
    "enum",
    "copy",
    "numpy",
    "OCP",
    "__future__",
}
FORBIDDEN_CALLS = {"open", "exec", "eval", "compile", "__import__", "input", "breakpoint"}
FORBIDDEN_ATTRS = {"system", "popen", "remove", "unlink", "rmtree", "write_text", "write_bytes"}

_CODE_CHAR_FIXES = {
    "‘": "'",
    "’": "'",
    "“": '"',
    "”": '"',
    "−": "-",  # minus sign
    "–": "-",  # en dash
    "×": "*",  # multiplication sign
    " ": " ",  # no-break space
    " ": " ",
    "​": "",  # zero-width space
    "﻿": "",
}
_FENCE = re.compile(r"```[ \t]*(?:python|py)?[ \t]*\n(.*?)\n[ \t]*```", re.DOTALL | re.IGNORECASE)


class ModelSourceError(ValueError):
    """model.py must be fixed by the AI; the message says what."""


@dataclass
class CleanResult:
    source: str
    fixes: list[str] = field(default_factory=list)


def _strip_fence(source: str) -> tuple[str, bool]:
    if "```" not in source:
        return source, False
    blocks = _FENCE.findall(source)
    if not blocks:
        return source.replace("```python", "").replace("```", ""), True
    best = max(blocks, key=lambda b: ("def build" in b, len(b)))
    return best, True


def _fix_code_chars(source: str) -> tuple[str, int]:
    """Replace typographic characters, but only outside strings and comments."""
    try:
        tokens = list(tokenize.generate_tokens(io.StringIO(source).readline))
    except (tokenize.TokenError, IndentationError, SyntaxError):
        tokens = None
    if tokens is None:  # cannot tokenize (maybe because of the characters): fix everywhere
        count = sum(source.count(k) for k in _CODE_CHAR_FIXES)
        for bad, good in _CODE_CHAR_FIXES.items():
            source = source.replace(bad, good)
        return source, count
    lines = source.splitlines(keepends=True)
    protected: list[tuple[tuple[int, int], tuple[int, int]]] = [
        (t.start, t.end)
        for t in tokens
        if t.type in (tokenize.STRING, tokenize.COMMENT)
        or t.type == getattr(tokenize, "FSTRING_MIDDLE", -1)
    ]

    def inside(row: int, col: int) -> bool:
        return any((r0, c0) <= (row, col) < (r1, c1) for (r0, c0), (r1, c1) in protected)

    count = 0
    out = []
    for row, line in enumerate(lines, start=1):
        if not any(ch in line for ch in _CODE_CHAR_FIXES):
            out.append(line)
            continue
        chars = []
        for col, ch in enumerate(line):
            if ch in _CODE_CHAR_FIXES and not inside(row, col):
                chars.append(_CODE_CHAR_FIXES[ch])
                count += 1
            else:
                chars.append(ch)
        out.append("".join(chars))
    return "".join(out), count


def clean_model_source(source: str) -> CleanResult:
    fixes: list[str] = []
    if not isinstance(source, str):
        raise ModelSourceError("model.py must be text (Python source code)")
    source = source.removeprefix("﻿")
    if "\r" in source:
        source = source.replace("\r\n", "\n").replace("\r", "\n")
    source, fenced = _strip_fence(source)
    if fenced:
        fixes.append("removed the Markdown code fence")
    if "\t" in source:
        source = re.sub(r"^[ \t]+", lambda m: m.group(0).replace("\t", "    "), source, flags=re.M)
        fixes.append("replaced tab indentation with spaces")
    source, n = _fix_code_chars(source)
    if n:
        fixes.append(f"replaced {n} typographic character(s) in the code (quotes, minus, x)")

    has_b3d = re.search(r"^\s*(from\s+build123d\s+import|import\s+build123d)", source, re.M)
    if not has_b3d:
        source = "from build123d import *\n" + source
        fixes.append("added 'from build123d import *'")
    needs = [n for n, mark in (("check", "check."), ("feature", "feature(")) if mark in source]
    has_kit = re.search(r"^\s*(from\s+drawcad_kit\s+import|import\s+drawcad_kit)", source, re.M)
    if not has_kit and ("check." in source or "feature(" in source):
        names = ", ".join(needs)
        lines = source.split("\n")
        insert_at = next(
            (i + 1 for i, line in enumerate(lines) if re.match(r"\s*from\s+build123d", line)), 0
        )
        lines.insert(insert_at, f"from drawcad_kit import {names}")
        source = "\n".join(lines)
        fixes.append(f"added 'from drawcad_kit import {names}'")
    source = source.rstrip() + "\n"
    return CleanResult(source, fixes)


def _syntax_message(source: str, exc: SyntaxError) -> str:
    line = (source.splitlines() or [""])[max(0, (exc.lineno or 1) - 1)] if exc.lineno else ""
    where = f"line {exc.lineno}" if exc.lineno else "unknown line"
    text = f"syntax error on {where}: {exc.msg}"
    if line.strip():
        text += f"\n    {line.strip()}"
    return text


def check_model_source(source: str, known_dims: set[str] | None = None) -> list[str]:
    """Raise ModelSourceError for anything the AI must fix; return warnings."""
    try:
        tree = ast.parse(source)
    except SyntaxError as exc:
        raise ModelSourceError(_syntax_message(source, exc)) from exc

    problems: list[str] = []
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            for alias in node.names:
                if alias.name.split(".")[0] not in ALLOWED_IMPORTS:
                    problems.append(f"line {node.lineno}: import of '{alias.name}' is not allowed")
        elif isinstance(node, ast.ImportFrom):
            mod = (node.module or "").split(".")[0]
            if node.level or mod not in ALLOWED_IMPORTS:
                problems.append(f"line {node.lineno}: import from '{node.module}' is not allowed")
        elif isinstance(node, ast.Call):
            fn = node.func
            if isinstance(fn, ast.Name) and fn.id in FORBIDDEN_CALLS:
                problems.append(f"line {node.lineno}: calling {fn.id}() is not allowed")
            if isinstance(fn, ast.Attribute) and fn.attr in FORBIDDEN_ATTRS:
                problems.append(f"line {node.lineno}: calling .{fn.attr}() is not allowed")
    if problems:
        raise ModelSourceError(
            "model.py may only build geometry (allowed imports: "
            + ", ".join(sorted(ALLOWED_IMPORTS - {"__future__"}))
            + "):\n- "
            + "\n- ".join(problems[:15])
        )

    top = {n.name: n for n in tree.body if isinstance(n, ast.FunctionDef)}
    build = top.get("build")
    if build is None:
        raise ModelSourceError(
            "model.py must define a top-level function build() returning the part"
        )
    required = len(build.args.args) - len(build.args.defaults)
    if required > 0 or any(d is None for d in build.args.kw_defaults):
        raise ModelSourceError("build() must not have required arguments")
    if not any(isinstance(n, ast.Return) and n.value is not None for n in ast.walk(build)):
        raise ModelSourceError("build() must return the part (for example `return p.part`)")

    checks_node = None
    for node in tree.body:
        targets = []
        if isinstance(node, ast.Assign):
            targets = [t.id for t in node.targets if isinstance(t, ast.Name)]
        elif isinstance(node, ast.AnnAssign) and isinstance(node.target, ast.Name):
            targets = [node.target.id]
        if "CHECKS" in targets:
            checks_node = node.value
    if checks_node is None:
        raise ModelSourceError(
            "model.py must define CHECKS = [...] at top level (one check per dimension)"
        )
    if not isinstance(checks_node, ast.List | ast.Tuple | ast.ListComp | ast.BinOp | ast.Call):
        raise ModelSourceError("CHECKS must be a list of drawcad_kit.check declarations")

    warnings: list[str] = []
    dims: list[str] = []
    if isinstance(checks_node, ast.List | ast.Tuple):
        for item in checks_node.elts:
            if (
                isinstance(item, ast.Call)
                and item.args
                and isinstance(item.args[0], ast.Constant)
                and isinstance(item.args[0].value, str)
            ):
                dims.append(item.args[0].value)
    dupes = sorted({d for d in dims if dims.count(d) > 1})
    if dupes:
        raise ModelSourceError(
            f"CHECKS checks {', '.join(dupes)} more than once; keep one check per dimension"
        )
    if known_dims is not None:
        unknown = sorted(set(dims) - known_dims)
        if unknown:
            raise ModelSourceError(
                f"CHECKS refers to dimensions that are not in analysis.json: {', '.join(unknown)}"
            )
        missing = sorted(known_dims - set(dims), key=_dim_key)
        if missing and dims:
            warnings.append(
                "CHECKS has no entry yet for "
                + ", ".join(missing)
                + " (verify fails until every dimension has a check or check.unverifiable)"
            )
    return warnings


def _dim_key(dim: str) -> tuple[str, int]:
    m = re.match(r"([A-Za-z]*)(\d+)", dim)
    return (m.group(1), int(m.group(2))) if m else (dim, 0)
