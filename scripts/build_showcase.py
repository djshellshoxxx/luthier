"""Build a self-contained GitHub Pages artifact in a new output directory."""
import argparse
from pathlib import Path
from shutil import copyfile

ROOT = Path(__file__).resolve().parents[1]
SOURCES = {
    "index.html": "docs/showcase/index.html",
    "site.css": "docs/showcase/site.css",
    "gallery.js": "docs/showcase/gallery.js",
    "media/easy.png": "docs/assets/instrument-easy.png",
    "media/workshop.png": "docs/assets/instrument-workshop.png",
    "media/rhythm.png": "docs/assets/instrument-rhythm.png",
    "media/icon_small.png": "Resources/icon_small.png",
    "media/BebasNeue-Regular.ttf": "Resources/Fonts/BebasNeue-Regular.ttf",
    "media/BebasNeue-OFL.txt": "Resources/Fonts/BebasNeue-OFL.txt",
}


def build(output: Path) -> None:
    output.mkdir(parents=True, exist_ok=False)
    for target, source in SOURCES.items():
        destination = output / target
        destination.parent.mkdir(parents=True, exist_ok=True)
        copyfile(ROOT / source, destination)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    build(parser.parse_args().output)
