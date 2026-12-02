"""Test the shell entry point using LuthierTests' list and summary formats."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "agents" / "shards.sh"


@unittest.skipUnless(os.name == "posix", "shards.sh runs on Unix")
class ShardsTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.runner = self.root / "build" / "artefacts" / "Release" / "LuthierTests"
        self.runner.parent.mkdir(parents=True)
        self.runner.write_text("""#!/bin/bash
if [ "${1:-}" = --list ]; then
    printf '%s\\n' 'A :: first' 'A :: second' 'B :: third' '3 tests'
    [[ "$MODE" != bad-list ]]
    exit $?
fi
n=3
for arg in "$@"; do
    case "$arg" in --skip=A) ((n-=2));; --skip=B) ((n-=1));; esac
done
case "$MODE" in
    missing) exit 0;;
    short) ((n--));;
    fail) exit 37;;
esac
printf ' ALL PASSED\\n %d tests, 5 checks, 0.1 s\\n' "$n"
""")
        self.runner.chmod(0o755)
        shim = self.root / "xvfb-run"
        shim.write_text('#!/bin/sh\nshift\nexec "$@"\n')
        shim.chmod(0o755)

    def run_shards(self, n="2", pattern=".", mode="ok"):
        env = dict(os.environ, MODE=mode, PATH=str(self.root) + os.pathsep + os.environ["PATH"])
        return subprocess.run(["bash", str(SCRIPT), str(self.runner), n, str(self.root / "logs"), pattern],
                              text=True, capture_output=True, env=env)

    def test_filters_partition_and_limit_shards_to_nonempty_suites(self):
        result = self.run_shards()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("passed=2 expected=2", result.stdout)
        self.assertIn("passed=1 expected=1", result.stdout)
        result = self.run_shards(n="8", pattern="^B$")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.count("shard "), 1)
        self.assertIn("passed=1 expected=1", result.stdout)

    def test_listing_errors_empty_filters_and_invalid_counts_fail(self):
        for args in [dict(mode="bad-list"), dict(pattern="unknown"), dict(n="0"), dict(n="a")]:
            with self.subTest(args=args):
                self.assertNotEqual(self.run_shards(**args).returncode, 0)

    def test_exit_status_and_exact_pass_counts_are_required(self):
        for mode in ["missing", "short", "fail"]:
            with self.subTest(mode=mode):
                result = self.run_shards(mode=mode)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertNotEqual((self.root / "logs" / "shard-0.rc").read_text().strip(), "0")
