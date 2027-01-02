#!/usr/bin/env python3
"""Unit tests for clang-format discovery in utils/lint/check-clang-format.py."""

from __future__ import annotations

import importlib.util
import os
from pathlib import Path
import stat
import subprocess
import tempfile
import unittest
from unittest import mock


def _load_module():
    script = Path(__file__).resolve().with_name("check-clang-format.py")
    spec = importlib.util.spec_from_file_location("check_clang_format", script)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def _make_fake_clang_format(bin_dir: Path) -> Path:
    bin_dir.mkdir(parents=True, exist_ok=True)
    name = "clang-format.exe" if os.name == "nt" else "clang-format"
    exe = bin_dir / name
    exe.write_text("#!/bin/sh\n", encoding="utf-8")
    exe.chmod(exe.stat().st_mode | stat.S_IXUSR)
    return exe


class FindClangFormatTest(unittest.TestCase):
    def setUp(self) -> None:
        self.mod = _load_module()

    def _init_git_repo(self, repo: Path) -> None:
        subprocess.run(["git", "init", "-q", str(repo)], check=True)
        subprocess.run(["git", "-C", str(repo), "config", "user.email", "t@example.com"], check=True)
        subprocess.run(["git", "-C", str(repo), "config", "user.name", "Tester"], check=True)
        (repo / "README").write_text("hi\n", encoding="utf-8")
        subprocess.run(["git", "-C", str(repo), "add", "README"], check=True)
        subprocess.run(
            ["git", "-C", str(repo), "commit", "-q", "--no-gpg-sign", "-m", "init"],
            check=True,
        )

    def test_discovers_sdk_from_cmake_cache(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            repo = root / "repo"
            self._init_git_repo(repo)
            sdk = root / "external-llvm"
            expected = _make_fake_clang_format(sdk / "bin")
            (repo / "build").mkdir()
            (repo / "build/CMakeCache.txt").write_text(
                f"TALOS_LLVM_INSTALL_DIR:PATH={sdk}\n", encoding="utf-8"
            )
            with mock.patch.dict(os.environ, {}, clear=True):
                with mock.patch.object(self.mod.shutil, "which", return_value=None):
                    found = self.mod.find_clang_format(repo, None)
            self.assertEqual(found, str(expected))

    def test_discovers_sdk_from_linked_worktree_common_dir(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            main_repo = root / "main"
            worktree = root / "wt"
            self._init_git_repo(main_repo)
            subprocess.run(
                ["git", "-C", str(main_repo), "worktree", "add", "-q", "-b", "wt", str(worktree)],
                check=True,
            )
            expected = _make_fake_clang_format(
                main_repo / "build/llvm-mlir/LLVM-23.1.6-Linux-ARM64/bin"
            )
            with mock.patch.dict(os.environ, {}, clear=True):
                with mock.patch.object(self.mod.shutil, "which", return_value=None):
                    found = self.mod.find_clang_format(worktree, None)
            self.assertEqual(found, str(expected))


if __name__ == "__main__":
    unittest.main()
