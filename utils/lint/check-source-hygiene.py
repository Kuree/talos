#!/usr/bin/env python3
"""Enforce compiler source hygiene and ratcheted MLIR layering rules.

Checks compiler sources under include/, lib/, and tools/:
- No `using namespace` directives in headers.
- No `#include` placed before a file's `//===` header banner.
- No internal campaign milestone tags (`two-tier B<N>/P<N>/V<N>/Q<N>`) in comments.
- No `#include` reaching into private `runtime/lib/` headers.
- No new raw `"talos.*"` attribute string literals outside the legacy ratchet.
- No new CMake layering regressions (such as dead/forbidden dialect links).
"""

from pathlib import Path
import re
import sys

source = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(".")

USING_NS_RE = re.compile(r"^\s*using\s+namespace\b")
MLIR_OPTRAIT_NS_RE = re.compile(r"^\s*namespace\s+mlir::OpTrait\b")
PASS_WRAPPER_RE = re.compile(r"\bPassWrapper\b")
MILESTONE_RE = re.compile(r"\btwo-tier\s+[BPVQ]\d+[a-z]?\b", re.IGNORECASE)
PRIVATE_RUNTIME_INCLUDE_RE = re.compile(
    r'^\s*#\s*include\s*[<"].*runtime[/\\]lib[/\\]'
)
RAW_TALOS_ATTR_RE = re.compile(
    r'(?:getAttr(?:OfType<[^>]+>)?|setAttr|hasAttr|removeAttr|getNamedAttr|attrs\.set)\s*\(\s*"(talos\.[a-zA-Z0-9_.-]+)"'
)

# Existing legacy raw `"talos.*"` attribute names in Frontend/TalosToSimulation.
# Do not add new entries; declare discardable attributes in the owning dialect's
# ODS and access them through include/talos/Dialect/DiscardableAttributes.h.
ALLOWED_LEGACY_TALOS_ATTRS = {
    "talos.aggregate_member_initializer_ordinals",
    "talos.current_sampled_value",
    "talos.delayed_signal_args",
    "talos.enum_domains",
    "talos.free_solve_first_step_solves",
    "talos.free_solve_process",
    "talos.implicit_this_randomize",
    "talos.invalid_negative_timing_window",
    "talos.matched_storage",
    "talos.negative_timing_check",
    "talos.sdf_compile_time_applied",
    "talos.simple_timing_path",
    "talos.stacktrace_frames",
    "talos.timing_path_condition_truth",
    "talos.unsupported_timing_condition",
}

errors: list[str] = []

for directory in ("include", "lib", "tools"):
    root = source / directory
    if not root.is_dir():
        continue
    for path in sorted(root.rglob("*")):
        if path.suffix not in {".h", ".cpp", ".td"} or not path.is_file():
            continue
        rel = path.relative_to(source).as_posix()
        text = path.read_text(encoding="utf-8", errors="replace")
        lines = text.splitlines()

        # Check `#include` before file banner (`//===`).
        if lines and lines[0].lstrip().startswith("#include"):
            for idx, line in enumerate(lines[1:12], 2):
                if line.startswith("//==="):
                    errors.append(
                        f"{rel}:{idx}: #include appears before the file banner"
                    )
                    break

        for lineno, line in enumerate(lines, 1):
            if path.suffix == ".h" and USING_NS_RE.match(line):
                errors.append(f"{rel}:{lineno}: `using namespace` in header")
            if path.suffix in {".h", ".cpp"} and MLIR_OPTRAIT_NS_RE.match(line):
                errors.append(
                    f"{rel}:{lineno}: do not inject traits into `namespace mlir::OpTrait`"
                )
            if (
                rel.startswith("lib/")
                and path.suffix in {".h", ".cpp"}
                and PASS_WRAPPER_RE.search(line)
            ):
                errors.append(
                    f"{rel}:{lineno}: define passes in TableGen Passes.td instead of inheriting PassWrapper"
                )
            if PRIVATE_RUNTIME_INCLUDE_RE.match(line):
                errors.append(
                    f"{rel}:{lineno}: compiler source includes private runtime/lib header"
                )
            if "//" in line:
                comment = line[line.index("//") :]
                if MILESTONE_RE.search(comment):
                    errors.append(
                        f"{rel}:{lineno}: internal milestone tag in comment"
                    )
        if path.suffix in {".h", ".cpp"}:
            for match in RAW_TALOS_ATTR_RE.finditer(text):
                attr_name = match.group(1)
                if attr_name not in ALLOWED_LEGACY_TALOS_ATTRS:
                    lineno = text.count("\n", 0, match.start()) + 1
                    errors.append(
                        f"{rel}:{lineno}: undeclared raw attribute '{attr_name}'; "
                        "declare it in the owning dialect's ODS discardableAttrs"
                    )


def strip_cmake_comments(text: str) -> str:
    return "\n".join(line.split("#", 1)[0] for line in text.splitlines())


# CMake layering ratchets: prevent re-introducing removed/forbidden links.
sim_transforms_cmake = source / "lib/Dialect/Simulation/Transforms/CMakeLists.txt"
if sim_transforms_cmake.is_file():
    text = strip_cmake_comments(sim_transforms_cmake.read_text(encoding="utf-8"))
    for forbidden in ("TalosScheduleTransforms", "TalosSimulationToSchedule", "TalosIR"):
        if re.search(rf"\b{forbidden}\b", text):
            errors.append(
                f"lib/Dialect/Simulation/Transforms/CMakeLists.txt: "
                f"must not link {forbidden}"
            )

transforms_cmake = source / "lib/Transforms/CMakeLists.txt"
if transforms_cmake.is_file():
    text = strip_cmake_comments(transforms_cmake.read_text(encoding="utf-8"))
    if re.search(r"\bTalosSimulationIR\b", text):
        errors.append(
            "lib/Transforms/CMakeLists.txt: "
            "must not link TalosSimulationIR (use TalosSupport)"
        )

# Core dialect headers and implementations (excluding Dialect/*/Transforms/)
# must not reach upward into talos/Analysis/.
ANALYSIS_INCLUDE_RE = re.compile(r'^\s*#\s*include\s*"talos/Analysis/')
for dialect_root in (source / "include/talos/Dialect", source / "lib/Dialect"):
    if not dialect_root.is_dir():
        continue
    for path in sorted(dialect_root.rglob("*")):
        if path.suffix not in {".h", ".cpp"} or not path.is_file():
            continue
        rel = path.relative_to(source).as_posix()
        if "/Transforms/" in rel:
            continue
        for lineno, line in enumerate(
            path.read_text(encoding="utf-8", errors="replace").splitlines(), 1
        ):
            if ANALYSIS_INCLUDE_RE.match(line):
                errors.append(
                    f"{rel}:{lineno}: core dialect file must not include "
                    "talos/Analysis/ headers"
                )

sim_cmake = source / "lib/Dialect/Simulation/CMakeLists.txt"
if sim_cmake.is_file():
    text = strip_cmake_comments(sim_cmake.read_text(encoding="utf-8"))
    if re.search(r"\bTalosScheduleIR\b", text):
        errors.append(
            "lib/Dialect/Simulation/CMakeLists.txt: "
            "must not link TalosScheduleIR (breaks dialect DAG)"
        )

FORBIDDEN_SIM_SCHEDULE_INCLUDE_RE = re.compile(
    r'^\s*#\s*include\s*"talos/Dialect/Schedule/Schedule(?:Attrs|Dialect|Ops)\.h"'
)
for sim_root in (
    source / "include/talos/Dialect/Simulation",
    source / "lib/Dialect/Simulation",
):
    if not sim_root.is_dir():
        continue
    for path in sorted(sim_root.rglob("*")):
        if path.suffix not in {".h", ".cpp"} or not path.is_file():
            continue
        rel = path.relative_to(source).as_posix()
        if "/Transforms/" in rel:
            continue
        for lineno, line in enumerate(
            path.read_text(encoding="utf-8", errors="replace").splitlines(), 1
        ):
            if FORBIDDEN_SIM_SCHEDULE_INCLUDE_RE.match(line):
                errors.append(
                    f"{rel}:{lineno}: core simulation dialect file must not "
                    "include ScheduleAttrs/Dialect/Ops headers"
                )

if (source / "include/talos/Dialect/Sim").exists():
    errors.append(
        "include/talos/Dialect/Sim: dead forwarding dialect directory must not exist"
    )

# No dialect library under lib/Dialect/ may link the monolithic backend or
# frontend-to-simulation conversion libraries.
FORBIDDEN_DIALECT_LINKS = (
    "TalosToSimulation",
    "TalosSimulationToLLVMCoroutine",
    "TalosSimulationToBytecode",
    "TalosRuntimeToLLVM",
)
for cmake_path in sorted((source / "lib/Dialect").rglob("CMakeLists.txt")):
    rel = cmake_path.relative_to(source).as_posix()
    text = strip_cmake_comments(cmake_path.read_text(encoding="utf-8"))
    for forbidden in FORBIDDEN_DIALECT_LINKS:
        if re.search(rf"\b{forbidden}\b", text):
            errors.append(f"{rel}: dialect target must not link {forbidden}")

if errors:
    print("\n".join(errors), file=sys.stderr)
    sys.exit(1)

print("source hygiene: headers, banners, comments, attributes, and CMake ratchets are clean")
