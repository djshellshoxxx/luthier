#!/usr/bin/env python3
"""Sync docs/wiki-draft to a clean Luthier Wiki checkout.

Prepare a local copy with `python scripts/sync_wiki.py ../luthier.wiki`.
Use `python scripts/sync_wiki.py --publish` to clone the Wiki and publish the
pages with your Git credentials. First enable Wikis and create Home on GitHub.
The command preserves additional Wiki pages and never force-pushes.
"""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile

SOURCE = Path(__file__).resolve().parents[1] / "docs" / "wiki-draft"
REMOTE = "https://github.com/djshellshoxxx/luthier.wiki.git"
LINK = re.compile(r"\]\(([\w-]+)\.md(#[\w.-]+)?\)")


def git(wiki, *args):
    return subprocess.check_output(["git", "-C", wiki, *args], text=True).strip()


def sync(wiki, publish):
    wiki = wiki.resolve()
    if Path(git(wiki, "rev-parse", "--show-toplevel")).resolve() != wiki:
        raise ValueError("Supply the root of the Luthier Wiki checkout.")
    origin = git(wiki, "config", "--get", "remote.origin.url").removesuffix(".git")
    if origin not in (REMOTE[:-4], "git@github.com:djshellshoxxx/luthier.wiki",
                      "ssh://git@github.com/djshellshoxxx/luthier.wiki"):
        raise ValueError("The origin must identify djshellshoxxx/luthier.wiki.")
    if publish:
        branch = git(wiki, "symbolic-ref", "--short", "HEAD")
        if git(wiki, "symbolic-ref", "--short", "refs/remotes/origin/HEAD") != "origin/" + branch:
            raise ValueError("Publishing requires the Wiki default branch.")
        git(wiki, "fetch", "--quiet", "origin", "refs/heads/" + branch)
        if git(wiki, "rev-parse", "HEAD") != git(wiki, "rev-parse", "FETCH_HEAD"):
            raise ValueError("The checkout and published Wiki differ. Run --publish from a fresh clone.")

    sources = sorted(SOURCE.glob("*.md"))
    slugs = {source.stem for source in sources}
    if "Home" not in slugs:
        raise ValueError("Wiki sources are incomplete.")

    def wiki_link(match):
        slug, fragment = match.groups()
        if slug not in slugs:
            raise ValueError(f"Unknown Wiki page {slug}")
        return f"]({slug}{fragment or ''})"

    changes = {}
    for source in sources:
        target = wiki / source.name
        if target.is_symlink() or (target.exists() and not target.is_file()):
            raise ValueError(f"Expected a regular Wiki file at {target}")
        page = LINK.sub(wiki_link, source.read_text(encoding="utf-8")).encode("utf-8")
        if not target.exists() or target.read_bytes() != page:
            changes[target] = page

    if git(wiki, "status", "--porcelain"):
        raise ValueError("Use a clean checkout to preserve local Wiki edits.")
    if not changes:
        print("Wiki pages are current.")
        return
    with tempfile.TemporaryDirectory(dir=wiki) as scratch:
        for target, page in changes.items():
            (Path(scratch) / target.name).write_bytes(page)
        for target in changes:
            (Path(scratch) / target.name).replace(target)
    print(f"Updated {len(changes)} of {len(sources)} Wiki files.")
    if publish:
        git(wiki, "add", "--", *(path.name for path in changes))
        git(wiki, "commit", "-m", "Sync Luthier guides and screenshots")
        git(wiki, "push", "origin", f"HEAD:refs/heads/{branch}")
        print("Published Wiki commit " + git(wiki, "rev-parse", "HEAD"))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("wiki", nargs="?", type=Path, help="Root of an existing Luthier Wiki clone")
    parser.add_argument("--publish", action="store_true", help="Commit and push updated pages")
    args = parser.parse_args()
    if args.wiki:
        sync(args.wiki, args.publish)
    elif args.publish:
        with tempfile.TemporaryDirectory() as scratch:
            wiki = Path(scratch) / "luthier.wiki"
            subprocess.run(["git", "clone", REMOTE, str(wiki)], check=True)
            sync(wiki, True)
    else:
        parser.error("supply a Wiki checkout or pass --publish")


if __name__ == "__main__":
    main()
