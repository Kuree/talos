#!/usr/bin/env python3
"""Check or apply LLVM clang-format only on changed C/C++ lines.

Supports staged changes (for git pre-commit hooks) and commit ranges (for CI).
Never formats SystemVerilog (.sv/.svh), TableGen (.td), or MLIR (.mlir) files.
"""

from __future__ import annotations

import argparse
import difflib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

CPP_EXTENSIONS = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx"}
EXCLUDED_PREFIXES = ("third_party/", "external/")
ZERO_SHA = "0" * 40
HUNK_RE = re.compile(r"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@")
LLVM_VERSION_RE = re.compile(r'^set\(TALOS_LLVM_VERSION\s+"([0-9.]+)"\)', re.M)


def run_git(repo: Path, args: list[str], *, check: bool = True) -> str:
    proc = subprocess.run(
        ["git", "-C", str(repo), *args],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    if check and proc.returncode != 0:
        raise RuntimeError(
            f"git {' '.join(args)} failed ({proc.returncode}): {proc.stderr.strip()}"
        )
    return proc.stdout


def expected_llvm_version(repo: Path) -> str | None:
    cmake_file = repo / "cmake/LLVMVersion.cmake"
    if not cmake_file.is_file():
        return None
    match = LLVM_VERSION_RE.search(cmake_file.read_text(encoding="utf-8"))
    return match.group(1) if match else None


def _clang_format_in_bin(bin_dir: Path) -> str | None:
    for name in ("clang-format", "clang-format.exe"):
        candidate = bin_dir / name
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return str(candidate)
    return None


def _clang_format_from_cmake_cache(repo: Path) -> str | None:
    cache = repo / "build/CMakeCache.txt"
    if not cache.is_file():
        return None
    values: dict[str, str] = {}
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("#") or line.startswith("//") or "=" not in line:
            continue
        key_type, val = line.split("=", 1)
        key = key_type.split(":", 1)[0]
        if key in {"TALOS_LLVM_INSTALL_DIR", "LLVM_TOOLS_BINARY_DIR", "LLVM_DIR"}:
            values[key] = val.strip()
    if bin_dir := values.get("LLVM_TOOLS_BINARY_DIR"):
        if found := _clang_format_in_bin(Path(bin_dir)):
            return found
    if sdk_dir := values.get("TALOS_LLVM_INSTALL_DIR"):
        if found := _clang_format_in_bin(Path(sdk_dir) / "bin"):
            return found
    if llvm_dir := values.get("LLVM_DIR"):
        resolved = Path(llvm_dir).resolve()
        if len(resolved.parents) > 2:
            if found := _clang_format_in_bin(resolved.parents[2] / "bin"):
                return found
    return None


def _clang_format_in_sdk_root(sdk_root: Path, version: str | None) -> str | None:
    if not sdk_root.is_dir():
        return None
    patterns = (
        [f"LLVM-{version}-*/bin/clang-format*"] if version else []
    ) + ["LLVM-*/bin/clang-format*"]
    for pattern in patterns:
        for candidate in sorted(sdk_root.glob(pattern)):
            if candidate.name in {"clang-format", "clang-format.exe"} and os.access(
                candidate, os.X_OK
            ):
                return str(candidate)
    return None


def find_clang_format(repo: Path, explicit: str | None) -> str | None:
    if explicit:
        return explicit if Path(explicit).is_file() or shutil.which(explicit) else None
    env_bin = os.environ.get("CLANG_FORMAT")
    if env_bin and (Path(env_bin).is_file() or shutil.which(env_bin)):
        return env_bin
    env_sdk = os.environ.get("TALOS_LLVM_INSTALL_DIR")
    if env_sdk:
        if found := _clang_format_in_bin(Path(env_sdk) / "bin"):
            return found
    version = expected_llvm_version(repo)
    if found := _clang_format_from_cmake_cache(repo):
        return found
    if found := _clang_format_in_sdk_root(repo / "build/llvm-mlir", version):
        return found
    common_raw = run_git(
        repo, ["rev-parse", "--git-common-dir"], check=False
    ).strip()
    if common_raw:
        common_dir = Path(common_raw)
        if not common_dir.is_absolute():
            common_dir = (repo / common_dir).resolve()
        common_root = common_dir.parent
        if common_root.resolve() != repo.resolve():
            if found := _clang_format_from_cmake_cache(common_root):
                return found
            if found := _clang_format_in_sdk_root(
                common_root / "build/llvm-mlir", version
            ):
                return found
    candidates = []
    if version:
        major = version.split(".")[0]
        candidates.append(f"clang-format-{major}")
    candidates.append("clang-format")
    for name in candidates:
        found = shutil.which(name)
        if found:
            return found
    return None


def is_checked_cpp(path: str) -> bool:
    if any(path.startswith(prefix) for prefix in EXCLUDED_PREFIXES):
        return False
    parts = Path(path).parts
    if any(part == "build" or part.startswith("build-") for part in parts):
        return False
    return Path(path).suffix.lower() in CPP_EXTENSIONS


def parse_changed_lines(diff_text: str) -> dict[str, list[tuple[int, int]]]:
    changed: dict[str, list[tuple[int, int]]] = {}
    current_file: str | None = None
    old_remaining = 0
    new_remaining = 0
    for line in diff_text.splitlines():
        if old_remaining > 0 or new_remaining > 0:
            if line.startswith(" "):
                old_remaining = max(0, old_remaining - 1)
                new_remaining = max(0, new_remaining - 1)
            elif line.startswith("-"):
                old_remaining = max(0, old_remaining - 1)
            elif line.startswith("+"):
                new_remaining = max(0, new_remaining - 1)
            elif line.startswith("\\"):
                pass
            else:
                old_remaining = 0
                new_remaining = 0
            if (
                old_remaining > 0
                or new_remaining > 0
                or line[:1] in {" ", "-", "+", "\\"}
            ):
                continue
        if line.startswith("+++ "):
            target = line[4:].rstrip("\t")
            if target == "/dev/null":
                current_file = None
            else:
                if target.startswith("b/"):
                    target = target[2:]
                current_file = target if is_checked_cpp(target) else None
        elif current_file is not None and line.startswith("@@ "):
            match = HUNK_RE.match(line)
            if not match:
                continue
            old_remaining = int(match.group(2)) if match.group(2) is not None else 1
            start = int(match.group(3))
            new_remaining = int(match.group(4)) if match.group(4) is not None else 1
            if new_remaining == 0:
                continue
            changed.setdefault(current_file, []).append(
                (start, start + new_remaining - 1)
            )
    return changed


def format_content(
    clang_format: str,
    repo: Path,
    rel_path: str,
    content: bytes,
    ranges: list[tuple[int, int]],
) -> bytes:
    cmd = [
        clang_format,
        "--style=file",
        f"--assume-filename={repo / rel_path}",
    ]
    for start, end in ranges:
        cmd.append(f"--lines={start}:{end}")
    proc = subprocess.run(
        cmd,
        input=content,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        cwd=str(repo),
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"clang-format failed on {rel_path}: {proc.stderr.decode('utf-8', 'replace').strip()}"
        )
    return proc.stdout


def read_target_bytes(
    repo: Path, rel_path: str, *, staged: bool, head_ref: str | None
) -> bytes:
    if staged:
        proc = subprocess.run(
            ["git", "-C", str(repo), "show", f":{rel_path}"],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=True,
        )
        return proc.stdout
    if head_ref:
        proc = subprocess.run(
            ["git", "-C", str(repo), "show", f"{head_ref}:{rel_path}"],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=True,
        )
        return proc.stdout
    return (repo / rel_path).read_bytes()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--staged",
        action="store_true",
        help="Check or fix only staged hunks in the git index.",
    )
    mode.add_argument(
        "--base",
        help="Check or fix working-tree changes relative to this git revision.",
    )
    mode.add_argument(
        "--range",
        help="Check commit range BASE..HEAD (or single commit HEAD~1..HEAD).",
    )
    parser.add_argument(
        "--fix",
        action="store_true",
        help="Apply formatting fixes in place instead of only checking.",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="Exit non-zero with a diff if formatting changes are needed (default).",
    )
    parser.add_argument(
        "--clang-format",
        help="Explicit path to the clang-format binary.",
    )
    parser.add_argument(
        "--allow-missing",
        action="store_true",
        help="Exit 0 with a notice if clang-format cannot be found.",
    )
    parser.add_argument(
        "--repo",
        default=".",
        help="Repository root (defaults to current working directory).",
    )
    args = parser.parse_args()
    if args.fix and args.range:
        parser.error("--fix cannot be combined with --range")

    repo = Path(run_git(Path(args.repo), ["rev-parse", "--show-toplevel"]).strip())
    clang_format = find_clang_format(repo, args.clang_format)
    if not clang_format:
        msg = "clang-format not found (install clang-format or configure build/)"
        if args.allow_missing:
            print(f"clang-format: {msg}; skipping", file=sys.stderr)
            return 0
        print(f"clang-format: error: {msg}", file=sys.stderr)
        return 2

    diff_base = [
        "-c",
        "core.quotepath=false",
        "diff",
        "-U0",
        "--no-color",
        "--no-ext-diff",
        "--src-prefix=a/",
        "--dst-prefix=b/",
        "--diff-filter=ACMR",
    ]
    head_ref: str | None = None
    if args.staged:
        has_head = (
            subprocess.run(
                ["git", "-C", str(repo), "rev-parse", "--verify", "HEAD"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            ).returncode
            == 0
        )
        diff_args = [*diff_base, "--cached"]
        if not has_head:
            empty_tree = run_git(repo, ["hash-object", "-t", "tree", "/dev/null"]).strip()
            diff_args.append(empty_tree)
        diff_text = run_git(repo, diff_args)
    elif args.range:
        if "..." in args.range:
            left_ref, head_ref = args.range.split("...", 1)
            base_ref = run_git(repo, ["merge-base", left_ref, head_ref]).strip()
        elif ".." in args.range:
            base_ref, head_ref = args.range.split("..", 1)
        else:
            parser.error("--range must have the form BASE..HEAD or BASE...HEAD")
        if not base_ref or base_ref == ZERO_SHA:
            has_parent = (
                subprocess.run(
                    ["git", "-C", str(repo), "rev-parse", "--verify", f"{head_ref}~1"],
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                ).returncode
                == 0
            )
            if has_parent:
                base_ref = f"{head_ref}~1"
            else:
                base_ref = run_git(
                    repo, ["hash-object", "-t", "tree", "/dev/null"]
                ).strip()
        diff_text = run_git(repo, [*diff_base, base_ref, head_ref])
    else:
        base_ref = args.base or "HEAD"
        diff_text = run_git(repo, [*diff_base, base_ref])

    changed = parse_changed_lines(diff_text)
    if not changed:
        print("clang-format: no C/C++ changes to check")
        return 0

    unformatted: list[str] = []
    skipped_partial: list[str] = []
    for rel_path in sorted(changed):
        ranges = changed[rel_path]
        original = read_target_bytes(
            repo, rel_path, staged=args.staged, head_ref=head_ref
        )
        formatted = format_content(clang_format, repo, rel_path, original, ranges)
        if formatted == original:
            continue
        if args.fix:
            worktree_path = repo / rel_path
            if args.staged:
                has_unstaged = (
                    not worktree_path.is_file()
                    or subprocess.run(
                        ["git", "-C", str(repo), "diff", "--quiet", "--", rel_path],
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL,
                    ).returncode
                    != 0
                )
                if has_unstaged:
                    skipped_partial.append(rel_path)
                    continue
                worktree_bytes = worktree_path.read_bytes()
                formatted = format_content(
                    clang_format, repo, rel_path, worktree_bytes, ranges
                )
            worktree_path.write_bytes(formatted)
            if args.staged:
                run_git(repo, ["add", "--", rel_path])
            print(f"formatted {rel_path}")
        else:
            unformatted.append(rel_path)
            diff = difflib.unified_diff(
                original.decode("utf-8", "replace").splitlines(keepends=True),
                formatted.decode("utf-8", "replace").splitlines(keepends=True),
                fromfile=f"a/{rel_path}",
                tofile=f"b/{rel_path}",
            )
            sys.stdout.writelines(diff)

    if skipped_partial:
        print(
            "clang-format: skipped partially staged file(s) so unstaged edits "
            "are not overwritten: " + ", ".join(skipped_partial),
            file=sys.stderr,
        )
        return 1

    if unformatted:
        print(
            f"clang-format: {len(unformatted)} file(s) need formatting: "
            + ", ".join(unformatted),
            file=sys.stderr,
        )
        return 1

    print(f"clang-format: checked {len(changed)} C/C++ file(s), all formatted")
    return 0


if __name__ == "__main__":
    sys.exit(main())
