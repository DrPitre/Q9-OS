"""Select the pinned Jitterentropy sources for an optional native RNG driver."""
from pathlib import Path
import subprocess

REVISION = "4e8fe9964d8e97967145d2b833efe420dd275e9e"


def sources(path):
    root = Path(path).resolve()
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=root, text=True).strip()
    if head != REVISION:
        raise ValueError("Unexpected Jitterentropy revision")
    subprocess.run(["git", "diff", "--quiet", "HEAD"], cwd=root, check=True)
    return root, sorted(p for p in [*root.glob("src/*.c"), *root.glob("arch/*.c")]
                        if p.name != "jitterentropy-status.c")
