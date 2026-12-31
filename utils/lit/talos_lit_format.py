"""Lit test format for the Talos regression suite."""

import os
import re
import shutil

import lit.formats
import lit.Test
import lit.TestRunner


class TalosShTest(lit.formats.ShTest):
    """ShTest that keeps RUN scripts small and free of text-munging tools.

    Each RUN command is a serial step of one lit job, so a file may hold at
    most MAX_RUN_COMMANDS of them; independent cases belong in separate files
    or in `// -----` sections under --split-input-file. Inputs are written as
    checked-in files or split-file sections, never generated or edited with
    shell tools, and binary blobs are printed by talos-opt test passes.

    A test that succeeds leaves no files: the linked simulators of the whole
    suite would fill tens of gigabytes. The files of a failed test stay. To
    keep all files, pass -Dkeep_temps to lit, for example with
    `LIT_OPTS=-Dkeep_temps cmake --build build --target check-talos`.
    """

    MAX_RUN_COMMANDS = 8
    BANNED_TOOLS = re.compile(
        r"(?:^|[|;&(]|\s)(sed|awk|perl|grep|echo|printf|%python|python3?|"
        r"(?:/bin/)?(?:ba)?sh\s+-c)(?=\s|$)"
    )
    # CI uploads the LTO phase timings after the run.
    KEPT_SUFFIX = ".lto.timing"

    def execute(self, test, litConfig):
        commands = []
        continued = False
        for _, _, line in lit.TestRunner.parseIntegratedTestScriptCommands(
            test.getSourcePath(), ["RUN:"]
        ):
            line = line.strip()
            if continued:
                commands[-1] += " " + line
            else:
                commands.append(line)
            continued = commands[-1].endswith("\\")
            if continued:
                commands[-1] = commands[-1][:-1]
        problems = []
        if len(commands) > self.MAX_RUN_COMMANDS:
            problems.append(
                "test has {} RUN commands; the limit is {}".format(
                    len(commands), self.MAX_RUN_COMMANDS
                )
            )
        for command in commands:
            match = self.BANNED_TOOLS.search(command)
            if match:
                problems.append(
                    "RUN command uses '{}': {}".format(match.group(1), command)
                )
        # The files of `a.sv` start with `a.sv.tmp`, and so would those of a
        # test named `a.sv.tmp.sv`.
        if ".tmp" in os.path.basename(test.getSourcePath()):
            problems.append("the name of a test must not contain '.tmp'")
        if problems:
            return lit.Test.Result(lit.Test.FAIL, "\n".join(problems) + "\n")
        result = super().execute(test, litConfig)
        if self.succeeded(test, result) and "keep_temps" not in litConfig.params:
            self.removeTemporaryFiles(test)
        return result

    @staticmethod
    def succeeded(test, result):
        """Whether lit will count the result as a success."""
        try:
            expectedToFail = test.isExpectedToFail()
        except ValueError:
            # lit reports the malformed XFAIL line.
            return False
        if expectedToFail:
            return result.code is lit.Test.FAIL
        return result.code in (lit.Test.PASS, lit.Test.FLAKYPASS)

    def removeTemporaryFiles(self, test):
        """Delete the files and folders of the test whose names start with %t.

        What cannot be deleted stays, for example a program that Windows still
        has open: it does not make the test fail.
        """
        directory, base = lit.TestRunner.getTempPaths(test)
        prefix = os.path.basename(base) + ".tmp"
        try:
            names = os.listdir(directory)
        except OSError:
            return
        for name in names:
            if not name.startswith(prefix) or name.endswith(self.KEPT_SUFFIX):
                continue
            path = os.path.join(directory, name)
            if os.path.isdir(path) and not os.path.islink(path):
                shutil.rmtree(path, ignore_errors=True)
                continue
            try:
                os.remove(path)
            except OSError:
                pass
