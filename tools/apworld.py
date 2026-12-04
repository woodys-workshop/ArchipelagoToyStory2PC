"""Read a local Toy Story 2 APWorld."""

import argparse
from contextlib import contextmanager
import json
from pathlib import Path
from zipfile import BadZipFile, ZipFile


@contextmanager
def open_apworld(path):
    """Yield the archive and its manifest's world version."""
    with ZipFile(path) as archive:
        manifest = json.loads(archive.read("toystory2/archipelago.json"))
        if not isinstance(manifest, dict) or manifest.get("game") != "Toy Story 2":
            raise ValueError(f"{path}: expected a Toy Story 2 APWorld manifest")
        yield archive, manifest.get("world_version", "unknown")


def write_header(render, description, output_help):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("apworld", type=Path, help="local Toy Story 2 APWorld")
    parser.add_argument("output", type=Path, help=output_help)
    args = parser.parse_args()
    try:
        with open_apworld(args.apworld) as (archive, _):
            text = render(archive)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(text, encoding="utf-8", newline="\n")
    except (KeyError, OSError, ValueError, BadZipFile) as exc:
        parser.exit(1, f"{exc}\n")
