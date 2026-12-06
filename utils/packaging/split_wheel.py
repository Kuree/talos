"""Split a repaired Talos wheel into the driver and its target runtime."""

import argparse
from copy import copy
import csv
from email.message import EmailMessage
from email.parser import BytesParser
from email.policy import default
import hashlib
from io import StringIO
from pathlib import Path
from shutil import copyfileobj
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from packaging.utils import parse_wheel_filename

from utils.packaging.check_wheel_payload import RUNTIME_PATH, dist_info, read_record, record_hash


def write_wheel(source, path, files, metadata, record):
    source_dist_info = dist_info(source)
    with ZipFile(path, "w") as output:
        rows = StringIO(newline="")
        writer = csv.writer(rows, lineterminator="\n")
        for name in files:
            info = copy(source.getinfo(name))
            if name.startswith(source_dist_info):
                info.filename = dist_info(output) + name[len(source_dist_info):]
            if name == source_dist_info + "METADATA":
                output.writestr(info, metadata)
                digest = record_hash(hashlib.sha256(metadata).digest())
                size = len(metadata)
            else:
                with source.open(name) as reader, output.open(info, "w") as member:
                    copyfileobj(reader, member, length=1024 * 1024)
                digest, size = record[name]
            writer.writerow((info.filename, digest, size))
        info = copy(source.getinfo(source_dist_info + "RECORD"))
        info.filename = dist_info(output) + "RECORD"
        writer.writerow((info.filename, "", ""))
        output.writestr(info, rows.getvalue())


def split_wheel(reference, wheel_dir):
    name, version, _, _ = parse_wheel_filename(reference.name)
    if name != "talos-sv" or reference.parent.resolve() == wheel_dir.resolve():
        raise ValueError("Use a talos-sv reference wheel outside the output wheelhouse")
    runtime_name = reference.name.replace("talos_sv-", "talos_sv_runtime-", 1)
    wheel_dir.mkdir(parents=True, exist_ok=True)
    with ZipFile(reference) as source, TemporaryDirectory(dir=wheel_dir) as temporary:
        staged = Path(temporary)
        record = read_record(source)
        metadata_dir = dist_info(source)
        metadata_path = metadata_dir + "METADATA"
        policy = default.clone(utf8=True, max_line_length=0)
        metadata = BytesParser(policy=policy).parsebytes(source.read(metadata_path))
        metadata["Requires-Dist"] = f"talos-sv-runtime=={version}"

        runtime_metadata = EmailMessage(policy=policy)
        for header in ("Metadata-Version", "Version", "Requires-Python", "License-Expression"):
            runtime_metadata[header] = metadata[header]
        runtime_metadata["Name"] = "talos-sv-runtime"
        runtime_metadata["Summary"] = "Native simulation runtime for Talos SystemVerilog"
        runtime_metadata["License-File"] = "LICENSE"

        runtime_files = [path for path in record if path.startswith(RUNTIME_PATH)]
        if not runtime_files:
            raise ValueError("Talos reference wheel has no target runtime")
        driver_files = [path for path in record
                        if not path.startswith(RUNTIME_PATH) and path != metadata_dir + "RECORD"]
        write_wheel(source, staged / reference.name, driver_files, metadata.as_bytes(), record)
        write_wheel(source, staged / runtime_name,
                    runtime_files + [metadata_path, metadata_dir + "WHEEL",
                                     metadata_dir + "licenses/LICENSE"],
                    runtime_metadata.as_bytes(), record)
        for path in staged.iterdir():
            path.replace(wheel_dir / path.name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("--wheel-dir", type=Path, required=True)
    args = parser.parse_args()
    split_wheel(args.reference, args.wheel_dir)


if __name__ == "__main__":
    main()
