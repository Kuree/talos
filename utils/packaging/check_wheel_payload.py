"""Verify that the published wheel pair preserves the repaired single wheel."""

import argparse
import base64
import csv
import hashlib
from io import StringIO
from pathlib import Path
from zipfile import ZipFile


RUNTIME_PATH = "talos_sv/lib/talos/targets/"


def dist_info(wheel):
    return "-".join(Path(wheel.filename).name.split("-")[:2]) + ".dist-info/"


def record_hash(digest):
    return "sha256=" + base64.urlsafe_b64encode(digest).decode("ascii").rstrip("=")


def read_record(wheel):
    record_path = dist_info(wheel) + "RECORD"
    rows = list(csv.reader(StringIO(wheel.read(record_path).decode("utf-8"), newline="")))
    record = {name: (digest, size) for name, digest, size in rows}
    names = [member.filename for member in wheel.infolist() if not member.is_dir()]
    if (len(record) != len(rows) or len(set(names)) != len(names)
            or record.keys() != set(names) or record.get(record_path) != ("", "")):
        raise ValueError(f"{wheel.filename}: RECORD must list each wheel file exactly once")
    return record


def payload(wheel):
    metadata = dist_info(wheel)
    record = read_record(wheel)
    files = {}
    for member in wheel.infolist():
        name = member.filename
        if member.is_dir() or name == metadata + "RECORD":
            continue
        with wheel.open(member) as stream:
            digest = record_hash(hashlib.file_digest(stream, "sha256").digest())
        if record[name] != (digest, str(member.file_size)):
            raise ValueError(f"{wheel.filename}: RECORD disagrees with {name}")
        if not name.startswith(metadata):
            files[name] = (digest, member.external_attr >> 16)
    return files


def check_payload(reference, driver, runtime):
    expected, main_files, runtime_files = map(payload, (reference, driver, runtime))
    overlap = main_files.keys() & runtime_files.keys()
    if overlap:
        raise ValueError(f"Wheel payloads overlap: {sorted(overlap)}")
    actual = main_files | runtime_files
    missing = expected.keys() - actual.keys()
    extra = actual.keys() - expected.keys()
    changed = {path for path in expected.keys() & actual.keys() if expected[path] != actual[path]}
    if missing or extra or changed:
        raise ValueError(f"Wheel payload differs: missing={sorted(missing)}, "
                         f"extra={sorted(extra)}, changed bytes or modes={sorted(changed)}")
    targets = {path for path in expected if path.startswith(RUNTIME_PATH)}
    if not targets or runtime_files.keys() != targets:
        raise ValueError("Runtime wheel must own the complete target support tree")
    wheel_metadata = reference.read(dist_info(reference) + "WHEEL")
    if any(wheel.read(dist_info(wheel) + "WHEEL") != wheel_metadata for wheel in (driver, runtime)):
        raise ValueError("Wheel split changed the install scheme or tags")
    # Pip generates launchers from this metadata.
    entry_points = "entry_points.txt"
    if (driver.read(dist_info(driver) + entry_points)
            != reference.read(dist_info(reference) + entry_points)
            or dist_info(runtime) + entry_points in runtime.namelist()):
        raise ValueError("Wheel split changed the installed entry points")
    return len(expected)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("--wheel-dir", type=Path, required=True)
    args = parser.parse_args()
    driver = args.wheel_dir / args.reference.name
    runtime = args.wheel_dir / args.reference.name.replace("talos_sv-", "talos_sv_runtime-", 1)
    with (ZipFile(args.reference) as reference_zip, ZipFile(driver) as driver_zip,
          ZipFile(runtime) as runtime_zip):
        count = check_payload(reference_zip, driver_zip, runtime_zip)
    print(f"Verified disjoint wheel payloads against the single wheel ({count} files)")


if __name__ == "__main__":
    main()
