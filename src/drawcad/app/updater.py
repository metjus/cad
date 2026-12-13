"""Self-update from GitHub Releases.

A release (.github/workflows/installer.yml) carries these assets:

    DrawCAD-Setup-X.Y.Z.exe          the Inno Setup installer (~360 MB)
    DrawCAD-Setup-X.Y.Z.exe.sha256   its SHA-256 (hex, first word of the file)
    drawcad-X.Y.Z-py3-none-any.whl   only DrawCAD's own code (~1 MB)
    DrawCAD-update-X.Y.Z.json        {"version", "wheel", "wheel_sha256", "runtime"}

"runtime" is the fingerprint of every other package in the bundled Python
(name==version, hashed). Two kinds of update:

- quick: the installed runtime has the same fingerprint, so only DrawCAD's
  code changed. The app downloads the wheel, swaps its two packages in
  site-packages (pure Python, not locked while running) and restarts itself.
- full: libraries changed. The app runs the installer with /SILENT (progress
  window, no questions); it replaces the program in place (same AppId, user
  data stays in %APPDATA% and Documents) and starts DrawCAD again.
"""

from __future__ import annotations

import contextlib
import hashlib
import importlib.metadata
import json
import re
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request
import zipfile
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path

REPO = "metjus/cad"
LATEST_URL = f"https://api.github.com/repos/{REPO}/releases/latest"
USER_AGENT = "DrawCAD-updater"
INSTALLED_MARKER = "DRAWCAD_INSTALLED"
PACKAGES = ("drawcad", "drawcad_kit")  # what a wheel update replaces
OLD_SUFFIX = ".drawcad-old"
INSTALLER_ARGS = [
    "/SILENT",
    "/SUPPRESSMSGBOXES",
    "/NORESTART",
    "/CLOSEAPPLICATIONS",
    "/relaunch=1",
]

_VERSION = re.compile(r"^v?(\d+)\.(\d+)\.(\d+)$")


class UpdateError(RuntimeError):
    pass


@dataclass(frozen=True)
class PatchInfo:
    """The quick update: DrawCAD's wheel for a runtime with this fingerprint."""

    wheel_url: str
    wheel_name: str
    wheel_sha256: str
    size: int
    runtime: str


@dataclass(frozen=True)
class UpdateInfo:
    version: str
    installer_url: str
    installer_name: str
    size: int
    sha256_url: str
    notes: str
    page_url: str
    patch: PatchInfo | None = None
    manifest_url: str | None = None

    def quick(self, fingerprint: str | None = None) -> bool:
        """True when only the code needs replacing (same runtime libraries)."""
        if self.patch is None:
            return False
        return self.patch.runtime == (fingerprint or runtime_fingerprint())


def runtime_fingerprint() -> str:
    """Hash of every installed distribution except DrawCAD itself."""
    names = sorted(
        f"{(d.metadata['Name'] or '').lower().replace('_', '-')}=={d.version}"
        for d in importlib.metadata.distributions()
        if (d.metadata["Name"] or "").lower() != "drawcad"
    )
    return hashlib.sha256("\n".join(names).encode()).hexdigest()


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
        return json.loads(resp.read().decode("utf-8-sig"))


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
    manifest = assets.get(f"DrawCAD-update-{version}.json")
    return UpdateInfo(
        version=version,
        installer_url=exe["browser_download_url"],
        installer_name=name,
        size=int(exe.get("size") or 0),
        sha256_url=sha["browser_download_url"],
        notes=release.get("body") or "",
        page_url=release.get("html_url") or "",
        manifest_url=manifest["browser_download_url"] if manifest else None,
    )


def _with_patch(info: UpdateInfo, release: dict, manifest: dict) -> UpdateInfo:
    assets = {a.get("name"): a for a in release.get("assets") or []}
    wheel = assets.get(manifest.get("wheel", ""))
    if manifest.get("version") != info.version or not wheel or not manifest.get("runtime"):
        return info
    patch = PatchInfo(
        wheel_url=wheel["browser_download_url"],
        wheel_name=manifest["wheel"],
        wheel_sha256=str(manifest["wheel_sha256"]).lower(),
        size=int(wheel.get("size") or 0),
        runtime=manifest["runtime"],
    )
    return UpdateInfo(**{**info.__dict__, "patch": patch})


def check_for_update(current: str, fetch: Callable[[str], dict] = _fetch_json) -> UpdateInfo | None:
    """The latest release if it is newer than `current`. Network errors raise UpdateError."""
    try:
        release = fetch(LATEST_URL)
    except Exception as exc:  # offline, rate limit, proxy ...
        raise UpdateError(f"could not reach GitHub: {exc}") from exc
    info = release_info(release)
    if info is None or not is_newer(info.version, current):
        return None
    if info.manifest_url:
        # without a usable manifest the full installer still works
        with contextlib.suppress(Exception):
            info = _with_patch(info, release, fetch(info.manifest_url))
    return info


def _download_file(
    url: str,
    target: Path,
    expected_sha256: str,
    size: int,
    progress: Callable[[int, int], None] | None,
    opener: Callable[[str, float], object],
) -> Path:
    target.parent.mkdir(parents=True, exist_ok=True)
    partial = target.with_name(target.name + ".part")
    try:
        digest = hashlib.sha256()
        done = 0
        with opener(url, 60) as resp, partial.open("wb") as out:
            while chunk := resp.read(1 << 16):
                out.write(chunk)
                digest.update(chunk)
                done += len(chunk)
                if progress:
                    progress(done, size)
    except Exception as exc:
        partial.unlink(missing_ok=True)
        raise UpdateError(f"download failed: {exc}") from exc
    if digest.hexdigest() != expected_sha256:
        partial.unlink(missing_ok=True)
        raise UpdateError("the download is damaged (checksum mismatch)")
    partial.replace(target)
    return target


def download(
    info: UpdateInfo,
    dest_dir: Path,
    progress: Callable[[int, int], None] | None = None,
    opener: Callable[[str, float], object] = _open,
) -> Path:
    """Download the installer and check its SHA-256. Returns the installer path."""
    try:
        with opener(info.sha256_url, 30) as resp:
            expected = resp.read().decode("ascii", "replace").split()[0].lower()
    except Exception as exc:
        raise UpdateError(f"download failed: {exc}") from exc
    return _download_file(
        info.installer_url, dest_dir / info.installer_name, expected, info.size, progress, opener
    )


def download_patch(
    info: UpdateInfo,
    dest_dir: Path,
    progress: Callable[[int, int], None] | None = None,
    opener: Callable[[str, float], object] = _open,
) -> Path:
    """Download the wheel of a quick update and check its SHA-256."""
    if info.patch is None:
        raise UpdateError("this release has no quick update")
    p = info.patch
    return _download_file(
        p.wheel_url, dest_dir / p.wheel_name, p.wheel_sha256, p.size, progress, opener
    )


def site_packages() -> Path:
    import drawcad

    return Path(drawcad.__file__).resolve().parent.parent


def apply_patch(wheel: Path, target: Path | None = None) -> None:
    """Replace drawcad and drawcad_kit (and their dist-info) with the wheel's.

    Old folders are renamed first and only removed after the new ones are in
    place, so a failure halfway puts everything back.
    """
    target = target or site_packages()
    with tempfile.TemporaryDirectory(prefix="drawcad-update-") as tmp:
        staging = Path(tmp)
        try:
            with zipfile.ZipFile(wheel) as zf:
                for name in zf.namelist():
                    if name.startswith("/") or ".." in Path(name).parts:
                        raise UpdateError(f"unsafe path in the update: {name}")
                zf.extractall(staging)
        except zipfile.BadZipFile as exc:
            raise UpdateError(f"the update is not a valid package: {exc}") from exc
        new_items = [staging / p for p in PACKAGES]
        new_items += list(staging.glob("drawcad-*.dist-info"))
        if not all((staging / p / "__init__.py").exists() for p in PACKAGES):
            raise UpdateError("the update does not contain DrawCAD")

        stamp = str(int(time.time()))
        old = [target / p for p in PACKAGES] + list(target.glob("drawcad-*.dist-info"))
        moved: list[tuple[Path, Path]] = []
        placed: list[Path] = []
        try:
            for path in old:
                if path.exists():
                    aside = path.with_name(f"{path.name}{OLD_SUFFIX}{stamp}")
                    path.rename(aside)
                    moved.append((path, aside))
            for item in new_items:
                dest = target / item.name
                shutil.move(str(item), str(dest))
                placed.append(dest)
        except OSError as exc:
            for dest in placed:
                shutil.rmtree(dest, ignore_errors=True)
            for path, aside in moved:
                aside.rename(path)
            raise UpdateError(f"could not replace the program files: {exc}") from exc
    for _, aside in moved:
        shutil.rmtree(aside, ignore_errors=True)  # may fail for open files; cleaned next start


def cleanup_old(target: Path | None = None) -> None:
    """Remove folders left behind by an earlier quick update."""
    target = target or site_packages()
    for path in target.glob(f"*{OLD_SUFFIX}*"):
        shutil.rmtree(path, ignore_errors=True)


def restart_app() -> None:
    """Start DrawCAD again in a new process; the caller quits right after."""
    exe = Path(sys.executable)
    if sys.platform == "win32" and exe.name.lower() == "python.exe":
        exe = exe.with_name("pythonw.exe")
    flags = 0
    if sys.platform == "win32":
        flags = subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP
    subprocess.Popen([str(exe), "-I", "-m", "drawcad"], creationflags=flags, close_fds=True)


def launch_installer(installer: Path) -> None:
    """Start the installer detached; the caller quits the app right after."""
    if sys.platform != "win32":
        raise UpdateError("automatic installation is only available on Windows")
    flags = subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP
    subprocess.Popen([str(installer), *INSTALLER_ARGS], creationflags=flags, close_fds=True)


if __name__ == "__main__":  # used by packaging/windows/build.ps1
    if sys.argv[1:] == ["--fingerprint"]:
        print(runtime_fingerprint())
