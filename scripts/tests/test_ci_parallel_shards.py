"""Test opt-in process sharding through the normal CI test command."""
import os
import sys
from pathlib import Path
import subprocess
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / "ci_build.sh"


@unittest.skipUnless(os.name == "posix", "Unix CI test command")
class ParallelShardsTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        runner = self.root / "LuthierTests_artefacts" / "Release" / "LuthierTests"
        runner.parent.mkdir(parents=True)
        runner.write_text("""#!/bin/bash
names=('A :: duplicate' 'A :: duplicate' 'A :: two' 'B :: three' 'C :: four')
case "${1:-}" in
    --list)
        printf '%s\\n' "${names[@]}"
        [[ "$MODE" = badlist ]] && echo '6 tests' || echo '5 tests'
        exit 0;;
    --shard=1/2) n=3; idx=1;;
    --shard=2/2) n=2; idx=2;;
    *) n=5; idx=0;;
esac
echo "shard=$idx home=$HOME tmp=$TMPDIR state=$XDG_STATE_HOME"
if [[ "$MODE" = fail && "$idx" = 2 ]]; then exit 3; fi
if [[ "$MODE" = short && "$idx" = 2 ]]; then n=1; fi
if [[ -n "${LUTHIER_TEST_MANIFEST:-}" ]]; then
    for ((i=idx-1; i<5; i+=2)); do
        name="${names[i]}"
        if [[ "$MODE" = wrongname && "$idx" = 1 && "$i" = 2 ]]; then name='B :: three'; fi
        echo "$name"
    done > "$LUTHIER_TEST_MANIFEST"
    if [[ "$MODE" = missing && "$idx" = 2 ]]; then rm "$LUTHIER_TEST_MANIFEST"; fi
fi
printf ' ALL PASSED\\n %d tests, 100 checks, 0.1 s\\n' "$n"
""")
        runner.chmod(0o755)
        cmake = self.root / "cmake"
        cmake.write_text("#!/bin/sh\nexit 0\n")
        cmake.chmod(0o755)

    def run_step(self, shards="1", selected="", mode="ok", display=":test"):
        env = dict(os.environ, BUILD_DIR=str(self.root), LOG_DIR=str(self.root / "logs"), DISPLAY=display,
                   TEST_SHARDS=shards, TEST_SHARD=selected, MODE=mode, JOBS="1",
                   PATH=str(self.root) + os.pathsep + os.environ["PATH"])
        return subprocess.run(["bash", str(SCRIPT), "test"], text=True, capture_output=True, env=env)

    def test_default_and_release_single_shard_are_preserved(self):
        self.assertEqual(self.run_step().returncode, 0)
        self.assertIn("shard=0 ", (self.root / "logs/unit-tests.log").read_text())
        self.assertEqual(self.run_step(selected="1/2").returncode, 0)
        self.assertIn("shard=1 ", (self.root / "logs/unit-tests.log").read_text())

    def test_complete_partition_separate_homes_and_combined_logs(self):
        result = self.run_step("2")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        combined = (self.root / "logs/unit-tests.log").read_text()
        homes = set()
        for index in [1, 2]:
            shard = (self.root / "logs" / f"unit-tests-shard-{index}.log").read_text()
            self.assertIn(shard, combined)
            homes.add(shard.split(" home=", 1)[1].split(" tmp=", 1)[0])
        self.assertEqual(len(homes), 2)

    def test_missed_tests_and_child_failures_fail(self):
        for mode in ["fail", "short", "wrongname", "missing", "badlist"]:
            with self.subTest(mode=mode):
                self.assertNotEqual(self.run_step("2", mode=mode).returncode, 0)

    def test_digest_reports_an_incomplete_campaign_even_when_children_report_passes(self):
        result = self.run_step("2", mode="wrongname")
        self.assertNotEqual(result.returncode, 0)
        digest = subprocess.run(
            [sys.executable, str(SCRIPT.with_name("ci_failure_digest.py")), str(self.root), "run", "sha"],
            text=True, capture_output=True, check=True)
        self.assertIn("unit tests: Shard 1/2 execution did not match its registered tests", digest.stdout)
        self.assertIn("unit-tests-shard-2.log: 2 tests, 100 checks", digest.stdout)

    def test_xvfb_starts_each_worker_on_a_different_display(self):
        wrapper = self.root / "xvfb-run"
        wrapper.write_text("""#!/bin/bash
base=99
while [[ "$1" = -* ]]; do
    case "$1" in
        -a) shift;;
        -n) base=$2; shift 2;;
        -s) shift 2;;
        *) exit 2;;
    esac
done
[[ "$2" != --list ]] && echo "Xvfb base $base"
exec "$@"
""")
        wrapper.chmod(0o755)
        result = self.run_step("2", display="")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("Xvfb base 110", result.stdout)
        self.assertIn("Xvfb base 120", result.stdout)

    def test_invalid_or_conflicting_shard_inputs(self):
        for shards, selected in [("0", ""), ("9", ""), ("2", "1/2"), ("3x", "")]:
            with self.subTest(shards=shards, selected=selected):
                self.assertEqual(self.run_step(shards, selected).returncode, 2)
