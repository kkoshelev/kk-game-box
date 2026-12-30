#!/usr/bin/env python3
"""Sync a pre-selected list of retro ROMs + scraped media + filtered gamelist.xml.

Copies ONLY the games listed in --rom-list from a master ROM collection
(e.g. KK-Retro-Master/roms/) into a ROCKNIX /storage/games-internal/roms/ target
(either a local mounted directory or a live handheld over SSH).

Supported --rom-list formats:
  1) Plain text (.txt / .list):
       # Comments and blank lines ignored
       snes/Super Mario World.sfc
       gba/Metroid - Zero Mission.gba
  2) JSON (.json):
       - {"games": ["snes/Super Mario World.sfc", ...]}
       - {"games": [{"system": "snes", "file": "Super Mario World.sfc"}, ...]}
       - {"snes": ["Super Mario World.sfc", ...], "gba": [...]}
       - {"snes": [{"dest_fname": "Super Mario World.sfc", ...}]}  # manifest.json subset
       - ["snes/Super Mario World.sfc", ...]
"""

from __future__ import annotations

import argparse
import json
import os
import posixpath
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Sequence, Set, Tuple

MEDIA_TAGS = (
    "image",
    "thumbnail",
    "marquee",
    "video",
    "fanart",
    "boxback",
    "titleshot",
    "map",
    "manual",
    "bezel",
)


@dataclass(frozen=True)
class RomSelection:
    system: str
    rel_rom: str  # relative path inside <master>/<system>/, e.g. "Super Mario World.sfc"


def norm_rel(p: str) -> str:
    p = p.strip().replace("\\", "/")
    while p.startswith("./"):
        p = p[2:]
    p = posixpath.normpath(p)
    if p in ("", ".") or p.startswith("../") or p.startswith("/"):
        raise ValueError(f"Unsafe relative path in selection: {p!r}")
    return p


def parse_rom_list(path: Path) -> List[RomSelection]:
    raw = path.read_text(encoding="utf-8")
    selections: List[RomSelection] = []
    seen: Set[RomSelection] = set()

    def add(sys_id: str, rel: str) -> None:
        sys_id = sys_id.strip().strip("/")
        if not sys_id or "/" in sys_id or sys_id in (".", ".."):
            raise ValueError(f"Invalid system id: {sys_id!r}")
        sel = RomSelection(sys_id, norm_rel(rel))
        if sel not in seen:
            seen.add(sel)
            selections.append(sel)

    def add_path_str(entry: str) -> None:
        entry = entry.strip()
        if not entry or entry.startswith("#"):
            return
        if "/" not in entry:
            raise ValueError(f"Expected '<system>/<rom_filename>', got: {entry!r}")
        sys_id, rel = entry.split("/", 1)
        add(sys_id, rel)

    stripped = raw.lstrip()
    if path.suffix.lower() == ".json" or stripped.startswith("{") or stripped.startswith("["):
        data = json.loads(raw)
        if isinstance(data, dict) and "games" in data and isinstance(data["games"], list):
            items = data["games"]
        elif isinstance(data, list):
            items = data
        elif isinstance(data, dict):
            # Map of system -> [filename or dict]
            for sys_id, entries in data.items():
                if not isinstance(entries, list):
                    continue
                for item in entries:
                    if isinstance(item, str):
                        add(sys_id, item)
                    elif isinstance(item, dict):
                        fn = (
                            item.get("dest_fname")
                            or item.get("file")
                            or item.get("fname")
                            or item.get("rom")
                            or item.get("path")
                        )
                        if not fn:
                            raise ValueError(f"JSON entry under {sys_id!r} missing file key: {item}")
                        add(sys_id, str(fn))
            return selections
        else:
            raise ValueError("Unsupported JSON structure in rom-list")

        for item in items:
            if isinstance(item, str):
                add_path_str(item)
            elif isinstance(item, dict):
                sys_id = item.get("system") or item.get("src_sys") or item.get("console")
                fn = (
                    item.get("dest_fname")
                    or item.get("file")
                    or item.get("fname")
                    or item.get("rom")
                    or item.get("path")
                )
                if not sys_id or not fn:
                    raise ValueError(f"JSON game item needs 'system' and 'file': {item}")
                add(str(sys_id), str(fn))
            else:
                raise ValueError(f"Unsupported list entry: {item!r}")
    else:
        for line in raw.splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            add_path_str(line)

    return selections


def load_gamelist_index(gamelist_path: Path) -> Dict[str, ET.Element]:
    """Return mapping of normalized relative ROM path -> <game> Element."""
    index: Dict[str, ET.Element] = {}
    if not gamelist_path.is_file():
        return index
    tree = ET.parse(gamelist_path)
    root = tree.getroot()
    for game in root.findall("game"):
        p_el = game.find("path")
        if p_el is None or not p_el.text:
            continue
        try:
            key = norm_rel(p_el.text)
        except ValueError:
            continue
        index[key] = game
    return index


def collect_referenced_media(game_el: Optional[ET.Element], sys_dir: Path) -> List[str]:
    if game_el is None:
        return []
    out: List[str] = []
    seen: Set[str] = set()
    for tag in MEDIA_TAGS:
        el = game_el.find(tag)
        if el is None or not el.text:
            continue
        try:
            rel = norm_rel(el.text)
        except ValueError:
            continue
        if rel in seen:
            continue
        if (sys_dir / rel).is_file():
            seen.add(rel)
            out.append(rel)
    return out


def collect_companion_files(sys_id: str, sys_dir: Path, rel_rom: str) -> List[str]:
    """Collect extra companion files (e.g. .cue -> .bin tracks, neogeo.zip BIOS)."""
    extras: List[str] = []
    rom_path = sys_dir / rel_rom
    if rom_path.suffix.lower() == ".cue" and rom_path.is_file():
        parent_rel = posixpath.dirname(rel_rom)
        for line in rom_path.read_text(encoding="utf-8", errors="ignore").splitlines():
            s = line.strip()
            if s.upper().startswith("FILE "):
                # FILE "Track 1.bin" BINARY
                parts = s.split('"')
                if len(parts) >= 2:
                    track = parts[1]
                    track_rel = posixpath.join(parent_rel, track) if parent_rel else track
                    if (sys_dir / track_rel).is_file():
                        extras.append(track_rel)
    if sys_id == "neogeo" and (sys_dir / "neogeo.zip").is_file() and rel_rom != "neogeo.zip":
        extras.append("neogeo.zip")
    return extras


def fmt_bytes(n: int) -> str:
    val = float(n)
    for unit in ("B", "KiB", "MiB", "GiB", "TiB"):
        if abs(val) < 1024.0 or unit == "TiB":
            return f"{val:.1f} {unit}" if unit != "B" else f"{int(val)} B"
        val /= 1024.0
    return f"{n} B"


def indent_xml(elem: ET.Element, level: int = 0) -> None:
    i = "\n" + level * "  "
    if len(elem):
        if not elem.text or not elem.text.strip():
            elem.text = i + "  "
        for child in elem:
            indent_xml(child, level + 1)
        if not child.tail or not child.tail.strip():
            child.tail = i
    if level and (not elem.tail or not elem.tail.strip()):
        elem.tail = i


def merge_gamelist_xml(existing_xml: Optional[bytes], new_games: Dict[str, ET.Element]) -> bytes:
    merged: Dict[str, ET.Element] = {}
    if existing_xml:
        try:
            root_old = ET.fromstring(existing_xml)
            for game in root_old.findall("game"):
                p_el = game.find("path")
                if p_el is not None and p_el.text:
                    try:
                        merged[norm_rel(p_el.text)] = game
                    except ValueError:
                        pass
        except ET.ParseError:
            pass

    for k, el in new_games.items():
        merged[k] = el

    root = ET.Element("gameList")
    for key in sorted(merged.keys(), key=str.lower):
        root.append(merged[key])
    indent_xml(root)
    return b"<?xml version='1.0' encoding='utf-8'?>\n" + ET.tostring(root, encoding="utf-8") + b"\n"


def get_local_free_bytes(dest_dir: Path) -> int:
    probe = dest_dir
    while not probe.exists() and probe != probe.parent:
        probe = probe.parent
    st = os.statvfs(probe)
    return st.f_bavail * st.f_frsize


def ssh_run(ssh_target: str, cmd: str, check: bool = True, input_bytes: Optional[bytes] = None) -> subprocess.CompletedProcess:
    return subprocess.run(
        ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10", ssh_target, cmd],
        input=input_bytes,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=check,
    )


def get_remote_free_bytes(ssh_target: str, remote_dir: str) -> int:
    res = ssh_run(
        ssh_target,
        f"mkdir -p {shlex_quote(remote_dir)} && df -B1 --output=avail {shlex_quote(remote_dir)} | tail -n 1",
    )
    return int(res.stdout.decode().strip())


def shlex_quote(s: str) -> str:
    return "'" + s.replace("'", "'\"'\"'") + "'"


def main(argv: Optional[Sequence[str]] = None) -> int:
    ap = argparse.ArgumentParser(
        description="Copy pre-selected ROMs + scraped media + filtered gamelist.xml + BIOS to ROCKNIX."
    )
    ap.add_argument("--master", required=True, help="Master roms directory (e.g. .../KK-Retro-Master/roms)")
    ap.add_argument("--rom-list", required=True, help="Plain-text or JSON file of selected ROMs")
    target_grp = ap.add_mutually_exclusive_group(required=True)
    target_grp.add_argument("--dest-dir", help="Local destination roms directory (e.g. /mnt/storage/games-internal/roms)")
    target_grp.add_argument("--ssh", help="SSH destination host (e.g. root@192.168.1.50)")
    ap.add_argument(
        "--remote-dir",
        default="/storage/games-internal/roms",
        help="Destination roms directory when using --ssh (default: /storage/games-internal/roms)",
    )
    ap.add_argument(
        "--bios",
        choices=("all", "none"),
        default="all",
        help="Copy master roms/bios/ directory (default: all)",
    )
    ap.add_argument(
        "--min-free-gb",
        type=float,
        default=2.5,
        help="Minimum free GiB that must remain on target filesystem after copy (default: 2.5)",
    )
    ap.add_argument("--dry-run", action="store_true", help="Report plan and space check without copying")
    args = ap.parse_args(argv)

    master = Path(args.master)
    if not master.is_dir():
        print(f"ERROR: --master directory not found: {master}", file=sys.stderr)
        return 1

    rom_list_path = Path(args.rom_list)
    if not rom_list_path.is_file():
        print(f"ERROR: --rom-list file not found: {rom_list_path}", file=sys.stderr)
        return 1

    selections = parse_rom_list(rom_list_path)
    if not selections:
        print("ERROR: --rom-list produced 0 selections.", file=sys.stderr)
        return 1

    # Group selections by system
    by_sys: Dict[str, List[str]] = {}
    for sel in selections:
        by_sys.setdefault(sel.system, []).append(sel.rel_rom)

    # Plan files to copy (relative to master)
    rel_files: List[str] = []
    rel_seen: Set[str] = set()
    gamelists_by_sys: Dict[str, Dict[str, ET.Element]] = {}
    missing: List[str] = []
    stats_per_sys: Dict[str, Tuple[int, int, int]] = {}  # roms, media, bytes

    def add_rel(rel_from_master: str) -> int:
        if rel_from_master in rel_seen:
            return 0
        src_p = master / rel_from_master
        if not src_p.is_file():
            return 0
        rel_seen.add(rel_from_master)
        rel_files.append(rel_from_master)
        return src_p.stat().st_size

    for sys_id, roms in sorted(by_sys.items()):
        sys_dir = master / sys_id
        gl_index = load_gamelist_index(sys_dir / "gamelist.xml")
        sys_gl: Dict[str, ET.Element] = {}
        rom_count = 0
        media_count = 0
        sys_bytes = 0

        for rel_rom in roms:
            src_rom = sys_dir / rel_rom
            if not src_rom.is_file():
                missing.append(f"{sys_id}/{rel_rom}")
                continue
            rom_count += 1
            sys_bytes += add_rel(f"{sys_id}/{rel_rom}")

            for extra in collect_companion_files(sys_id, sys_dir, rel_rom):
                sys_bytes += add_rel(f"{sys_id}/{extra}")

            game_el = gl_index.get(rel_rom)
            if game_el is not None:
                sys_gl[rel_rom] = game_el
                for media_rel in collect_referenced_media(game_el, sys_dir):
                    sz = add_rel(f"{sys_id}/{media_rel}")
                    if sz > 0:
                        media_count += 1
                        sys_bytes += sz

        if sys_gl:
            gamelists_by_sys[sys_id] = sys_gl
        stats_per_sys[sys_id] = (rom_count, media_count, sys_bytes)

    if missing:
        print(f"ERROR: {len(missing)} listed ROM(s) not found under {master}:", file=sys.stderr)
        for m in missing[:20]:
            print(f"  - {m}", file=sys.stderr)
        return 1

    bios_files = 0
    bios_bytes = 0
    if args.bios == "all" and (master / "bios").is_dir():
        for root_dir, _, files in os.walk(master / "bios"):
            for fn in sorted(files):
                full = Path(root_dir) / fn
                if full.is_file():
                    rel = full.relative_to(master).as_posix()
                    sz = add_rel(rel)
                    if sz > 0:
                        bios_files += 1
                        bios_bytes += sz

    total_bytes = sum((master / rf).stat().st_size for rf in rel_files)
    min_free_bytes = int(args.min_free_gb * (1024 ** 3))

    if args.dest_dir:
        dest_root = Path(args.dest_dir)
        free_bytes = get_local_free_bytes(dest_root)
        # Subtract bytes already present on target to avoid false positives when topping off
        already_bytes = sum(
            (dest_root / rf).stat().st_size for rf in rel_files if (dest_root / rf).is_file()
        )
        net_needed = max(0, total_bytes - already_bytes)
        target_label = str(dest_root)
    else:
        free_bytes = get_remote_free_bytes(args.ssh, args.remote_dir)
        net_needed = total_bytes
        target_label = f"{args.ssh}:{args.remote_dir}"

    projected_free = free_bytes - net_needed

    print(f"ROM Sync Plan -> {target_label}")
    for sys_id, (rc, mc, sb) in stats_per_sys.items():
        print(f"  {sys_id:<12s}: {rc:3d} ROMs, {mc:3d} media files, {fmt_bytes(sb)}")
    if bios_files:
        print(f"  {'bios':<12s}: {bios_files:3d} files, {fmt_bytes(bios_bytes)}")
    print(f"  Total payload : {len(rel_files)} files ({fmt_bytes(total_bytes)})")
    print(
        f"  Target free   : {fmt_bytes(free_bytes)} now -> ~{fmt_bytes(projected_free)} after "
        f"(floor: {args.min_free_gb:.1f} GiB)"
    )

    if projected_free < min_free_bytes:
        print(
            f"ERROR: Insufficient free space! Projected free ({fmt_bytes(projected_free)}) "
            f"is below --min-free-gb ({args.min_free_gb:.1f} GiB).",
            file=sys.stderr,
        )
        return 2

    if args.dry_run:
        print("Dry-run complete (no files written).")
        return 0

    if args.dest_dir:
        dest_root = Path(args.dest_dir)
        dest_root.mkdir(parents=True, exist_ok=True)
        copied = 0
        skipped = 0
        for rf in rel_files:
            src_p = master / rf
            dst_p = dest_root / rf
            dst_p.parent.mkdir(parents=True, exist_ok=True)
            if dst_p.is_file() and dst_p.stat().st_size == src_p.stat().st_size:
                skipped += 1
                continue
            shutil.copy2(src_p, dst_p)
            copied += 1

        for sys_id, games_map in gamelists_by_sys.items():
            gl_dst = dest_root / sys_id / "gamelist.xml"
            existing = gl_dst.read_bytes() if gl_dst.is_file() else None
            gl_dst.parent.mkdir(parents=True, exist_ok=True)
            gl_dst.write_bytes(merge_gamelist_xml(existing, games_map))

        print(f"Done (local): copied={copied}, skipped_existing={skipped}, gamelists={len(gamelists_by_sys)}")
        return 0

    # SSH mode: prefer rsync --files-from when available, else tar stream over SSH
    has_rsync = shutil.which("rsync") is not None
    remote_has_rsync = False
    if has_rsync:
        chk = ssh_run(args.ssh, "command -v rsync >/dev/null 2>&1", check=False)
        remote_has_rsync = chk.returncode == 0

    with tempfile.NamedTemporaryFile("w", encoding="utf-8", delete=False) as tf:
        for rf in rel_files:
            tf.write(rf + "\n")
        flist_path = tf.name

    try:
        ssh_run(args.ssh, f"mkdir -p {shlex_quote(args.remote_dir)}")
        if has_rsync and remote_has_rsync:
            subprocess.run(
                [
                    "rsync",
                    "-rlt",
                    "--info=progress2",
                    f"--files-from={flist_path}",
                    str(master) + "/",
                    f"{args.ssh}:{args.remote_dir.rstrip('/')}/",
                ],
                check=True,
            )
        else:
            # Portable tar-over-SSH fallback (works on ROCKNIX even without remote rsync)
            tar_proc = subprocess.Popen(
                ["tar", "-C", str(master), "-cf", "-", "-T", flist_path],
                stdout=subprocess.PIPE,
            )
            ssh_proc = subprocess.Popen(
                [
                    "ssh",
                    "-o",
                    "BatchMode=yes",
                    args.ssh,
                    f"tar -C {shlex_quote(args.remote_dir)} -xf -",
                ],
                stdin=tar_proc.stdout,
            )
            assert tar_proc.stdout is not None
            tar_proc.stdout.close()
            rc_ssh = ssh_proc.wait()
            rc_tar = tar_proc.wait()
            if rc_tar != 0 or rc_ssh != 0:
                raise RuntimeError(f"tar/ssh copy failed (tar={rc_tar}, ssh={rc_ssh})")
    finally:
        try:
            os.unlink(flist_path)
        except OSError:
            pass

    # Merge & write filtered gamelist.xml per system on remote host
    for sys_id, games_map in gamelists_by_sys.items():
        remote_gl = f"{args.remote_dir.rstrip('/')}/{sys_id}/gamelist.xml"
        res_old = ssh_run(
            args.ssh,
            f"test -f {shlex_quote(remote_gl)} && cat {shlex_quote(remote_gl)}",
            check=False,
        )
        existing = res_old.stdout if res_old.returncode == 0 else None
        merged_xml = merge_gamelist_xml(existing, games_map)
        ssh_run(
            args.ssh,
            f"mkdir -p {shlex_quote(posixpath.dirname(remote_gl))} && cat > {shlex_quote(remote_gl)}",
            input_bytes=merged_xml,
        )

    print(f"Done (SSH): synced {len(rel_files)} files + {len(gamelists_by_sys)} filtered gamelist.xml(s) to {target_label}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
