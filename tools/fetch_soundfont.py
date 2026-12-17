#!/usr/bin/env python3
"""Download and verify the MIT-licensed FluidR3_GM.sf2 SoundFont.

Fetches the canonical Fluid (R3) General MIDI SoundFont v3.1 (Frank Wen, MIT)
into a gitignored directory (default: <repo>/roms) along with
FluidR3_GM_LICENSE.txt. Uses only the Python 3 standard library so it works
identically on Windows, macOS, and Linux.

Note: MuseScore_General.sf2 (also MIT-licensed) is another compatible GM
SoundFont, available separately from
https://ftp.osuosl.org/pub/musescore/soundfont/MuseScore_General/.
"""

from __future__ import annotations

import argparse
import hashlib
import http.client
import os
import struct
import sys
import tarfile
import tempfile
import urllib.error
import urllib.request
import zlib
from dataclasses import dataclass
from pathlib import Path
from typing import BinaryIO, List, Optional, Sequence, Tuple

SF2_FILENAME = "FluidR3_GM.sf2"
LICENSE_FILENAME = "FluidR3_GM_LICENSE.txt"

MIN_SF2_BYTES = 50 * 1024 * 1024
EXPECTED_SF2_BYTES = 148_398_306
MAX_TAR_BYTES = 256 * 1024 * 1024
EXPECTED_SF2_SHA256 = "74594e8f4250680adf590507a306655a299935343583256f3b722c48a1bc1cb0"

RIFF_HEADER_BYTES = 12
CHUNK_BYTES = 1024 * 1024
REQUEST_TIMEOUT_SECONDS = 60
USER_AGENT = "OpenAM-QS61-fetch-soundfont/1.0"


@dataclass(frozen=True)
class SoundFontSource:
    """A verified mirror serving the canonical FluidR3_GM.sf2 v3.1 payload."""

    label: str
    url: str
    tar_member: Optional[str] = None


# All mirrors below serve the exact byte-identical FluidR3_GM.sf2 from Debian's
# signed fluid-soundfont_3.1.orig.tar.gz (verified by EXPECTED_SF2_SHA256).
SOURCES: Tuple[SoundFontSource, ...] = (
    SoundFontSource(
        label="GitHub (pianobooster/fluid-soundfont v3.1, direct .sf2)",
        url="https://github.com/pianobooster/fluid-soundfont/releases/download/v3.1/FluidR3_GM.sf2",
    ),
    SoundFontSource(
        label="Debian archive CDN (fluid-soundfont_3.1.orig.tar.gz)",
        url="https://deb.debian.org/debian/pool/main/f/fluid-soundfont/fluid-soundfont_3.1.orig.tar.gz",
        tar_member="fluid-soundfont-3.1/FluidR3_GM.sf2",
    ),
    SoundFontSource(
        label="OSU Open Source Lab Debian mirror (fluid-soundfont_3.1.orig.tar.gz)",
        url="https://debian.osuosl.org/debian/pool/main/f/fluid-soundfont/fluid-soundfont_3.1.orig.tar.gz",
        tar_member="fluid-soundfont-3.1/FluidR3_GM.sf2",
    ),
    SoundFontSource(
        label="Debian primary archive (fluid-soundfont_3.1.orig.tar.gz)",
        url="https://ftp.debian.org/debian/pool/main/f/fluid-soundfont/fluid-soundfont_3.1.orig.tar.gz",
        tar_member="fluid-soundfont-3.1/FluidR3_GM.sf2",
    ),
)

LICENSE_TEXT = f"""\
Fluid (R3) General MIDI SoundFont ({SF2_FILENAME}) — Release 3.1
License: MIT
Upstream package: fluid-soundfont 3.1 (Frank Wen; archived by MuseScore/Debian)
SHA-256 ({SF2_FILENAME}): {EXPECTED_SF2_SHA256}

--- COPYING (verbatim from fluid-soundfont_3.1.orig.tar.gz) ---

Copyright (c) 2000-2002, 2008 Frank Wen <getfrank@gmail.com>

Permission is hereby granted, free of charge, to any person
obtaining a copy of this software and associated documentation
files (the "Software"), to deal in the Software without
restriction, including without limitation the rights to use,
copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following
conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
OTHER DEALINGS IN THE SOFTWARE.

--- Attribution (from upstream README) ---

Fluid was constructed in part from samples found in the public domain and
largely from recordings by Frank Wen, with contributions from:
Suren M. Seron, Scott Hanan, Steve Aupperle, Chris Gillman, Alex Taubr,
Chris Prola, Andrew Klenk, Winfried Hubbe, Dylan, Tim, Gort, Uros Katic,
and Ethan Winer.
"""

LICENSE_NOTICE = (
    "License notice: FluidR3_GM.sf2 (Fluid Release 3 General MIDI SoundFont)\n"
    "  Copyright (c) 2000-2002, 2008 Frank Wen <getfrank@gmail.com>\n"
    "  Licensed under the MIT License (full text written to "
    f"{LICENSE_FILENAME}).\n"
    "  Downloaded locally on demand; do not commit .sf2 files to Git."
)


def default_out_dir() -> Path:
    """Return the default gitignored output directory (<repo>/roms)."""
    return Path(__file__).resolve().parent.parent / "roms"


def format_mib(num_bytes: int) -> str:
    """Format a byte count as mebibytes with one decimal place."""
    return f"{num_bytes / (1024 * 1024):.1f} MiB"


def validate_sf2_metadata(header: bytes, size: int, sha256_hex: str) -> Optional[str]:
    """Validate RIFF/sfbk header, file size, and SHA-256; return error or None."""
    if len(header) < RIFF_HEADER_BYTES:
        return f"file too short ({size} bytes) to contain a RIFF header"
    if header[:4] != b"RIFF" or header[8:12] != b"sfbk":
        return f"invalid SoundFont magic header: {header[:12]!r} (expected RIFF....sfbk)"
    if size <= MIN_SF2_BYTES:
        return (
            f"file size {size} bytes ({format_mib(size)}) is not larger than "
            f"{format_mib(MIN_SF2_BYTES)}"
        )
    declared_size = struct.unpack_from("<I", header, 4)[0] + 8
    if declared_size != size:
        return f"RIFF size mismatch: header declares {declared_size} bytes, got {size}"
    if size != EXPECTED_SF2_BYTES:
        return f"unexpected size: got {size} bytes, expected {EXPECTED_SF2_BYTES}"
    if sha256_hex != EXPECTED_SF2_SHA256:
        return f"SHA-256 mismatch: got {sha256_hex}, expected {EXPECTED_SF2_SHA256}"
    return None


def inspect_existing_sf2(path: Path) -> Tuple[int, Optional[str]]:
    """Read and validate an existing .sf2 file; return (size, error_or_None)."""
    if not path.is_file():
        return 0, f"not a regular file: {path}"
    file_size = path.stat().st_size
    if file_size > EXPECTED_SF2_BYTES:
        return (
            file_size,
            f"unexpected size: got {file_size} bytes, expected {EXPECTED_SF2_BYTES}",
        )
    with path.open("rb") as handle:
        header, total, sha256_hex = copy_and_hash(handle, None, EXPECTED_SF2_BYTES, False)
    return total, validate_sf2_metadata(header, total, sha256_hex)


def copy_and_hash(
    src: BinaryIO,
    dst: Optional[BinaryIO],
    max_bytes: Optional[int],
    show_progress: bool,
) -> Tuple[bytes, int, str]:
    """Read src (optionally writing dst), returning (header, size, sha256)."""
    hasher = hashlib.sha256()
    header = bytearray()
    total = 0
    is_tty = show_progress and sys.stdout.isatty()
    next_milestone = 25
    printed_tty = False

    try:
        while True:
            chunk = src.read(CHUNK_BYTES)
            if not chunk:
                break
            total += len(chunk)
            if max_bytes is not None and total > max_bytes:
                raise ValueError(f"stream exceeded expected size ({max_bytes} bytes)")
            if len(header) < RIFF_HEADER_BYTES:
                header.extend(chunk[: RIFF_HEADER_BYTES - len(header)])
            if dst is not None:
                dst.write(chunk)
            hasher.update(chunk)

            if not show_progress or not max_bytes:
                continue
            pct = (total * 100) // max_bytes
            if is_tty:
                print(
                    f"\r  {format_mib(total)} / {format_mib(max_bytes)} ({pct:3d}%)",
                    end="",
                    flush=True,
                )
                printed_tty = True
                continue
            if pct >= next_milestone and next_milestone <= 100:
                print(
                    f"  {format_mib(total)} / {format_mib(max_bytes)} ({pct}%)",
                    flush=True,
                )
                next_milestone = (pct // 25 + 1) * 25
    finally:
        if printed_tty:
            print()

    return bytes(header), total, hasher.hexdigest()


def stream_from_response(
    response: BinaryIO, source: SoundFontSource, dst: BinaryIO
) -> Tuple[bytes, int, str]:
    """Extract the target .sf2 payload from a raw response or .tar.gz stream."""
    if source.tar_member is None:
        return copy_and_hash(response, dst, EXPECTED_SF2_BYTES, True)

    total_seen = 0
    with tarfile.open(fileobj=response, mode="r|gz") as archive:
        for member in archive:
            if member.size < 0 or total_seen + member.size > MAX_TAR_BYTES:
                raise ValueError("archive exceeded maximum allowed uncompressed size")
            total_seen += member.size
            if not member.isfile() or member.name != source.tar_member:
                continue
            extracted = archive.extractfile(member)
            if extracted is None:
                raise ValueError(f"failed to read tar member {source.tar_member!r}")
            return copy_and_hash(extracted, dst, EXPECTED_SF2_BYTES, True)
    raise ValueError(f"archive did not contain {source.tar_member!r}")


def download_from_source(source: SoundFontSource, dest_path: Path) -> Tuple[int, str]:
    """Download, verify, and atomically place FluidR3_GM.sf2 from one source."""
    request = urllib.request.Request(source.url, headers={"User-Agent": USER_AGENT})
    tmp_path: Optional[Path] = None
    try:
        with urllib.request.urlopen(request, timeout=REQUEST_TIMEOUT_SECONDS) as response:
            with tempfile.NamedTemporaryFile(
                mode="wb",
                dir=dest_path.parent,
                prefix=f".{dest_path.name}.",
                suffix=".part",
                delete=False,
            ) as out_file:
                tmp_path = Path(out_file.name)
                header, size, sha256_hex = stream_from_response(
                    response, source, out_file
                )
        error = validate_sf2_metadata(header, size, sha256_hex)
        if error is not None:
            raise ValueError(error)
        if os.name == "posix":
            os.chmod(tmp_path, 0o644)
        os.replace(tmp_path, dest_path)
        return size, sha256_hex
    finally:
        if tmp_path is not None and tmp_path.exists():
            tmp_path.unlink()


def write_license_file(license_path: Path) -> None:
    """Write FluidR3_GM_LICENSE.txt atomically with UTF-8 LF line endings."""
    tmp_path: Optional[Path] = None
    try:
        with tempfile.NamedTemporaryFile(
            mode="w",
            encoding="utf-8",
            newline="\n",
            dir=license_path.parent,
            prefix=f".{license_path.name}.",
            suffix=".part",
            delete=False,
        ) as out_file:
            tmp_path = Path(out_file.name)
            out_file.write(LICENSE_TEXT)
        if os.name == "posix":
            os.chmod(tmp_path, 0o644)
        os.replace(tmp_path, license_path)
    finally:
        if tmp_path is not None and tmp_path.exists():
            tmp_path.unlink()


def parse_args(argv: Optional[Sequence[str]] = None) -> argparse.Namespace:
    """Parse command-line arguments."""
    parser = argparse.ArgumentParser(
        description="Download and verify the MIT-licensed FluidR3_GM.sf2 SoundFont."
    )
    parser.add_argument(
        "--out-dir",
        type=Path,
        default=default_out_dir(),
        help="Destination directory (default: %(default)s)",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="Re-download and overwrite existing FluidR3_GM.sf2 and license file.",
    )
    return parser.parse_args(argv)


def main(argv: Optional[Sequence[str]] = None) -> int:
    """CLI entry point."""
    args = parse_args(argv)
    out_dir = args.out_dir.expanduser().resolve()
    sf2_path = out_dir / SF2_FILENAME
    license_path = out_dir / LICENSE_FILENAME

    print(LICENSE_NOTICE)
    print()

    if sf2_path.is_dir():
        print(f"Destination path is a directory: {sf2_path}", file=sys.stderr)
        return 1
    if license_path.is_dir():
        print(f"License path is a directory: {license_path}", file=sys.stderr)
        return 1

    try:
        if sf2_path.exists() and not args.force:
            size, error = inspect_existing_sf2(sf2_path)
            if error is not None:
                print(
                    f"Existing file is invalid ({error}): {sf2_path}\n"
                    "Re-run with --force to replace it.",
                    file=sys.stderr,
                )
                return 1
            if not license_path.exists():
                write_license_file(license_path)
            print(
                f"Already present and verified: {sf2_path} "
                f"({size} bytes, {format_mib(size)})"
            )
            print(f"License file: {license_path}")
            return 0

        out_dir.mkdir(parents=True, exist_ok=True)
    except (OSError, ValueError) as exc:
        print(f"Filesystem error: {exc}", file=sys.stderr)
        return 1

    failures: List[str] = []

    for source in SOURCES:
        print(f"Fetching from {source.label}...")
        print(f"  URL: {source.url}")
        try:
            size, sha256_hex = download_from_source(source, sf2_path)
        except (
            urllib.error.URLError,
            http.client.HTTPException,
            OSError,
            EOFError,
            zlib.error,
            tarfile.TarError,
            ValueError,
        ) as exc:
            message = f"{source.url}: {exc}"
            failures.append(message)
            print(f"  Failed: {exc}", file=sys.stderr)
            continue

        try:
            write_license_file(license_path)
        except OSError as exc:
            print(f"Failed to write license file: {exc}", file=sys.stderr)
            return 1
        print()
        print(f"Saved:   {sf2_path} ({size} bytes, {format_mib(size)})")
        print(f"SHA-256: {sha256_hex}")
        print(f"License: {license_path}")
        return 0

    print("\nAll download mirrors failed:", file=sys.stderr)
    for failure in failures:
        print(f"  - {failure}", file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
