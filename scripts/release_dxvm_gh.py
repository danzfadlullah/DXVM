#!/usr/bin/env python3
"""Update the existing DXVM prerelease with the current package via gh CLI."""
import hashlib
import os
from pathlib import Path
import subprocess

REPO = os.environ.get("DXVM_GH_REPO", "danzfadlullah/DXVM")
TAG = os.environ.get("DXVM_GH_TAG", "dxvm-v0.2.0")
ROOT = Path(__file__).resolve().parents[1]
ASSET = Path(os.environ.get("DXVM_ASSET", ROOT / "dxvm-v0.2.0.tzst"))


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    digest = sha256(ASSET)
    notes = f"""DXVM v0.2.0 — performance release for Winlator / Bannerlator on Mali-G615 MC2.

Optimization release: removed per-frame QueuePresent/Acquire logging and
restored Mesa's native X11 DRM WSI path (CPU/SHM remains available via
MESA_VK_WSI_DEBUG=sw). Verified baseline v0.1 with DXVK 1.10.3: D3D8, D3D9,
D3D10 and D3D11 all start and render. DXVK 3.x remains experimental. D3D12
requires vkd3d-proton, not DXVK.

Asset: `{ASSET.name}`
SHA256: `{digest}`

Install: extract `usr/` into the imagefs root, then select the DXVM wrapper.
No Vulkan layer environment variables are required.
"""
    notes_path = Path(os.environ.get("DXVM_RELEASE_NOTES", "/tmp/dxvm-release-notes.md"))
    notes_path.write_text(notes, encoding="utf-8")

    subprocess.run(
        ["gh", "release", "edit", TAG, "--repo", REPO,
         "--notes-file", str(notes_path), "--prerelease"],
        check=True,
    )
    subprocess.run(
        ["gh", "release", "upload", TAG, str(ASSET), "--repo", REPO, "--clobber"],
        check=True,
    )
    print("sha256", digest)


if __name__ == "__main__":
    main()
