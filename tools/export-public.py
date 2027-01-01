"""Export current project files without Git history or ignored local data."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("destination", type=Path)
args = parser.parse_args()
root = Path(__file__).resolve().parent.parent
dest = args.destination.resolve()
if dest.exists() or dest == root or root in dest.parents:
    parser.error("Choose a new directory outside this repository")
names = subprocess.check_output(
    ["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"], cwd=root
).decode().split("\0")
names = set(filter(None, names))
excluded = {".git", "node_modules", "dist", "test-data", "HANDOFF.md", "AGENTS.md"}
dest.mkdir(parents=True)
for name in sorted(names):
    relative = Path(name)
    if relative.is_absolute() or ".." in relative.parts or any(p in excluded for p in relative.parts):
        continue
    source = root / relative
    if not source.exists():
        continue
    if source.is_symlink() or not source.is_file():
        raise ValueError(f"Unexpected file type: {name}")
    target = dest / relative
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, target)
subprocess.run(["git", "init", "-b", "main"], cwd=dest, check=True)
print(f"Clean repository prepared at {dest}. Set a new Git identity before committing.")
