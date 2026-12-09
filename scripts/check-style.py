#!/usr/bin/env python3
"""Style, hygiene, mutable-global, and C++26 header gate for umber-shell."""

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DIRS = ["include", "src", "tests"]
EXTS = {".c", ".h", ".cpp"}
BANNER_RE = re.compile(r"(?:----|====|\*\*\*\*|####)")
FUNC_STATIC_LOCAL_RE = re.compile(r"^\s+static\s+(?!const\b)")
DOUBLE_UNDERSCORE_RE = re.compile(r"\bush__")
TYPEDEF_T_RE = re.compile(r"\btypedef\b.*\bush_[a-z0-9_]+_t\s*;")


def collect_sources() -> list[Path]:
    files: list[Path] = []
    for d in DIRS:
        base = ROOT / d
        if base.exists():
            files.extend(sorted(p for p in base.rglob("*") if p.suffix in EXTS))
    return files


def check_lexical_file(path: Path) -> list[str]:
    errors: list[str] = []
    text = path.read_text(encoding="utf-8")
    rel = path.relative_to(ROOT)

    if text and not text.endswith("\n"):
        errors.append(f"{rel}: missing trailing newline")

    lines = text.splitlines()
    is_public_header = rel.parts[0] == "include"
    seen_code_or_decl = False
    opening_block_used = False
    in_block_comment = False
    comment_run = 0
    comment_run_start = 0

    brace_depth = 0
    func_start = None
    in_func = False

    for idx, line in enumerate(lines, start=1):
        if "\t" in line:
            errors.append(f"{rel}:{idx}: tab character")
        if line.endswith(" "):
            errors.append(f"{rel}:{idx}: trailing whitespace")
        if len(line) > 120:
            errors.append(f"{rel}:{idx}: line exceeds 120 columns ({len(line)})")
        if DOUBLE_UNDERSCORE_RE.search(line):
            errors.append(f"{rel}:{idx}: reserved ush__ identifier")
        if TYPEDEF_T_RE.search(line):
            errors.append(f"{rel}:{idx}: disallowed _t typedef suffix")

        stripped = line.strip()
        is_comment_only = False
        if in_block_comment:
            is_comment_only = True
            if "*/" in stripped:
                in_block_comment = False
        elif stripped.startswith("//"):
            is_comment_only = True
        elif stripped.startswith("/*"):
            is_comment_only = True
            if "*/" not in stripped[2:]:
                in_block_comment = True

        if is_comment_only:
            if BANNER_RE.search(stripped):
                errors.append(f"{rel}:{idx}: ornamental comment banner")
            if comment_run == 0:
                comment_run_start = idx
            comment_run += 1
        else:
            if comment_run > 3:
                allowed_opening = is_public_header and not seen_code_or_decl and not opening_block_used
                if allowed_opening:
                    opening_block_used = True
                else:
                    errors.append(
                        f"{rel}:{comment_run_start}: comment run of {comment_run} lines exceeds limit of 3"
                    )
            comment_run = 0
            if stripped and not stripped.startswith("#ifndef") and not stripped.startswith("#define"):
                seen_code_or_decl = True

        if rel.parts[0] == "src":
            if in_func and FUNC_STATIC_LOCAL_RE.match(line):
                errors.append(f"{rel}:{idx}: writable function-local static variable")

            opens = line.count("{")
            closes = line.count("}")
            if (
                brace_depth == 0
                and opens > 0
                and not stripped.startswith(("typedef", "struct", "enum", "union", "static const"))
                and "=" not in stripped.split("{", 1)[0]
            ):
                if "(" in stripped or stripped.startswith(")"):
                    in_func = True
                    func_start = idx
            brace_depth += opens - closes
            if in_func and brace_depth == 0:
                func_len = idx - func_start + 1
                if func_len > 100:
                    errors.append(f"{rel}:{func_start}: function length {func_len} exceeds 100 lines")
                in_func = False
                func_start = None

    if comment_run > 3:
        errors.append(f"{rel}:{comment_run_start}: comment run of {comment_run} lines exceeds limit of 3")

    return errors


def check_clang_format(files: list[Path]) -> list[str]:
    cf = shutil.which("clang-format")
    if cf is None:
        return ["clang-format not found in PATH"]
    proc = subprocess.run(
        [cf, "--dry-run", "-Werror", *(str(p) for p in files)],
        cwd=ROOT,
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        out = (proc.stderr or proc.stdout).strip()
        return [f"clang-format check failed:\n{out}"]
    return []


def check_archives(archives: list[Path]) -> list[str]:
    errors: list[str] = []
    nm_bin = os.environ.get("NM", "nm")
    objdump_bin = shutil.which("objdump")

    for archive in archives:
        if not archive.is_file():
            errors.append(f"archive not found: {archive}")
            continue

        proc = subprocess.run([nm_bin, "--defined-only", str(archive)], capture_output=True, text=True, check=False)
        if proc.returncode != 0:
            errors.append(f"{nm_bin} failed on {archive}: {proc.stderr.strip()}")
            continue

        # Collect symbols in .data.rel.ro so read-only relocated vtables are not misclassified.
        relro_syms: set[tuple[str, str]] = set()
        if objdump_bin is not None:
            od = subprocess.run([objdump_bin, "-t", str(archive)], capture_output=True, text=True, check=False)
            cur_obj = ""
            for raw in od.stdout.splitlines():
                m = re.match(r"^([^:\s]+\.o):\s+file format", raw)
                if m:
                    cur_obj = m.group(1)
                    continue
                if ".data.rel.ro" in raw:
                    parts = raw.split()
                    if parts:
                        relro_syms.add((cur_obj, parts[-1]))

        current_obj = ""
        for raw_line in proc.stdout.splitlines():
            line = raw_line.strip()
            if not line:
                continue
            if line.endswith(":"):
                current_obj = line[:-1]
                continue
            parts = line.split()
            if len(parts) < 3:
                continue
            sym_type = parts[1]
            sym_name = parts[2]
            if sym_type in ("B", "b", "C", "G", "g", "S", "s"):
                errors.append(f"{archive} ({current_obj}): mutable static/global symbol '{sym_name}' ({sym_type})")
            elif sym_type in ("D", "d"):
                if (current_obj, sym_name) not in relro_syms:
                    errors.append(f"{archive} ({current_obj}): writable data symbol '{sym_name}' ({sym_type})")
            if sym_type in ("T", "R", "D", "B"):
                if not sym_name.startswith("ush_") or sym_name.startswith("ush__"):
                    errors.append(f"{archive} ({current_obj}): disallowed global export '{sym_name}' ({sym_type})")
    return errors


def check_cpp26_headers() -> list[str]:
    errors: list[str] = []
    headers = sorted((ROOT / "include" / "umber-shell").glob("*.h"))
    if not headers:
        return ["no public headers found under include/umber-shell/"]

    env = os.environ.copy()
    local_pc = str(Path.home() / ".local" / "lib" / "pkgconfig")
    env["PKG_CONFIG_PATH"] = f"{local_pc}:{env.get('PKG_CONFIG_PATH', '')}"
    pc = subprocess.run(
        ["pkg-config", "--cflags", "umber", "gishur", "sdl3"],
        capture_output=True,
        text=True,
        env=env,
        check=False,
    )
    dep_cflags = pc.stdout.split() if pc.returncode == 0 else [f"-I{Path.home() / '.local' / 'include'}"]

    snippet = "\n".join(f"#include <umber-shell/{h.name}>" for h in headers) + "\nint ush_cpp26_probe(void) { return 0; }\n"
    compilers = [c for c in ("g++", "clang++") if shutil.which(c) is not None]
    if not compilers:
        return ["neither g++ nor clang++ found for C++26 header check"]

    with tempfile.TemporaryDirectory() as tmpdir:
        src = Path(tmpdir) / "headers_cpp26.cpp"
        src.write_text(snippet, encoding="utf-8")
        for cxx in compilers:
            cmd = [
                cxx,
                "-std=c++26",
                "-Wall",
                "-Wextra",
                "-Wpedantic",
                "-Werror",
                f"-I{ROOT / 'include'}",
                *dep_cflags,
                "-fsyntax-only",
                str(src),
            ]
            proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
            if proc.returncode != 0:
                errors.append(f"C++26 header check failed under {cxx}:\n{proc.stderr.strip()}")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description="Run umber-shell style and hygiene gates.")
    parser.add_argument("--archives", nargs="*", default=[], help="Static archives to inspect via nm")
    args = parser.parse_args()

    files = collect_sources()
    all_errors: list[str] = []

    for path in files:
        all_errors.extend(check_lexical_file(path))
    all_errors.extend(check_clang_format(files))
    all_errors.extend(check_cpp26_headers())
    if args.archives:
        all_errors.extend(check_archives([Path(a) for a in args.archives]))

    if all_errors:
        for err in all_errors:
            print(f"STYLE ERROR: {err}", file=sys.stderr)
        return 1

    print(f"OK: style, format, C++26 headers, and symbol checks passed ({len(files)} source files, {len(args.archives)} archives)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
