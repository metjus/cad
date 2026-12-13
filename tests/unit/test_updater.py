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
