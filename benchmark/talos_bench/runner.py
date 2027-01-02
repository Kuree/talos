"""Compile and execute Talos benchmark cases.

Suite adapters judge expected phase failures, checked-in golden stdout, or
self-check protocols. This module supplies frontend, native compile, and
execution primitives without invoking reference simulators.
"""

from __future__ import annotations

import dataclasses
import os
from pathlib import Path
import shlex
import subprocess
import time


def _host_available_memory_bytes() -> int | None:
    try:
        lines = Path("/proc/meminfo").read_text(encoding="utf-8").splitlines()
        for line in lines:
            if line.startswith("MemAvailable:"):
                return int(line.split()[1]) * 1024
    except (OSError, ValueError, IndexError):
        pass
    return None


def _cgroup_available_memory_bytes() -> int | None:
    """Return the remaining cgroup memory allowance for v2 or v1."""
    try:
        memberships = Path("/proc/self/cgroup").read_text(
            encoding="utf-8").splitlines()
    except OSError:
        return None
    for membership in memberships:
        fields = membership.split(":", 2)
        if len(fields) != 3:
            continue
        hierarchy, controllers, relative = fields
        if hierarchy == "0" and not controllers:
            mount = Path("/sys/fs/cgroup")
            directory = mount / relative.lstrip("/")
            candidates: list[int] = []
            while directory == mount or mount in directory.parents:
                try:
                    limit = (directory / "memory.max").read_text().strip()
                    current = int(
                        (directory / "memory.current").read_text().strip())
                except (OSError, ValueError):
                    pass
                else:
                    if limit != "max":
                        try:
                            candidates.append(max(0, int(limit) - current))
                        except ValueError:
                            pass
                if directory == mount:
                    break
                directory = directory.parent
            return min(candidates) if candidates else None
        if "memory" in controllers.split(","):
            mount = Path("/sys/fs/cgroup/memory")
            directory = mount / relative.lstrip("/")
            candidates: list[int] = []
            while directory == mount or mount in directory.parents:
                try:
                    limit = int(
                        (directory / "memory.limit_in_bytes").read_text())
                    current = int(
                        (directory / "memory.usage_in_bytes").read_text())
                except (OSError, ValueError):
                    pass
                else:
                    # The v1 unlimited sentinel is near INT64_MAX rather than
                    # a spelling such as cgroup v2's "max".
                    if limit < 1 << 60:
                        candidates.append(max(0, limit - current))
                if directory == mount:
                    break
                directory = directory.parent
            return min(candidates) if candidates else None
    return None


def available_memory_bytes() -> int | None:
    """Return the tightest discoverable host/cgroup available-memory limit."""
    candidates = [
        value for value in (
            _host_available_memory_bytes(),
            _cgroup_available_memory_bytes(),
        )
        if value is not None
    ]
    return min(candidates) if candidates else None


def _run_with_retry(command, timeout, cwd=None):
    """Run a subprocess, retrying once on a transient exec failure.

    Launching many copies of the large statically-linked Talos binary at once
    can momentarily fail to exec (EACCES/ETXTBSY); a single short backoff clears
    it and keeps one worker's blip from aborting the whole run.
    """
    for attempt in range(2):
        try:
            return subprocess.run(
                command, capture_output=True, text=True, errors="replace",
                timeout=timeout, check=False, cwd=cwd)
        except OSError:
            if attempt == 0:
                time.sleep(0.2)
                continue
            raise


@dataclasses.dataclass
class CompileResult:
    ok: bool
    stderr: str
    failure_kind: str | None = None


@dataclasses.dataclass
class ExecResult:
    ok: bool          # process exited 0 within the timeout
    stdout: str
    timed_out: bool
    stderr: str = ""
    returncode: int | None = None


@dataclasses.dataclass
class NativeBuildResult:
    ok: bool
    inputs: list[str]
    stderr: str


_SHARED_SUFFIXES = {".so", ".vpi"}
_NATIVE_SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx"}
_NATIVE_COMPONENT_SUFFIXES = {
    ".a", ".bc", ".c", ".cc", ".cpp", ".cxx", ".o",
}


def _native_source_compiler(talos: str, use_cxx: bool) -> list[str]:
    variable = "CXX" if use_cxx else "CC"
    if explicit := os.environ.get(variable):
        return shlex.split(explicit)
    if not use_cxx:
        return ["cc"]
    # NativeBackend links the staged libc++, so compile C++ sources with the
    # matching LLVM distribution instead of the host's potentially unrelated
    # libstdc++ ABI. In a build tree that distribution is beside the driver.
    for ancestor in Path(talos).resolve().parents:
        toolchains = ancestor / "llvm-mlir"
        if not toolchains.is_dir():
            continue
        candidates = sorted(toolchains.glob("*/bin/clang++"))
        if len(candidates) == 1:
            return [str(candidates[0]), "-stdlib=libc++"]
        break
    return ["clang++", "-stdlib=libc++"]


def build_native_objects(
        talos: str, sources: list[str], output_dir: str,
        timeout: float = 60.0, compiler_flags: list[str] | None = None,
        cwd: str | None = None,
        module_name: str = "benchmark_native") -> NativeBuildResult:
    """Compile foreign implementation sources for the final executable.

    Unlike VPI modules, DPI implementations can call functions exported by
    the design.  Keep them as objects so those references resolve when the
    final executable is linked instead of probing an incomplete shared object.
    """
    if not sources:
        return NativeBuildResult(ok=True, inputs=[], stderr="")
    base = Path(cwd).resolve() if cwd else Path.cwd()
    resolved: list[Path] = []
    for spelling in sources:
        path = Path(spelling)
        if not path.is_absolute():
            path = base / path
        path = path.resolve()
        if not path.exists():
            return NativeBuildResult(
                ok=False, inputs=[],
                stderr=f"native source input does not exist: {path}",
            )
        if path.suffix.lower() not in _NATIVE_SOURCE_SUFFIXES:
            return NativeBuildResult(
                ok=False, inputs=[],
                stderr=f"unsupported native source input: {path}",
            )
        resolved.append(path)

    try:
        resource = _run_with_retry([talos, "--print-resource-dir"], timeout)
    except (OSError, subprocess.TimeoutExpired) as error:
        return NativeBuildResult(
            ok=False, inputs=[],
            stderr=f"could not locate Talos DPI headers: {error}",
        )
    if resource.returncode != 0:
        return NativeBuildResult(
            ok=False, inputs=[], stderr=resource.stdout + resource.stderr)
    resource_dir = Path(resource.stdout.strip())

    objects: list[str] = []
    compilers: dict[bool, list[str]] = {}
    for index, source in enumerate(resolved):
        use_cxx = (source.suffix == ".C" or
                   source.suffix.lower() in {".cc", ".cpp", ".cxx"})
        compiler_var = "CXX" if use_cxx else "CC"
        compiler = compilers.get(use_cxx)
        if compiler is None:
            compiler = _native_source_compiler(talos, use_cxx)
            compilers[use_cxx] = compiler
        if not compiler:
            return NativeBuildResult(
                ok=False, inputs=[],
                stderr=f"{compiler_var} names no compiler",
            )
        output = Path(output_dir) / f"{module_name}-{index}.o"
        command = [
            *compiler, "-c", "-fPIC", str(source), *(compiler_flags or []),
            "-I", str(resource_dir / "include"), "-o", str(output),
        ]
        try:
            result = _run_with_retry(command, timeout, cwd=cwd)
        except subprocess.TimeoutExpired:
            return NativeBuildResult(
                ok=False, inputs=[],
                stderr=f"native source compilation exceeded {timeout:g}s",
            )
        except OSError as error:
            return NativeBuildResult(
                ok=False, inputs=[],
                stderr=f"native compiler could not launch: {error}",
            )
        if result.returncode != 0:
            return NativeBuildResult(
                ok=False, inputs=[], stderr=result.stdout + result.stderr)
        objects.append(str(output))
    return NativeBuildResult(ok=True, inputs=objects, stderr="")


def build_vpi_inputs(talos: str, code: list[str], output_dir: str,
                     timeout: float = 60.0,
                     compiler_flags: list[str] | None = None,
                     cwd: str | None = None,
                     module_name: str = "benchmark_vpi") -> NativeBuildResult:
    """Build VPI source/native components into a DSO and retain supplied DSOs.

    C, C++, object, archive, and bitcode inputs are linked into one shared
    object. Existing `.so`/`.vpi` inputs remain separate positional inputs so
    each startup table keeps its own loader identity and ordering.
    """
    if not code:
        return NativeBuildResult(ok=True, inputs=[], stderr="")
    base = Path(cwd).resolve() if cwd else Path.cwd()
    components: list[str] = []
    input_order: list[tuple[str, str]] = []
    component_slot_added = False
    use_cxx = False
    for spelling in code:
        path = Path(spelling)
        if not path.is_absolute():
            path = base / path
        path = path.resolve()
        if not path.exists():
            return NativeBuildResult(
                ok=False, inputs=[],
                stderr=f"VPI code input does not exist: {path}",
            )
        suffix = path.suffix.lower()
        if suffix in _SHARED_SUFFIXES:
            input_order.append(("shared", str(path)))
            continue
        if suffix not in _NATIVE_COMPONENT_SUFFIXES:
            return NativeBuildResult(
                ok=False, inputs=[],
                stderr=f"unsupported VPI code input: {path}",
            )
        components.append(str(path))
        if not component_slot_added:
            input_order.append(("built", ""))
            component_slot_added = True
        use_cxx |= path.suffix == ".C" or suffix in {".cc", ".cpp", ".cxx"}

    if not components:
        return NativeBuildResult(
            ok=True,
            inputs=[path for kind, path in input_order if kind == "shared"],
            stderr="",
        )
    try:
        resource = _run_with_retry([talos, "--print-resource-dir"], timeout)
    except (OSError, subprocess.TimeoutExpired) as error:
        return NativeBuildResult(
            ok=False, inputs=[],
            stderr=f"could not locate Talos VPI headers: {error}",
        )
    if resource.returncode != 0:
        return NativeBuildResult(
            ok=False, inputs=[],
            stderr=resource.stdout + resource.stderr,
        )
    resource_dir = Path(resource.stdout.strip())
    compiler_var = "CXX" if use_cxx else "CC"
    compiler = shlex.split(os.environ.get(
        compiler_var, "c++" if use_cxx else "cc"))
    if not compiler:
        return NativeBuildResult(
            ok=False, inputs=[],
            stderr=f"{compiler_var} names no compiler",
        )
    output_path = Path(output_dir) / f"lib{module_name}.so"
    link_components: list[str] = []
    for component in components:
        if Path(component).suffix.lower() == ".a":
            link_components.extend([
                "-Wl,--whole-archive", component, "-Wl,--no-whole-archive",
            ])
        else:
            link_components.append(component)
    command = [
        *compiler, "-shared", "-fPIC", *link_components,
        *(compiler_flags or []),
        "-I", str(resource_dir / "include"),
        f"-Wl,-soname,{output_path.name}",
        "-o", str(output_path),
    ]
    try:
        result = _run_with_retry(command, timeout, cwd=cwd)
    except subprocess.TimeoutExpired:
        return NativeBuildResult(
            ok=False, inputs=[],
            stderr=f"VPI compilation exceeded {timeout:g}s",
        )
    except OSError as error:
        return NativeBuildResult(
            ok=False, inputs=[],
            stderr=f"VPI compiler could not launch: {error}",
        )
    if result.returncode != 0:
        return NativeBuildResult(
            ok=False, inputs=[],
            stderr=result.stdout + result.stderr,
        )
    inputs = [
        str(output_path) if kind == "built" else path
        for kind, path in input_order
    ]
    return NativeBuildResult(ok=True, inputs=inputs, stderr="")


def compile_design(talos: str, sources: list[str], output: str,
                   extra_flags: list[str], std: str = "1800-2017",
                   single_unit: bool = True, opt: str = "-O0",
                   timeout: float = 60.0,
                   native_inputs: list[str] | None = None,
                   vpi: str = "off", cwd: str | None = None) -> CompileResult:
    """Compile `sources` into the native executable `output`.

    Talos is invoked directly — there is no `iverilog` shim in this model. A
    non-zero exit is a normal outcome (compile-error tests and unimplemented
    features both land here), so the caller inspects `ok`/`stderr` rather than
    treating failure as an error. `cwd` lets a suite preserve its upstream
    relative fixture layout. A compile timeout bounds pathological designs
    (huge elaborations) so one test cannot stall the batch.
    """
    command = [talos]
    if single_unit:
        command.append("--single-unit")
    command += [
        f"--std={std}", opt, f"--vpi={vpi}", *extra_flags, *sources,
        *(native_inputs or []), "-o", output,
    ]
    try:
        result = _run_with_retry(command, timeout, cwd=cwd)
    except subprocess.TimeoutExpired:
        return CompileResult(
            ok=False, stderr=f"compile exceeded {timeout:g}s",
            failure_kind="timeout",
        )
    except OSError as error:
        return CompileResult(
            ok=False, stderr=f"compile could not launch: {error}",
            failure_kind="launch",
        )
    return CompileResult(
        ok=result.returncode == 0,
        stderr=result.stdout + result.stderr,
        failure_kind=(
            None if result.returncode == 0
            else "crash" if result.returncode < 0
            else "compile"
        ),
    )


def compile_frontend(talos: str, sources: list[str], output: str,
                     extra_flags: list[str], std: str = "1800-2017",
                     single_unit: bool = True,
                     timeout: float = 60.0,
                     cwd: str | None = None) -> CompileResult:
    """Preprocess, parse, and elaborate sources without lowering a simulator.

    ``-emit-talos`` stops after the finalized elaborated frontend IR. This is
    the closest phase boundary Talos exposes for preprocessing, parsing, and
    elaboration conformance tests, and avoids turning compile-only tests into
    native-runtime tests.
    """
    command = [talos]
    if single_unit:
        command.append("--single-unit")
    command += [
        f"--std={std}", *extra_flags, *sources, "-emit-talos", "-o", output,
    ]
    try:
        result = _run_with_retry(command, timeout, cwd=cwd)
    except subprocess.TimeoutExpired:
        return CompileResult(
            ok=False, stderr=f"frontend compile exceeded {timeout:g}s",
            failure_kind="timeout",
        )
    except OSError as error:
        return CompileResult(
            ok=False, stderr=f"frontend compile could not launch: {error}",
            failure_kind="launch",
        )
    return CompileResult(
        ok=result.returncode == 0,
        stderr=result.stdout + result.stderr,
        failure_kind=(
            None if result.returncode == 0
            else "crash" if result.returncode < 0
            else "compile"
        ),
    )


def emit_dpi_header(talos: str, sources: list[str], output: str,
                    extra_flags: list[str], std: str = "1800-2017",
                    single_unit: bool = True,
                    timeout: float = 60.0) -> CompileResult:
    """Emit the C declarations a native DPI implementation must include."""
    command = [talos]
    if single_unit:
        command.append("--single-unit")
    command += [
        f"--std={std}", *extra_flags, *sources,
        "--emit-dpi-header", "-o", output,
    ]
    try:
        result = _run_with_retry(command, timeout)
    except subprocess.TimeoutExpired:
        return CompileResult(
            ok=False, stderr=f"DPI header generation exceeded {timeout:g}s",
            failure_kind="timeout",
        )
    except OSError as error:
        return CompileResult(
            ok=False, stderr=f"DPI header generation could not launch: {error}",
            failure_kind="launch",
        )
    return CompileResult(
        ok=result.returncode == 0,
        stderr=result.stdout + result.stderr,
        failure_kind=(
            None if result.returncode == 0
            else "crash" if result.returncode < 0
            else "compile"
        ),
    )


def compile_preprocessor(talos: str, sources: list[str], output: str,
                         extra_flags: list[str], std: str = "1800-2017",
                         single_unit: bool = True,
                         timeout: float = 60.0) -> CompileResult:
    """Preprocess sources without parsing or elaborating the token stream."""
    command = [talos]
    if single_unit:
        command.append("--single-unit")
    command += [
        f"--std={std}", *extra_flags, *sources, "-E", "-o", output,
    ]
    try:
        result = _run_with_retry(command, timeout)
    except subprocess.TimeoutExpired:
        return CompileResult(
            ok=False, stderr=f"preprocessing exceeded {timeout:g}s",
            failure_kind="timeout",
        )
    except OSError as error:
        return CompileResult(
            ok=False, stderr=f"preprocessor could not launch: {error}",
            failure_kind="launch",
        )
    return CompileResult(
        ok=result.returncode == 0,
        stderr=result.stdout + result.stderr,
        failure_kind=(
            None if result.returncode == 0
            else "crash" if result.returncode < 0
            else "compile"
        ),
    )


def execute(binary: str, timeout: float, args: list[str] | None = None,
            cwd: str | None = None, merge_stderr: bool = False) -> ExecResult:
    """Run a compiled test executable and capture its ordered output.

    This is the step the upstream harnesses perform by calling `vvp`; because
    Talos emits native code, we exec the binary directly. A wall-clock timeout
    keeps a hung simulation from stalling the batch.
    """
    if "/" not in binary:
        binary = os.path.join(".", binary)
    command = [binary, *(args or [])]
    output_options = (
        {"stdout": subprocess.PIPE, "stderr": subprocess.STDOUT}
        if merge_stderr else {"capture_output": True}
    )
    for attempt in range(2):
        try:
            result = subprocess.run(
                command, text=True, errors="replace", timeout=timeout,
                check=False, cwd=cwd, **output_options)
            return ExecResult(ok=result.returncode == 0, stdout=result.stdout,
                              timed_out=False,
                              stderr="" if merge_stderr else result.stderr,
                              returncode=result.returncode)
        except subprocess.TimeoutExpired as expired:
            stdout = expired.stdout or b""
            if isinstance(stdout, bytes):
                stdout = stdout.decode("utf-8", errors="replace")
            stderr = "" if merge_stderr else expired.stderr or b""
            if isinstance(stderr, bytes):
                stderr = stderr.decode("utf-8", errors="replace")
            return ExecResult(
                ok=False, stdout=stdout, timed_out=True, stderr=stderr)
        except OSError as error:
            if attempt == 0:
                time.sleep(0.2)
                continue
            return ExecResult(ok=False, stdout=f"cannot execute {binary}: {error}",
                              timed_out=False)


def available_cpu_count() -> int:
    """Return CPUs available to this process, respecting affinity/cpusets."""
    process_cpu_count = getattr(os, "process_cpu_count", None)
    if process_cpu_count is not None:
        count = process_cpu_count()
        if count:
            return count
    get_affinity = getattr(os, "sched_getaffinity", None)
    if get_affinity is not None:
        try:
            count = len(get_affinity(0))
            if count:
                return count
        except OSError:
            pass
    return os.cpu_count() or 1
