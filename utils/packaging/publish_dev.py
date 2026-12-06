#!/usr/bin/env python3
"""Publish development wheels and native archives to one rolling GitHub release."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile

from packaging.utils import parse_wheel_filename
from packaging.version import Version


DEV_TAG = "dev"
STAGING_TAG = "dev-staging"
RELEASE_TITLE = "Development binaries"
STAGING_TITLE = "Development binaries (staging)"
WHEEL_PROJECTS = ("talos-sv", "talos-sv-runtime")


def gh(*args, output=None):
    command = ["gh", *map(str, args)]
    if output is None:
        return subprocess.check_output(command, text=True)
    with output.open("wb") as destination:
        subprocess.run(command, stdout=destination, check=True)


def list_api(endpoint):
    return [item for page in json.loads(gh("api", "--paginate", "--slurp", endpoint))
            for item in page]


def validate_wheels(wheels, required_platforms, development=True):
    versions = set()
    platforms = {project: set() for project in WHEEL_PROJECTS}
    for wheel in wheels:
        name, version, _, tags = parse_wheel_filename(wheel.name)
        if name not in platforms or (development and not version.is_devrelease):
            raise ValueError("Unexpected Talos wheel name/version: " + wheel.name)
        if {tag.interpreter for tag in tags} != {"py2", "py3"}:
            raise ValueError("Expected py2.py3 wheel: " + wheel.name)
        if {tag.abi for tag in tags} != {"none"}:
            raise ValueError("Expected a Python-independent ABI: " + wheel.name)
        wheel_platforms = {tag.platform for tag in tags}
        if any(not platform.startswith(("manylinux_", "macosx_", "win_"))
               for platform in wheel_platforms):
            raise ValueError("Expected a supported platform wheel: " + wheel.name)
        if platforms[name] & wheel_platforms:
            raise ValueError(f"More than one {name} wheel for the same platform")
        platforms[name].update(wheel_platforms)
        versions.add(str(version))
    driver, runtime = (platforms[project] for project in WHEEL_PROJECTS)
    if len(versions) != 1 or driver != runtime or not set(required_platforms) <= driver:
        raise ValueError("Provide both Talos wheels at one version for every required platform")
    return versions.pop()


def validate_archives(archives, version, required_targets):
    targets = set()
    for archive in archives:
        match = re.fullmatch(r"talos-sv-" + re.escape(version)
                             + r"-([\w.]+(?:-[\w.]+)+)(\.tar\.gz|\.zip)", archive.name)
        if not match:
            raise ValueError("Archive must match the wheel version: " + archive.name)
        target, extension = match.groups()
        if ("-windows-" in target) != (extension == ".zip"):
            raise ValueError("Windows archives use zip; other hosts use tar.gz")
        if target in targets:
            raise ValueError("More than one archive for the same target")
        targets.add(target)
    if not set(required_targets) <= targets:
        raise ValueError("Missing required native archives")


def wheel_asset(name):
    return name.startswith(("talos_sv-", "talos_sv_runtime-")) and name.endswith(".whl")


def managed_asset(name):
    return wheel_asset(name) or (name.startswith("talos-sv-")
                                 and name.endswith((".tar.gz", ".zip")))


def asset_metadata(path):
    with path.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    return {"size": path.stat().st_size, "digest": f"sha256:{digest}"}


def asset_matches(asset, wanted):
    return (asset is not None and asset["state"] == "uploaded" and asset["size"] == wanted["size"]
            and (not wanted.get("digest") or asset.get("digest") == wanted["digest"])
            and (asset.get("label") or "") == (wanted.get("label") or ""))


def assets_match(assets, expected):
    return ({asset["name"] for asset in assets} == expected.keys()
            and all(asset_matches(asset, expected[asset["name"]]) for asset in assets))


def publish(repo, commit, wheels, required_platforms=(), archives=(), required_targets=()):
    # Validate every input before changing the release or deleting any asset.
    version = validate_wheels(wheels, required_platforms)
    validate_archives(archives, version, required_targets)
    build_version = Version(version)
    files = [*wheels, *archives]
    endpoint = f"repos/{repo}/releases"
    releases = list_api(endpoint)
    current = [item for item in releases if item["tag_name"] == DEV_TAG]
    drafts = [item for item in releases if item["tag_name"] == STAGING_TAG]
    if len(current) > 1 or len(drafts) > 1:
        raise ValueError("Multiple development releases use the same tag")
    release = next(iter(current), None)
    staging = next(iter(drafts), None)
    if release and (release.get("immutable") or not release["prerelease"]):
        raise ValueError("The dev release must be a mutable prerelease")
    if staging and (staging.get("immutable") or not staging["draft"]
                    or not staging["prerelease"] or staging["name"] != STAGING_TITLE):
        raise ValueError(f"The {STAGING_TAG} release must be the development staging draft")
    current_assets = list_api(f"{endpoint}/{release['id']}/assets") if release else []
    staged_assets = list_api(f"{endpoint}/{staging['id']}/assets") if staging else []
    for asset in current_assets + staged_assets:
        name = asset["name"]
        if wheel_asset(name):
            _, current_version, _, _ = parse_wheel_filename(name)
            if current_version > build_version:
                raise ValueError("Refusing to replace a newer development release")

    install = ("python -m pip install --upgrade --pre --no-index --find-links "
               "https://github.com/{}/releases/expanded_assets/dev talos-sv".format(repo))
    notes = ("Development binaries for `{}` from commit `{}`.\n\n"
             "```sh\n{}\n```\n\n"
             "The wheel install includes `talos`, `talos-cov`, and the matching "
             "`talos-sv-runtime` package. If upgrading from a single-wheel release, "
             "run `python -m pip uninstall talos-sv` before the first split-wheel install.\n\n"
             "Native `.tar.gz` "
             "and Windows `.zip` archives contain all four tools, headers, runtime "
             "archives, and license notices. Extract an archive and add its `bin` "
             "directory to PATH.\n\n"
             "Linux requires glibc 2.39+ and libc development files "
             "(`libc6-dev` or `glibc-devel`). macOS requires macOS 15+ on ARM64. "
             "Windows simulation links require Visual C++ Build Tools and a Windows SDK.\n\n"
             "This rolling prerelease retains only the current assets for each platform.\n").format(
                 version, commit, install)

    expected = {path.name: asset_metadata(path) for path in files}
    tag_refs = json.loads(gh("api", f"repos/{repo}/git/matching-refs/tags/{DEV_TAG}"))
    tag = next((ref for ref in tag_refs if ref["ref"] == f"refs/tags/{DEV_TAG}"), None)
    if (release and not release["draft"] and release["target_commitish"] == commit
            and tag and tag["object"]["sha"] == commit
            and assets_match([asset for asset in current_assets if managed_asset(asset["name"])],
                             expected)):
        print(install)
        return

    if staging is None:
        staging = json.loads(gh("api", "--method", "POST", endpoint,
                                "-f", f"tag_name={STAGING_TAG}", "-f", f"target_commitish={commit}",
                                "-f", f"name={STAGING_TITLE}", "-F", "draft=true",
                                "-F", "prerelease=true", "-f", "make_latest=false"))
    staging_endpoint = f"{endpoint}/{staging['id']}"
    staged_by_name = {asset["name"]: asset for asset in staged_assets}
    with tempfile.TemporaryDirectory(prefix="talos-release-") as temporary:
        # A retry of the swap can publish a complete draft without uploading
        # the same binaries again while the public release is unavailable.
        uploads = [path for path in files
                   if not asset_matches(staged_by_name.get(path.name), expected[path.name])]
        # When resuming after the old release was deleted, its attachments are
        # already in the draft. Otherwise use the current public release.
        for asset in current_assets if release else staged_assets:
            name = asset["name"]
            if managed_asset(name):
                continue
            expected[name] = asset
            staged_asset = staged_by_name.get(name)
            if release and (not asset.get("digest") or not asset_matches(staged_asset, asset)):
                if name in ("", ".", "..") or any(char in name for char in "/\\#"):
                    raise ValueError(f"Cannot copy development release attachment {name!r}")
                path = Path(temporary) / name
                gh("api", f"{endpoint}/assets/{asset['id']}", "-H", "Accept: application/octet-stream",
                   output=path)
                label = asset.get("label")
                copied = {**asset_metadata(path), "state": "uploaded", "label": label}
                if not asset_matches(copied, asset):
                    raise ValueError(f"Development release attachment {name!r} changed during download")
                expected[name] = copied
                if not asset_matches(staged_asset, copied):
                    uploads.append(f"{path}#{label}" if label else path)

        if uploads:
            gh("release", "upload", STAGING_TAG, *uploads, "--repo", repo, "--clobber")
            staged_assets = list_api(f"{staging_endpoint}/assets")
        if not assets_match([asset for asset in staged_assets if asset["name"] in expected],
                            expected):
            raise ValueError("Development staging draft does not contain the expected uploaded assets")
        for asset in staged_assets:
            if asset["name"] not in expected:
                gh("api", "--method", "DELETE", f"{endpoint}/assets/{asset['id']}")

        # Keep the old public release available until every replacement asset
        # is ready. Keep the draft if any step of the swap fails so CI can retry.
        if release:
            gh("api", "--method", "DELETE", f"{endpoint}/{release['id']}")
        # Publishing creates a missing tag. GitHub ignores target_commitish
        # when the tag already exists, including after deleting a release.
        if tag and tag["object"]["sha"] != commit:
            gh("api", "--method", "PATCH", f"repos/{repo}/git/refs/tags/{DEV_TAG}",
               "-f", "sha=" + commit, "-F", "force=true")
        gh("api", "--method", "PATCH", staging_endpoint,
           "-f", f"tag_name={DEV_TAG}", "-f", f"target_commitish={commit}",
           "-f", f"name={RELEASE_TITLE}", "-f", f"body={notes}",
           "-F", "draft=false", "-F", "prerelease=true", "-f", "make_latest=false")
    print(install)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", required=True)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--wheel-dir", type=Path, required=True)
    parser.add_argument("--archive-dir", type=Path)
    parser.add_argument("--require-platform", action="append", default=[])
    parser.add_argument("--require-target", action="append", default=[])
    args = parser.parse_args()
    archives = [] if args.archive_dir is None else sorted(
        [*args.archive_dir.glob("*.tar.gz"), *args.archive_dir.glob("*.zip")])
    publish(args.repo, args.commit, sorted(args.wheel_dir.glob("*.whl")), args.require_platform,
            archives, args.require_target)


if __name__ == "__main__":
    main()
