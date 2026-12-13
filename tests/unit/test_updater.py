import hashlib
import io

import pytest

from drawcad.app import updater


def _release(version="0.3.0", **extra):
    name = f"DrawCAD-Setup-{version}.exe"
    rel = {
        "tag_name": f"v{version}",
        "draft": False,
        "prerelease": False,
        "html_url": "https://example.invalid/release",
        "body": "notes",
        "assets": [
            {"name": name, "size": 11, "browser_download_url": "https://x/setup.exe"},
            {"name": name + ".sha256", "size": 80, "browser_download_url": "https://x/setup.sha"},
        ],
    }
    rel.update(extra)
    return rel


def test_version_compare():
    assert updater.is_newer("0.10.0", "0.9.9")
    assert updater.is_newer("v1.0.0", "0.99.0")
    assert not updater.is_newer("0.2.0", "0.2.0")
    assert not updater.is_newer("garbage", "0.1.0")


def test_check_finds_newer_release():
    info = updater.check_for_update("0.2.0", fetch=lambda url: _release())
    assert info is not None and info.version == "0.3.0"
    assert info.installer_name == "DrawCAD-Setup-0.3.0.exe"


def test_check_ignores_same_draft_and_incomplete_releases():
    assert updater.check_for_update("0.3.0", fetch=lambda url: _release()) is None
    assert updater.check_for_update("0.2.0", fetch=lambda url: _release(prerelease=True)) is None
    assert updater.check_for_update("0.2.0", fetch=lambda url: _release(assets=[])) is None


def test_check_reports_network_errors():
    def offline(url):
        raise OSError("no network")

    with pytest.raises(updater.UpdateError):
        updater.check_for_update("0.2.0", fetch=offline)


def _opener(payload: bytes, digest: str):
    def open_(url, timeout):
        return io.BytesIO(digest.encode() if url.endswith(".sha") else payload)

    return open_


def test_download_checks_hash(tmp_path):
    info = updater.release_info(_release())
    payload = b"installer!!"
    good = hashlib.sha256(payload).hexdigest() + "  DrawCAD-Setup-0.3.0.exe\n"
    seen = []
    path = updater.download(
        info, tmp_path, progress=lambda d, t: seen.append(d), opener=_opener(payload, good)
    )
    assert path.read_bytes() == payload and seen[-1] == len(payload)

    with pytest.raises(updater.UpdateError, match="checksum"):
        updater.download(info, tmp_path / "bad", opener=_opener(payload, "0" * 64))
    assert not list((tmp_path / "bad").iterdir())


def _release_with_patch(version="0.4.0"):
    rel = _release(version)
    rel["assets"] += [
        {
            "name": f"DrawCAD-update-{version}.json",
            "size": 200,
            "browser_download_url": "https://x/manifest.json",
        },
        {
            "name": f"drawcad-{version}-py3-none-any.whl",
            "size": 1000,
            "browser_download_url": "https://x/drawcad.whl",
        },
    ]
    return rel


def test_quick_update_needs_the_same_runtime():
    manifest = {
        "version": "0.4.0",
        "wheel": "drawcad-0.4.0-py3-none-any.whl",
        "wheel_sha256": "AB" * 32,
        "runtime": updater.runtime_fingerprint(),
    }

    def fetch(url):
        return manifest if url.endswith("manifest.json") else _release_with_patch()

    info = updater.check_for_update("0.3.0", fetch=fetch)
    assert info.patch is not None and info.patch.wheel_sha256 == "ab" * 32
    assert info.quick()
    assert not info.quick(fingerprint="other libraries")

    manifest["runtime"] = "different"
    assert not updater.check_for_update("0.3.0", fetch=fetch).quick()


def test_missing_manifest_falls_back_to_the_installer():
    def fetch(url):
        if url.endswith("manifest.json"):
            raise OSError("404")
        return _release_with_patch()

    info = updater.check_for_update("0.3.0", fetch=fetch)
    assert info is not None and info.patch is None and not info.quick()


def _wheel(path, version, marker):
    import zipfile

    with zipfile.ZipFile(path, "w") as zf:
        zf.writestr("drawcad/__init__.py", f'__version__ = "{version}"\n')
        zf.writestr("drawcad/app/new_module.py", f"MARK = {marker!r}\n")
        zf.writestr("drawcad_kit/__init__.py", "")
        zf.writestr(f"drawcad-{version}.dist-info/METADATA", f"Name: drawcad\nVersion: {version}\n")
    return path


def test_apply_patch_swaps_the_packages(tmp_path):
    site = tmp_path / "site-packages"
    (site / "drawcad" / "app").mkdir(parents=True)
    (site / "drawcad" / "__init__.py").write_text('__version__ = "0.3.0"\n')
    (site / "drawcad" / "app" / "stale.py").write_text("")
    (site / "drawcad_kit").mkdir()
    (site / "drawcad_kit" / "__init__.py").write_text("")
    (site / "drawcad-0.3.0.dist-info").mkdir()
    (site / "numpy").mkdir()  # other packages stay untouched

    updater.apply_patch(_wheel(tmp_path / "new.whl", "0.4.0", "new"), site)

    assert '"0.4.0"' in (site / "drawcad" / "__init__.py").read_text()
    assert (site / "drawcad" / "app" / "new_module.py").exists()
    assert not (site / "drawcad" / "app" / "stale.py").exists()
    assert not (site / "drawcad-0.3.0.dist-info").exists()
    assert (site / "drawcad-0.4.0.dist-info").exists() and (site / "numpy").exists()
    updater.cleanup_old(site)
    assert not list(site.glob("*.drawcad-old*"))


def test_apply_patch_rejects_a_bad_package(tmp_path):
    import zipfile

    site = tmp_path / "site-packages"
    (site / "drawcad").mkdir(parents=True)
    (site / "drawcad" / "__init__.py").write_text("old")
    bad = tmp_path / "bad.whl"
    with zipfile.ZipFile(bad, "w") as zf:
        zf.writestr("something/else.py", "")
    with pytest.raises(updater.UpdateError, match="does not contain"):
        updater.apply_patch(bad, site)
    assert (site / "drawcad" / "__init__.py").read_text() == "old"
