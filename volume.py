"""Execute one SQL statement in the Soma/Solo5 image. Caller serializes access."""

import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

SECTOR = 512
CAPACITY = SECTOR + 8 * 1024 * 1024
IMAGE = Path(__file__).resolve().parent / "_build/database.hvt"


def sync_directory(directory):
    fd = os.open(directory, os.O_RDONLY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def decode_cell(field):
    kind, raw = field[:1], bytes.fromhex(field[1:])
    if kind == "n":
        return None
    if kind == "i":
        return int(raw)
    if kind == "f":
        value = float(raw)
        return value if math.isfinite(value) else raw.decode()
    if kind == "s":
        try:
            return raw.decode()
        except UnicodeDecodeError:
            return {"text_hex": raw.hex()}
    if kind == "b":
        return {"blob_hex": raw.hex()}
    raise ValueError("invalid SQLite result cell")


def execute(volume, sql, writable):
    data = sql.encode()
    if not 0 < len(data) <= 65536 or b"\0" in data:
        raise ValueError("SQL must contain 1–65536 bytes without NUL")
    if not IMAGE.is_file():
        raise ValueError("build the sibling soma-sqlite image with scripts/build")
    fallback = (
        Path.home()
        / ".opam"
        / os.environ.get("KYKEON_SWITCH", "kykeon")
        / "bin/solo5-hvt"
    )
    tender = (
        os.environ.get("SOMA_SQLITE_HVT") or shutil.which("solo5-hvt") or str(fallback)
    )
    # The coordinator holds the per-database lock. Leftovers belong to
    # interrupted transactions whose private images can never be published.
    for orphan in volume.parent.glob(".txn-*"):
        shutil.rmtree(orphan)
    with tempfile.TemporaryDirectory(dir=volume.parent, prefix=".txn-") as tmp:
        request = Path(tmp) / "request"
        request.write_bytes(
            (struct.pack("<IB", len(data), writable) + os.urandom(64)).ljust(
                SECTOR, b"\0"
            )
            + data.ljust((len(data) + SECTOR - 1) // SECTOR * SECTOR, b"\0")
        )
        candidate = Path(tmp) / "database"
        # Even a failed or interrupted guest can touch only its private copy.
        shutil.copyfile(volume, candidate)
        proc = subprocess.run(
            [
                tender,
                "--mem=96",
                f"--block:request={request}",
                f"--block:database={candidate}",
                str(IMAGE),
            ],
            capture_output=True,
            timeout=15,
        )
        output = proc.stdout.decode("utf-8", errors="replace").replace("\r", "")
        if (
            proc.returncode
            or "\nDB-COMMIT\n" not in output
            or "DB-BEGIN\n" not in output
        ):
            reason = output.partition("DB-ERROR ")[2].splitlines()
            raise ValueError(
                reason[0][:500]
                if reason
                else "SQLite guest failed: "
                + proc.stderr.decode(errors="replace")[-400:]
            )
        lines = (
            output.split("DB-BEGIN\n", 1)[1].split("\nDB-COMMIT\n", 1)[0].splitlines()
        )
        if not lines or lines[0].split("\t")[0] != "C":
            raise ValueError("missing SQLite result header")
        columns = [decode_cell(v) for v in lines[0].split("\t")[1:]]
        rows = []
        for line in lines[1:]:
            tag, *fields = line.split("\t")
            if tag != "R" or len(fields) != len(columns):
                raise ValueError("invalid SQLite result row")
            rows.append([decode_cell(v) for v in fields])
        if writable:
            with candidate.open("rb") as f:
                os.fsync(f.fileno())
            os.replace(candidate, volume)
            sync_directory(volume.parent)
        return {"columns": columns, "rows": rows}
