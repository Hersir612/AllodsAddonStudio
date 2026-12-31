#!/usr/bin/env python3
"""Materialize pinned release assets, optionally over a copy of the old corpus."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile
import zipfile


def unpack(package, destination, name, sources):
    prefix = ("Mods", "Addons", name) if package.suffix == ".pak" else (name,)
    with zipfile.ZipFile(package) as archive:
        for entry in archive.infolist():
            if entry.is_dir():
                continue
            parts = Path(entry.filename).parts
            if parts[:len(prefix)] != prefix or ".." in parts:
                raise ValueError(f"Unexpected member {entry.filename}")
            path = destination.joinpath(*parts[len(prefix):])
            path.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(entry) as src, path.open("xb") as dst:
                shutil.copyfileobj(src, dst)

    if not (destination / "AddonDesc.(UIAddon).xdb").is_file():
        raise ValueError(f"No descriptor for {name}")
    if sources:
        # Keep config.txt and other non-compiled inputs where the author put them.
        scripts = destination / "Scripts"
        for dump in scripts.rglob("*.luac"):
            source = scripts / "!sources" / dump.relative_to(scripts).with_suffix(".lua")
            source.rename(dump.with_suffix(".lua"))
            dump.unlink()


def prepare(output, cache, base=None, sources=False, offline=False):
    if base and output.resolve().is_relative_to(base.resolve()):
        raise ValueError("Use a new directory outside the base corpus")
    output.mkdir()
    cache.mkdir(parents=True, exist_ok=True)
    records = {}
    for line in Path(__file__).with_name("revisions.txt").read_text().splitlines():
        name, tag, commit, digest, suffix = line.split()
        repo = "https://github.com/OLDodin/" + name
        asset = cache / f"{name}.{suffix}"
        url = f"{repo}/releases/download/{tag}/{asset.name}"
        if not offline:
            ref = subprocess.check_output(
                ["git", "ls-remote", "--tags", repo + ".git", "refs/tags/" + tag], text=True)
            if ref.split() != [commit, "refs/tags/" + tag]:
                raise ValueError(f"Tag changed for {name} {tag}")
            if not asset.exists():
                subprocess.run(["curl", "-fsSL", "--retry", "2", url, "-o", asset], check=True)
        if hashlib.sha256(asset.read_bytes()).hexdigest() != digest:
            raise ValueError(f"Unexpected SHA-256 for {asset}")
        unpack(asset, output / name, name, sources)
        records[name] = f"{name}\t{url}\t{commit} sha256={digest}"

    if base:
        previous = {line.split("\t", 1)[0]: line
                    for line in (base / "REVISIONS.txt").read_text().splitlines()
                    if line and not line.startswith("#")}
        for folder in base.iterdir():
            if folder.is_dir() and folder.name not in records:
                records[folder.name] = previous[folder.name]
                shutil.copytree(folder, output / folder.name)
    header = "# OLDodin 18.0 " + ("source" if sources else "release") + " corpus\n"
    (output / "REVISIONS.txt").write_text(header + "\n".join(sorted(records.values())) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="new directory")
    parser.add_argument("--base", type=Path, help="preserve other addons from this corpus")
    parser.add_argument("--sources", action="store_true")
    parser.add_argument("--offline", type=Path, help="directory of previously downloaded assets")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as work:
        prepare(args.output, args.offline or Path(work), args.base, args.sources, bool(args.offline))
