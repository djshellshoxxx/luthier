"""Reject incomplete, cached or optimized compilation in the CodeQL build."""
import argparse
import json
from pathlib import Path
import re
import shlex
import sys


def normalized_defines(args):
    """Compilers accept both -DNAME=value and -D NAME=value (likewise -U)."""
    result = []
    index = 0
    while index < len(args):
        option = args[index]
        if option in ("-D", "-U"):
            index += 1
            if index == len(args):
                raise ValueError(f"Missing macro after {option}")
            option += args[index]
        if option.startswith(("-D", "-U")):
            result.append(option)
        index += 1
    return result


def require_define(defines, macro, value="1"):
    expected = "-D" + macro + "=" + value
    accepted = {expected}
    if value == "1":
        accepted.add("-D" + macro)
    actual = [a for a in defines if a == "-D" + macro or a.startswith("-D" + macro + "=")]
    return bool(actual) and all(a in accepted for a in actual) and "-U" + macro not in defines


def inspect_build(commands, source_root):
    source_root = Path(source_root).resolve()
    production = set()
    extracted = set()
    selected = []
    for entry in commands:
        args = entry.get("arguments") or shlex.split(entry["command"])
        output = entry.get("output")
        if output is None and "-o" in args:
            output = args[args.index("-o") + 1]
        target = re.search(r"(?:^|/)CMakeFiles/([^/]+)\.dir/", (output or "").replace("\\", "/"))
        if not target:
            continue
        target = target.group(1)
        path = Path(entry["file"])
        if not path.is_absolute():
            path = Path(entry["directory"]) / path
        path = path.resolve()
        if target == "Luthier" and source_root / "Source" in path.parents:
            production.add(path)
        if target in ("LuthierTests", "luthier_monocypher"):
            selected.append((target, path, args))
            if target == "LuthierTests":
                extracted.add(path)

    if not production or not extracted:
        raise ValueError("CodeQL requires both production and full LuthierTests compile commands")
    missing = production - extracted
    if missing:
        raise ValueError("Production sources missing from LuthierTests: " + ", ".join(str(p.relative_to(source_root)) for p in sorted(missing)))
    for target, path, args in selected:
        name = path.name
        optimizations = [a for a in args if a.startswith("-O")]
        if not optimizations or any(a != "-O0" for a in optimizations):
            raise ValueError(f"{name}: CodeQL compilation must use only -O0, got {optimizations}")
        if any(a == "-flto" or a.startswith("-flto=") for a in args):
            raise ValueError(f"{name}: LTO must be disabled for CodeQL compilation")
        if any(Path(a).name in ("ccache", "sccache") for a in args):
            raise ValueError(f"{name}: a compiler cache would hide CodeQL extraction")
        defines = normalized_defines(args)
        if not require_define(defines, "NDEBUG"):
            raise ValueError(f"{name}: release NDEBUG must remain defined")
        if target == "LuthierTests":
            for macro, value in (("LUTHIER_PRO", "1"), ("LUTHIER_HEADLESS", "0")):
                if not require_define(defines, macro, value):
                    raise ValueError(f"{name}: CodeQL must retain Pro and GUI code paths")
    return len(production), len(selected)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compile_commands", type=Path)
    parser.add_argument("source_root", type=Path)
    args = parser.parse_args()
    try:
        production, units = inspect_build(json.loads(args.compile_commands.read_text()), args.source_root)
    except (OSError, ValueError, KeyError, TypeError, IndexError) as error:
        print(f"CodeQL build guard: {error}", file=sys.stderr)
        return 1
    print(f"CodeQL build guard: {production} production sources covered; {units} unoptimized, uncached translation units with release defines")
    return 0


if __name__ == "__main__":
    sys.exit(main())
