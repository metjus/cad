"""Self-update from GitHub Releases.

A release is published by .github/workflows/installer.yml for every tag vX.Y.Z.
It carries two assets:

    DrawCAD-Setup-X.Y.Z.exe          the Inno Setup installer
    DrawCAD-Setup-X.Y.Z.exe.sha256   its SHA-256 (hex, first word of the file)

The app asks the GitHub API for the latest release, downloads the installer,
checks the hash and runs it silently. The installer replaces the program files
in place (same AppId, user data stays in %APPDATA% and Documents) and starts
DrawCAD again because of /relaunch=1.
"""

from __future__ import annotations

import hashlib
import json
import re
import subprocess
import sys
import urllib.request
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path

REPO = "metjus/cad"
LATEST_URL = f"https://api.github.com/repos/{REPO}/releases/latest"
USER_AGENT = "DrawCAD-updater"
INSTALLED_MARKER = "DRAWCAD_INSTALLED"
INSTALLER_ARGS = [
    "/VERYSILENT",
    "/SUPPRESSMSGBOXES",
    "/NORESTART",
    "/CLOSEAPPLICATIONS",
    "/relaunch=1",
]

_VERSION = re.compile(r"^v?(\d+)\.(\d+)\.(\d+)$")


class UpdateError(RuntimeError):
    pass


@dataclass(frozen=True)
class UpdateInfo:
    version: str
    installer_url: str
    installer_name: str
    size: int
    sha256_url: str
    notes: str
    page_url: str


def parse_version(text: str) -> tuple[int, int, int] | None:
    m = _VERSION.match(text.strip())
    return (int(m[1]), int(m[2]), int(m[3])) if m else None


def is_newer(candidate: str, current: str) -> bool:
    a, b = parse_version(candidate), parse_version(current)
    return a is not None and b is not None and a > b


def is_installed_build() -> bool:
    """True when running from the installer's runtime (not from a development checkout)."""
    return (Path(sys.prefix) / INSTALLED_MARKER).exists()


def _open(url: str, timeout: float):
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    return urllib.request.urlopen(req, timeout=timeout)  # noqa: S310 - fixed https URLs


def _fetch_json(url: str) -> dict:
    with _open(url, timeout=15) as resp:
        return json.loads(resp.read().decode("utf-8"))


def release_info(release: dict) -> UpdateInfo | None:
    """UpdateInfo from a GitHub release object, None if it has no usable installer."""
    if release.get("draft") or release.get("prerelease"):
        return None
    version = (release.get("tag_name") or "").lstrip("v")
    if parse_version(version) is None:
        return None
    assets = {a.get("name"): a for a in release.get("assets") or []}
    name = f"DrawCAD-Setup-{version}.exe"
    exe, sha = assets.get(name), assets.get(name + ".sha256")
    if not exe or not sha:
        return None
    return UpdateInfo(
        version=version,
        installer_url=exe["browser_download_url"],
        installer_name=name,
        size=int(exe.get("size") or 0),
        sha256_url=sha["browser_download_url"],
        notes=release.get("body") or "",
        page_url=release.get("html_url") or "",
    )


def check_for_update(current: str, fetch: Callable[[str], dict] = _fetch_json) -> UpdateInfo | None:
    """The latest release if it is newer than `current`. Network errors raise UpdateError."""
    try:
        release = fetch(LATEST_URL)
    except Exception as exc:  # offline, rate limit, proxy ...
        raise UpdateError(f"could not reach GitHub: {exc}") from exc
    info = release_info(release)
    if info is None or not is_newer(info.version, current):
        return None
    return info


def download(
    info: UpdateInfo,
    dest_dir: Path,
    progress: Callable[[int, int], None] | None = None,
    opener: Callable[[str, float], object] = _open,
) -> Path:
    """Download the installer and check its SHA-256. Returns the installer path."""
    dest_dir.mkdir(parents=True, exist_ok=True)
    target = dest_dir / info.installer_name
    partial = target.with_suffix(".part")
    try:
        with opener(info.sha256_url, 30) as resp:
            expected = resp.read().decode("ascii", "replace").split()[0].lower()
        digest = hashlib.sha256()
        done = 0
        with opener(info.installer_url, 60) as resp, partial.open("wb") as out:
            while chunk := resp.read(1 << 16):
                out.write(chunk)
                digest.update(chunk)
                done += len(chunk)
                if progress:
                    progress(done, info.size)
    except Exception as exc:
        partial.unlink(missing_ok=True)
        raise UpdateError(f"download failed: {exc}") from exc
    if digest.hexdigest() != expected:
        partial.unlink(missing_ok=True)
        raise UpdateError("the downloaded installer is damaged (checksum mismatch)")
    partial.replace(target)
    return target


def launch_installer(installer: Path) -> None:
    """Start the installer detached; the caller quits the app right after."""
    if sys.platform != "win32":
        raise UpdateError("automatic installation is only available on Windows")
    flags = subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP
    subprocess.Popen([str(installer), *INSTALLER_ARGS], creationflags=flags, close_fds=True)
