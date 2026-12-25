"""Exercise extraction guards and compile the actual CodeQL configuration."""
import copy
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).with_name("check_codeql_build.py")
spec = importlib.util.spec_from_file_location("check_codeql_build", SCRIPT)
guard = importlib.util.module_from_spec(spec)
spec.loader.exec_module(guard)


class ExtractionGuardTests(unittest.TestCase):
    def setUp(self):
        self.root = Path("/fixture")
        flags = ["clang++", "-DNDEBUG", "-DLUTHIER_PRO=1", "-DLUTHIER_HEADLESS=0", "-O0"]
        self.commands = [
            {"directory": "/fixture/build", "file": "/fixture/Source/PluginProcessor.cpp",
             "arguments": flags + ["-o", f"CMakeFiles/{target}.dir/Source/PluginProcessor.cpp.o", "-c", "/fixture/Source/PluginProcessor.cpp"]}
            for target in ("Luthier", "LuthierTests")
        ]

    def test_complete_release_extraction_passes(self):
        self.assertEqual(guard.inspect_build(self.commands, self.root), (1, 1))
        for entry in self.commands:
            import shlex
            entry["command"] = shlex.join(entry.pop("arguments"))
        self.assertEqual(guard.inspect_build(self.commands, self.root), (1, 1))

    def test_juce_optimization_override_is_rejected(self):
        for flag in ("-O", "-O1", "-O2", "-O3", "-O4", "-Os", "-Oz", "-Ofast"):
            commands = copy.deepcopy(self.commands)
            commands[-1]["arguments"].append(flag)
            with self.subTest(flag=flag), self.assertRaisesRegex(ValueError, "only -O0"):
                guard.inspect_build(commands, self.root)

    def test_missing_production_translation_unit_is_rejected(self):
        self.commands[-1]["file"] = "/fixture/Source/Tests/TestMain.cpp"
        with self.assertRaisesRegex(ValueError, "Production sources missing"):
            guard.inspect_build(self.commands, self.root)
        with self.assertRaisesRegex(ValueError, "requires both"):
            guard.inspect_build([], self.root)

    def test_debug_free_or_headless_configuration_is_rejected(self):
        for flag in ("-DNDEBUG", "-DLUTHIER_PRO=1", "-DLUTHIER_HEADLESS=0"):
            commands = copy.deepcopy(self.commands)
            commands[-1]["arguments"].remove(flag)
            with self.subTest(flag=flag), self.assertRaises(ValueError):
                guard.inspect_build(commands, self.root)
        for flags in (("-UNDEBUG",), ("-U", "NDEBUG"), ("-D", "NDEBUG=0")):
            commands = copy.deepcopy(self.commands)
            commands[-1]["arguments"].extend(flags)
            with self.subTest(flags=flags), self.assertRaisesRegex(ValueError, "NDEBUG"):
                guard.inspect_build(commands, self.root)
        for flags in (("-DLUTHIER_PRO=0",), ("-DLUTHIER_HEADLESS=1",),
                      ("-DLUTHIER_HEADLESS",), ("-ULUTHIER_PRO",),
                      ("-D", "LUTHIER_PRO=0"), ("-D", "LUTHIER_HEADLESS")):
            commands = copy.deepcopy(self.commands)
            commands[-1]["arguments"].extend(flags)
            with self.subTest(flags=flags), self.assertRaisesRegex(ValueError, "Pro and GUI"):
                guard.inspect_build(commands, self.root)

    def test_cache_and_lto_are_rejected(self):
        for flag in ("/usr/bin/ccache", "/usr/bin/sccache", "-flto", "-flto=thin"):
            commands = copy.deepcopy(self.commands)
            commands[-1]["arguments"].append(flag)
            with self.subTest(flag=flag), self.assertRaises(ValueError):
                guard.inspect_build(commands, self.root)

    def test_monocypher_dependency_must_also_be_unoptimized(self):
        dependency = copy.deepcopy(self.commands[-1])
        dependency["output"] = "CMakeFiles/luthier_monocypher.dir/ThirdParty/monocypher/monocypher.c.o"
        dependency["arguments"].append("-O3")
        self.commands.append(dependency)
        with self.assertRaisesRegex(ValueError, "only -O0"):
            guard.inspect_build(self.commands, self.root)


class ConfigurationTests(unittest.TestCase):
    def test_actual_configuration_preserves_release_code_without_juce_optimization(self):
        with tempfile.TemporaryDirectory(prefix="luthier codeql ") as folder:
            root = Path(folder)
            (root / "scripts").mkdir()
            (root / "Source").mkdir()
            (root / "ThirdParty/monocypher").mkdir(parents=True)
            for name in ("configure_codeql.sh", "check_codeql_build.py"):
                shutil.copyfile(SCRIPT.with_name(name), root / "scripts" / name)
            (root / "Source/PluginProcessor.cpp").write_text('''
#if !defined(NDEBUG) || LUTHIER_PRO != 1 || LUTHIER_HEADLESS != 0
#error release Pro GUI code paths must remain enabled
#endif
#if defined(__OPTIMIZE__)
#error analysis compilation must be unoptimized
#endif
int main() { return 0; }
''')
            (root / "ThirdParty/monocypher/monocypher.c").write_text('''
#if !defined(NDEBUG) || defined(__OPTIMIZE__)
#error C dependency must retain release defines without optimization
#endif
int dependency(void) { return 0; }
''')
            (root / "CMakeLists.txt").write_text('''
cmake_minimum_required(VERSION 3.22)
project(CodeQLFixture LANGUAGES C CXX)
if(NOT LUTHIER_EDITION STREQUAL "PAID" OR LUTHIER_LTO OR CMAKE_INTERPROCEDURAL_OPTIMIZATION)
  message(FATAL_ERROR "CodeQL must retain Pro sources without LTO")
endif()
add_library(juce_recommended_config_flags INTERFACE)
# The exact CONFIG:Release optimization rule used by pinned JUCE 8.0.10.
target_compile_options(juce_recommended_config_flags INTERFACE $<$<CONFIG:Release>:-O3>)
add_library(Luthier STATIC Source/PluginProcessor.cpp)
add_executable(LuthierTests Source/PluginProcessor.cpp)
add_library(luthier_monocypher STATIC ThirdParty/monocypher/monocypher.c)
target_link_libraries(LuthierTests PRIVATE luthier_monocypher)
foreach(target Luthier LuthierTests)
  target_compile_definitions(${target} PRIVATE LUTHIER_PRO=1 LUTHIER_HEADLESS=0)
  target_link_libraries(${target} PRIVATE juce_recommended_config_flags)
endforeach()
''')
            configure = subprocess.run(["bash", str(root / "scripts/configure_codeql.sh")], capture_output=True, text=True)
            self.assertEqual(configure.returncode, 0, configure.stdout + configure.stderr)
            build = subprocess.run(["cmake", "--build", str(root / "build"), "--target", "LuthierTests"], capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
            self.assertIn("1 production sources covered", configure.stdout)
            # Regression: merely changing Release cache flags cannot beat JUCE's
            # later -O3. The guard must fail before the expensive traced build.
            broken = subprocess.run(["cmake", "-S", str(root), "-B", str(root / "build"),
                                     "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_CXX_FLAGS_RELEASE=-O0 -DNDEBUG"],
                                    capture_output=True, text=True)
            self.assertEqual(broken.returncode, 0, broken.stdout + broken.stderr)
            with self.assertRaisesRegex(ValueError, "only -O0"):
                guard.inspect_build(json.loads((root / "build/compile_commands.json").read_text()), root)

    def test_workflow_keeps_full_manual_extraction_and_default_queries(self):
        import yaml
        workflow = yaml.safe_load((SCRIPT.parents[1] / ".github/workflows/codeql.yml").read_text())
        steps = workflow["jobs"]["analyze"]["steps"]
        init = next(s for s in steps if str(s.get("uses", "")).startswith("github/codeql-action/init@"))
        analyze = next(s for s in steps if str(s.get("uses", "")).startswith("github/codeql-action/analyze@"))
        self.assertEqual(init["with"], {"languages": "c-cpp", "build-mode": "manual"})
        self.assertEqual(analyze["with"], {"category": "/language:c-cpp"})
        self.assertEqual(workflow["env"]["CCACHE_DISABLE"], "1")
        self.assertTrue(any("bash scripts/configure_codeql.sh" in s.get("run", "") for s in steps))
        self.assertTrue(any(s.get("run") == "ninja -C build -j2 LuthierTests" for s in steps))


if __name__ == "__main__":
    unittest.main()
