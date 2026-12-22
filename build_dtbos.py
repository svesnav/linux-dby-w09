#!/usr/bin/env python3
"""Compile DBY-W09 /rootparam DTBO overlays for every stock board revision."""
import argparse
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

# Every DBY-W09 board revision from the stock dtbo partition (VA..VI):
#   (qcom,board-id[0], /rootparam qcom,boardid, qcom,board_name, hardware_version)
BOARDS = (
    (0x2008, (0x08, 0x02, 0x00, 0x00), "DBY_W09_VA", "SH0DBSLM"),
    (0x200A, (0x08, 0x02, 0x00, 0x02), "DBY_W09_VB", "SH1DBSLM"),
    (0x2010, (0x08, 0x02, 0x00, 0x08), "DBY_W09_VC", "SH1DBSLM"),
    (0x200E, (0x08, 0x02, 0x00, 0x06), "DBY_W09_VD", "SH1DBSLM"),
    (0x2030, (0x08, 0x02, 0x04, 0x00), "DBY_W09_VE", "SH1DBSLM"),
    (0x2068, (0x08, 0x02, 0x09, 0x06), "DBY_W09_VF", "SH1DBSLMA"),
    (0x206A, (0x08, 0x02, 0x09, 0x08), "DBY_W09_VG", "SH1DBSLM"),
    (0x206E, (0x08, 0x03, 0x00, 0x02), "DBY_W09_VH", "SH1DBSLM"),
    (0x202E, (0x08, 0x02, 0x03, 0x08), "DBY_W09_VI", "SH1DBSLMA"),
)


def replace_once(text: str, pattern: str, replacement: str) -> str:
    """Replace one expected regex match or fail fast if the template drifted."""
    updated, count = re.subn(pattern, replacement, text, count=2)
    if count != 1:
        raise SystemExit(f"Expected 1 match for {pattern!r}, found {count}")
    return updated


def render_overlay(template: str, board_id: int, boardid: tuple[int, ...],
                   board_name: str, hw_version: str) -> str:
    """Render one board revision's .dtso text from the base template."""
    cells = " ".join(f"0x{b:02x}" for b in boardid)
    text = replace_once(template, r"qcom,board-id\s*=\s*<[^>]+>;",
                        f"qcom,board-id = <0x{board_id:04x} 0>;")
    text = replace_once(text, r"qcom,boardid\s*=\s*<[^>]+>;",
                        f"qcom,boardid = <{cells}>;")
    text = replace_once(text, r'qcom,board_name\s*=\s*"[^"]+";',
                        f'qcom,board_name = "{board_name}";')
    text = replace_once(text, r'hardware_version\s*=\s*"[^"]+";',
                        f'hardware_version = "{hw_version}";')
    return text


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("template", type=Path)
    parser.add_argument("output_dir", type=Path)
    parser.add_argument("--compat-copy", type=Path,
                        help="Optional copy path for the primary (0x206a) overlay")
    args = parser.parse_args()

    template = args.template.read_text()
    args.output_dir.mkdir(parents=True, exist_ok=True)
    for old in args.output_dir.glob("*.dtbo"):
        old.unlink()

    with tempfile.TemporaryDirectory(prefix="dby-dtbo-") as tmp:
        tmp_dir = Path(tmp)
        for board_id, boardid, board_name, hw_version in BOARDS:
            dts = tmp_dir / f"0x{board_id:04x}.dtso"
            dtbo = args.output_dir / f"0x{board_id:04x}.dtbo"
            dts.write_text(render_overlay(template, board_id, boardid, board_name, hw_version))
            subprocess.run(["dtc", "-@", "-I", "dts", "-O", "dtb", "-o", str(dtbo), str(dts)],
                           check=True)
            if board_id == 0x206A and args.compat_copy is not None:
                args.compat_copy.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(dtbo, args.compat_copy)

    print(f"Compiled {len(BOARDS)} board overlays into {args.output_dir}")


if __name__ == "__main__":
    main()
