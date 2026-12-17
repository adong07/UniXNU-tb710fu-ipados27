#!/usr/bin/env python3
"""Build a 64 GiB iPadOS 27 (24A446) packed Data seed (data.dbr) with a fixed APFS volume UUID,
skip-setup, Simplified Chinese default locale, and CA framebuffer compression disabled."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import plistlib
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import uuid
from pathlib import Path


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _fletcher64(data: bytes) -> bytes:
    lo = hi = 0
    for (word,) in struct.iter_unpack("<I", data):
        lo = (lo + word) % 0xFFFFFFFF
        hi = (hi + lo) % 0xFFFFFFFF
    c0 = 0xFFFFFFFF - ((lo + hi) % 0xFFFFFFFF)
    c1 = 0xFFFFFFFF - ((lo + c0) % 0xFFFFFFFF)
    return struct.pack("<II", c0, c1)


def _set_apfs_volume_uuid(raw_path: Path, new_uuid: uuid.UUID) -> None:
    data = bytearray(raw_path.read_bytes())
    if data[32:36] != b"NXSB":
        raise SystemExit(f"{raw_path}: no APFS container superblock")
    size = struct.unpack_from("<I", data, 36)[0]
    found = set()
    for block in range(0, len(data) - size + 1, size):
        if data[block + 32 : block + 36] != b"APSB" or _fletcher64(data[block + 8 : block + size]) != data[block : block + 8]:
            continue
        found.add(bytes(data[block + 240 : block + 256]))
        data[block + 240 : block + 256] = new_uuid.bytes
        data[block : block + 8] = _fletcher64(data[block + 8 : block + size])
    if len(found) != 1:
        raise SystemExit(f"{raw_path}: expected one APFS volume, found {len(found)}")
    raw_path.write_bytes(bytes(data))


def _merge_plist(mount: Path, home: str, name: str, values: dict) -> None:
    path = mount / home / "Library/Preferences" / (name + ".plist")
    path.parent.mkdir(parents=True, exist_ok=True)
    content = plistlib.loads(path.read_bytes()) if path.is_file() else {}
    content.update(values)
    path.write_bytes(plistlib.dumps(content, fmt=plistlib.FMT_BINARY))
    path.chmod(0o644)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--core", type=Path, required=True)
    ap.add_argument("--os-image", type=Path, required=True)
    ap.add_argument("--out-dir", type=Path, required=True)
    ap.add_argument("--gib", type=int, default=64)
    ap.add_argument("--build", default="24A446")
    ap.add_argument("--volume-uuid", default="547160A0-D02C-4DBE-A52E-8533A76FE214")
    args = ap.parse_args()

    core = args.core.resolve()
    os_image = args.os_image.resolve()
    out_dir = args.out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    sys.path.insert(0, str(core / "drivers/DarwinBoot/Test"))
    import packed_ramdisk

    seed = out_dir / "data.dbr"
    with tempfile.TemporaryDirectory(prefix="ipados27-seed-") as td:
        td_path = Path(td)
        os_mount = td_path / "os-mount"
        os_mount.mkdir()
        attached_os = plistlib.loads(subprocess.check_output([
            "hdiutil", "attach", "-readonly", "-nobrowse", "-noverify",
            "-mountpoint", str(os_mount), "-plist", str(os_image),
        ]))
        os_dev = attached_os["system-entities"][0]["dev-entry"]
        raw = td_path / "seed.cdr"
        try:
            src_var = os_mount / "private/var"
            if not (os_mount / "sbin/launchd").is_file() or not src_var.is_dir():
                raise SystemExit("OS image is not a valid IPSW OS volume")
            subprocess.run([
                "hdiutil", "create", "-size", "32m", "-layout", "NONE",
                "-fs", "APFS", "-volname", "Data", "-type", "UDTO", str(raw),
            ], check=True)
            mount = td_path / "data-mount"
            mount.mkdir()
            attached_data = plistlib.loads(subprocess.check_output([
                "hdiutil", "attach", "-nobrowse", "-owners", "off",
                "-mountpoint", str(mount), "-plist", str(raw),
            ]))
            data_dev = attached_data["system-entities"][0]["dev-entry"]
            try:
                for current, dirs, files in os.walk(src_var, followlinks=False):
                    dirs[:] = [name for name in dirs if name != "staged_system_apps"]
                    dest = mount / Path(current).relative_to(src_var)
                    dest.mkdir(exist_ok=True)
                    dest.chmod(stat.S_IMODE(Path(current).stat().st_mode))
                    for name in list(dirs) + files:
                        src, dst = Path(current) / name, dest / name
                        if src.is_symlink():
                            dst.symlink_to(os.readlink(src))
                            if name in dirs:
                                dirs.remove(name)
                        elif src.is_file():
                            shutil.copy2(src, dst)
                for name in (
                    "keybags", "mobile/tmp", "tmp", "run",
                    "containers/Bundle", "containers/Data/System",
                    "containers/Shared/SystemGroup", "containers/Temp",
                ):
                    (mount / name).mkdir(parents=True, exist_ok=True)
                (mount / "tmp").chmod(0o1777)
                _merge_plist(mount, "mobile", "com.apple.purplebuddy", dict(
                    SetupDone=True, SetupFinishedAllSteps=True, SetupVersion=11, daemonizeNeedsToRun=False,
                ))
                _merge_plist(mount, "mobile", "com.apple.purplebuddy.notbackedup", {
                    name: False for name in (
                        "ShouldRunDiagnosticsMiniBuddy", "ShouldRunHSA2MiniBuddy",
                        "ShouldRunKeychainSyncMiniBuddy", "ShouldRunMesaMiniBuddy",
                        "ShouldRunPaymentMiniBuddy", "ShouldRunStandardMiniBuddy", "SilentICDPUpgrade",
                    )
                })
                _merge_plist(mount, "mobile", "com.apple.managedconfiguration.notbackedup", dict(
                    LockdownActivationIndicatesCloudConfigurationAvailable=False,
                ))
                _merge_plist(mount, "mobile", "com.apple.springboard", dict(
                    BKNoWatchdogs=True,
                    FBLaunchWatchdogExceptions={"com.apple.purplebuddy": 100.0},
                    MCForceShowCloudConfigurationUI=False,
                ))
                _merge_plist(mount, "mobile", "com.apple.migration", dict(
                    LastSystemVersion=args.build,
                    DMUserDataDisposition=dict(SyntheticDidUpgrade=False, buildVersion=args.build),
                ))
                for home in ("root", "mobile"):
                    _merge_plist(mount, home, ".GlobalPreferences", dict(
                        AppleLanguages=["zh-Hans-CN", "en"],
                        AppleLocale="zh_CN",
                        CAEnableDeepFramebuffer=False,
                        CAEnableFramebufferCompression=False,
                        CAEnableIOSurfaceCompression=False,
                    ))
                    _merge_plist(mount, home, "backboardd", dict(
                        CAEnableDeepFramebuffer=False,
                        CAEnableFramebufferCompression=False,
                        CAEnableIOSurfaceCompression=False,
                    ))
            finally:
                subprocess.run(["hdiutil", "detach", data_dev], check=True)
        finally:
            subprocess.run(["hdiutil", "detach", os_dev], check=True)

        _set_apfs_volume_uuid(raw, uuid.UUID(args.volume_uuid))
        base = td_path / "base.dbr"
        packed_ramdisk.pack(raw, base)
        grown = td_path / "grown.dbr"
        (core / "build").mkdir(parents=True, exist_ok=True)
        subprocess.run(
            [sys.executable, str(core / "scripts/seed-data-grow.py"), "--gib", str(args.gib), str(base), str(grown)],
            cwd=core, check=True,
        )
        shutil.copy2(grown, seed)

    record = {
        "volume_uuid": args.volume_uuid,
        "seed_bytes": seed.stat().st_size,
        "seed_sha256": sha256_file(seed),
        "data_gib": args.gib,
        "format": "DBRDISK1 packed",
        "os_image_bytes": os_image.stat().st_size,
        "skip_setup": True,
        "locale": "zh_CN",
    }
    (out_dir / "data-seed.json").write_text(json.dumps(record, indent=2) + "\n")
    print(json.dumps(record, indent=2), flush=True)


if __name__ == "__main__":
    main()
