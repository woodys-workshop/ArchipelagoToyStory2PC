"""Read a local Toy Story 2 APWorld."""

from contextlib import contextmanager
import json
from zipfile import ZipFile


@contextmanager
def open_apworld(path):
    """Yield the archive and its manifest's world version."""
    with ZipFile(path) as archive:
        manifest = json.loads(archive.read("toystory2/archipelago.json"))
        if not isinstance(manifest, dict) or manifest.get("game") != "Toy Story 2":
            raise ValueError(f"{path}: expected a Toy Story 2 APWorld manifest")
        yield archive, manifest.get("world_version", "unknown")
