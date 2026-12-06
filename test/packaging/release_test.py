import hashlib
import json
from io import BytesIO
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from utils.packaging.dev_version import development_version
from utils.packaging.check_wheels import check_binary
from utils.packaging.check_install import check_windows_dlls
from utils.packaging.publish_dev import publish, validate_archives, validate_wheels


def wheels(version="0.1.0.dev12"):
    return [Path(f"{name}-{version}-py2.py3-none-manylinux_2_39_{arch}.whl")
            for arch in ("x86_64", "aarch64") for name in ("talos_sv", "talos_sv_runtime")]


class DevReleaseRepository:
    endpoint = "repos/owner/repo/releases"
    ref_endpoint = "repos/owner/repo/git/refs/tags/dev"

    def __init__(self, tag_commit=None):
        self.tag_commit = tag_commit
        self.releases = {}
        self.assets = {}
        self.contents = {}
        self.calls = []
        self.next_id = 1

    def release(self, tag, commit, draft=False, name="Development binaries"):
        release_id = self.next_id
        self.next_id += 1
        self.releases[release_id] = {
            "id": release_id, "tag_name": tag, "target_commitish": commit,
            "draft": draft, "prerelease": True, "name": name,
        }
        self.assets[release_id] = {}
        return release_id

    def attach(self, release, name, data=b"binary", label=""):
        asset_id = self.next_id
        self.next_id += 1
        self.contents[asset_id] = data
        self.assets[release][name] = {
            "id": asset_id, "name": name, "label": label, "state": "uploaded",
            "size": len(data), "digest": "sha256:" + hashlib.sha256(data).hexdigest(),
        }

    def __call__(self, *args, output=None):
        self.calls.append(args)
        if args[:3] == ("api", "--paginate", "--slurp"):
            if args[3] == self.endpoint:
                items = self.releases.values()
            else:
                release_id = int(args[3].split("/")[-2])
                items = self.assets[release_id].values()
            return json.dumps([list(items)])
        if args == ("api", "repos/owner/repo/git/matching-refs/tags/dev"):
            return json.dumps([{"ref": "refs/tags/dev", "object": {"sha": self.tag_commit}}]
                              if self.tag_commit else [])
        if output:
            output.write_bytes(self.contents[int(args[1].split("/")[-1])])
            return ""
        if args[:2] == ("release", "upload"):
            tag, *files = args[2:args.index("--repo")]
            release = next(item for item in self.releases.values() if item["tag_name"] == tag)
            assert release["draft"] and tag == "dev-staging"
            for file in files:
                name, _, label = str(file).partition("#")
                path = Path(name)
                self.attach(release["id"], path.name, path.read_bytes(), label)
            return ""
        method, url = args[2:4]
        if method == "DELETE":
            resource_id = int(url.split("/")[-1])
            if "/assets/" in url:
                for assets in self.assets.values():
                    for name, asset in list(assets.items()):
                        if asset["id"] == resource_id:
                            del assets[name]
            else:
                del self.releases[resource_id]
                del self.assets[resource_id]
            return ""
        fields = dict(value.split("=", 1) for value in args[5::2])
        if method == "POST" and url == self.endpoint:
            assert fields["draft"] == fields["prerelease"] == "true"
            release_id = self.release(fields["tag_name"], fields["target_commitish"],
                                      draft=True, name=fields["name"])
            return json.dumps(self.releases[release_id])
        if method == "PATCH" and url == self.ref_endpoint:
            assert self.tag_commit is not None
            self.tag_commit = fields["sha"]
            return ""
        if method == "PATCH" and url.startswith(self.endpoint + "/"):
            release = self.releases[int(url.split("/")[-1])]
            assert release["draft"] and fields["draft"] == "false"
            assert fields["prerelease"] == "true" and fields["make_latest"] == "false"
            assert all(item["tag_name"] != fields["tag_name"] for item in self.releases.values())
            assert self.tag_commit in (None, fields["target_commitish"])
            self.tag_commit = fields["target_commitish"]
            release.update(fields, draft=False, prerelease=True)
            return json.dumps(release)
        raise AssertionError(f"Unexpected GitHub call {args!r}")


class VersionTest(unittest.TestCase):
    def test_bump_and_rerun(self):
        self.assertEqual(development_version("0.1.0\n", 1793232000), "0.1.0.dev1793232000")
        self.assertEqual(development_version("0.1.0.dev1793232000\n", 1793232000),
                         "0.1.0.dev1793232000")
        self.assertEqual(development_version("0.2.0.dev0", 1793232001), "0.2.0.dev1793232001")

    def test_invalid_versions(self):
        for value in ("", "0.1", "0.1.0\nmalformed", "0.1.0.devx"):
            with self.subTest(value=value), self.assertRaises(ValueError):
                development_version(value, 12)


class ReleaseTest(unittest.TestCase):
    def local_files(self, paths):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        files = [Path(temporary.name) / path.name for path in paths]
        for file in files:
            file.write_bytes(file.name.encode())
        return files

    def test_windows_packages_reject_icu_dlls(self):
        check_windows_dlls(["bin/libxml2.dll", "bin/iconv.dll", "bin/vcruntime140.dll"])
        for name in ("talos_sv/bin/icudt78.dll", "bin/ICUUC78.DLL"):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "without ICU"):
                check_windows_dlls([name])

    def test_windows_staging_uses_sdk_xml_without_icu(self):
        script = Path(__file__).resolve().parents[2] / "cmake/StageWindowsDLLs.cmake"
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            sdk = root / "sdk"
            (sdk / "bin").mkdir(parents=True)
            for name in ("libxml2.dll", "icudt78.dll", "icuuc78.dll",
                         "iconv.dll", "charset.dll", "vcruntime140.dll", "zstd.dll"):
                (sdk / "bin" / name).write_text("SDK " + name)
            output = root / "package/bin"
            subprocess.run(["cmake", "-DSDK=" + sdk.as_posix(),
                            "-DDIRECTORIES=" + output.as_posix(), "-P", str(script)],
                           check=True, capture_output=True, text=True)
            self.assertEqual({path.name for path in output.iterdir()},
                             {"libxml2.dll", "iconv.dll", "charset.dll",
                              "vcruntime140.dll", "zstd.dll"})
            self.assertEqual((output / "libxml2.dll").read_text(), "SDK libxml2.dll")

    def test_native_windows_architecture_must_match_tag(self):
        executable = bytearray(152)
        executable[:2] = b"MZ"
        struct.pack_into("<I", executable, 0x3C, 128)
        executable[128:132] = b"PE\0\0"
        struct.pack_into("<H", executable, 132, 0xAA64)
        check_binary(BytesIO(executable), "win_arm64")
        with self.assertRaises(ValueError):
            check_binary(BytesIO(executable), "win_amd64")

    def test_windows_wheels_reject_unstripped_executables(self):
        for machine, platform in ((0x8664, "win_amd64"), (0xAA64, "win_arm64")):
            with self.subTest(platform=platform):
                executable = bytearray(152)
                executable[:2] = b"MZ"
                struct.pack_into("<I", executable, 0x3C, 128)
                executable[128:132] = b"PE\0\0"
                struct.pack_into("<H", executable, 132, machine)
                struct.pack_into("<II", executable, 140, 152, 1)
                with self.assertRaisesRegex(ValueError, "must be stripped"):
                    check_binary(BytesIO(executable), platform)
                struct.pack_into("<II", executable, 140, 0, 0)
                check_binary(BytesIO(executable), platform)

    def test_old_rerun_cannot_roll_back_newer_release(self):
        repo = DevReleaseRepository("new")
        current = repo.release("dev", "new")
        repo.attach(current, wheels("0.1.0.dev13")[0].name)
        with patch("utils.packaging.publish_dev.gh", side_effect=repo) as remote:
            with self.assertRaisesRegex(ValueError, "newer development release"):
                publish("owner/repo", "abc123", wheels())
            self.assertEqual(remote.call_count, 2)

    def test_archive_platform_formats_and_versions(self):
        archives = [Path("talos-sv-0.1.0.dev12-x86_64-pc-windows-msvc.zip"),
                    Path("talos-sv-0.1.0.dev12-aarch64-unknown-linux-gnu.tar.gz")]
        validate_archives(archives, "0.1.0.dev12", ["x86_64-pc-windows-msvc"])
        for inputs in ([archives[0].with_suffix(".tar.gz")],
                       [Path("talos-sv-0.1.0.dev11-aarch64-unknown-linux-gnu.tar.gz")],
                       archives * 2, []):
            with self.subTest(inputs=inputs), self.assertRaises(ValueError):
                validate_archives(inputs, "0.1.0.dev12", ["x86_64-pc-windows-msvc"])

    def test_validate_complete_set(self):
        required = ["manylinux_2_39_" + arch for arch in ("x86_64", "aarch64")]
        self.assertEqual(validate_wheels(wheels(), required), "0.1.0.dev12")
        for inputs in ([], wheels("0.1.0"), wheels() + wheels("0.1.0.dev13"), wheels()[:2],
                       wheels()[:-1], wheels()[::2], wheels()[1::2]):
            with self.subTest(inputs=inputs), self.assertRaises(ValueError):
                validate_wheels(inputs, required)

    def test_reject_python_abi_and_unaudited_platform(self):
        for suffix in ("cp312-cp312-manylinux_2_39_x86_64", "py3-none-manylinux_2_39_x86_64",
                       "py2.py3-none-linux_x86_64", "py2.py3-none-any"):
            with self.subTest(suffix=suffix), self.assertRaises(ValueError):
                validate_wheels([Path("talos_sv-0.1.0.dev12-" + suffix + ".whl")], [])

    def test_replacement_stages_all_assets_before_deleting_current_release(self):
        repo = DevReleaseRepository("previous")
        current = repo.release("dev", "previous")
        for wheel in wheels("0.1.0.dev11"):
            repo.attach(current, wheel.name)
        repo.attach(current, "unrelated.zip", b"attachment", "Useful attachment")
        *wheel_files, archive = self.local_files(
            wheels() + [Path("talos-sv-0.1.0.dev12-x86_64-pc-windows-msvc.zip")])
        with patch("utils.packaging.publish_dev.gh", side_effect=repo):
            publish("owner/repo", "abc123", wheel_files, archives=[archive])
        self.assertEqual(len(repo.releases), 1)
        replacement = next(iter(repo.releases.values()))
        self.assertNotEqual(replacement["id"], current)
        self.assertEqual(replacement["tag_name"], "dev")
        self.assertFalse(replacement["draft"])
        self.assertEqual(repo.tag_commit, "abc123")
        assets = repo.assets[replacement["id"]]
        self.assertEqual(set(assets), {path.name for path in [*wheel_files, archive]}
                         | {"unrelated.zip"})
        self.assertEqual(repo.contents[assets["unrelated.zip"]["id"]], b"attachment")
        self.assertEqual(assets["unrelated.zip"]["label"], "Useful attachment")
        verify = ("api", "--paginate", "--slurp", f"{repo.endpoint}/{replacement['id']}/assets")
        delete = ("api", "--method", "DELETE", f"{repo.endpoint}/{current}")
        self.assertLess(repo.calls.index(verify), repo.calls.index(delete))

    def test_failed_upload_preserves_previous_assets(self):
        repo = DevReleaseRepository("previous")
        current = repo.release("dev", "previous")
        files = self.local_files(wheels())

        def fail_upload(*args):
            if args[:2] == ("release", "upload"):
                raise subprocess.CalledProcessError(1, "gh release upload")
            return repo(*args)

        with patch("utils.packaging.publish_dev.gh", side_effect=fail_upload):
            with self.assertRaises(subprocess.CalledProcessError):
                publish("owner/repo", "abc123", files)
        self.assertIn(current, repo.releases)
        self.assertEqual(repo.tag_commit, "previous")

    def test_bad_staged_digest_preserves_previous_release(self):
        repo = DevReleaseRepository("previous")
        current = repo.release("dev", "previous")
        files = self.local_files(wheels())

        def corrupt_upload(*args):
            result = repo(*args)
            if args[:2] == ("release", "upload"):
                draft = next(item for item in repo.releases.values() if item["draft"])
                repo.assets[draft["id"]][files[0].name]["digest"] = "sha256:wrong"
            return result

        with patch("utils.packaging.publish_dev.gh", side_effect=corrupt_upload):
            with self.assertRaisesRegex(ValueError, "expected uploaded assets"):
                publish("owner/repo", "abc123", files)
        self.assertIn(current, repo.releases)
        self.assertEqual(repo.tag_commit, "previous")

    def test_missing_archive_prevents_all_remote_changes(self):
        with patch("utils.packaging.publish_dev.gh") as remote:
            with self.assertRaises(ValueError):
                publish("owner/repo", "abc123", wheels(),
                        required_targets=["x86_64-pc-windows-msvc"])
            remote.assert_not_called()

    def test_first_publish_uploads_to_draft_before_publishing(self):
        repo = DevReleaseRepository()
        with patch("utils.packaging.publish_dev.gh", side_effect=repo):
            publish("owner/repo", "abc123", self.local_files(wheels()))
        release = next(iter(repo.releases.values()))
        self.assertEqual(release["tag_name"], "dev")
        self.assertFalse(release["draft"])
        self.assertEqual(repo.tag_commit, "abc123")
        self.assertIn("draft=false", repo.calls[-1])

    def test_retry_resumes_staged_release_after_promotion_failure(self):
        repo = DevReleaseRepository("previous")
        current = repo.release("dev", "previous")
        repo.attach(current, "unrelated.zip")
        files = self.local_files(wheels())

        def fail_promotion(*args, **kwargs):
            if args[:3] == ("api", "--method", "PATCH") and args[3].startswith(repo.endpoint):
                raise subprocess.CalledProcessError(1, "gh api PATCH release")
            return repo(*args, **kwargs)

        with patch("utils.packaging.publish_dev.gh", side_effect=fail_promotion):
            with self.assertRaises(subprocess.CalledProcessError):
                publish("owner/repo", "abc123", files)
        self.assertEqual(len(repo.releases), 1)
        staged_id = next(iter(repo.releases))
        self.assertTrue(repo.releases[staged_id]["draft"])
        repo.calls.clear()
        with patch("utils.packaging.publish_dev.gh", side_effect=repo):
            # A rerun for an older build must also be rejected during the gap
            # after the public release has been deleted.
            with self.assertRaisesRegex(ValueError, "newer development release"):
                publish("owner/repo", "previous", wheels("0.1.0.dev11"))
            publish("owner/repo", "abc123", files)
        self.assertEqual(list(repo.releases), [staged_id])
        self.assertFalse(repo.releases[staged_id]["draft"])
        self.assertIn("unrelated.zip", repo.assets[staged_id])
        self.assertFalse(any(call[:2] == ("release", "upload") for call in repo.calls))

    def test_rerun_with_same_binaries_leaves_published_release_in_place(self):
        files = self.local_files(wheels())
        repo = DevReleaseRepository("abc123")
        current = repo.release("dev", "abc123")
        for file in files:
            repo.attach(current, file.name, file.read_bytes())
        with patch("utils.packaging.publish_dev.gh", side_effect=repo):
            publish("owner/repo", "abc123", files)
        self.assertEqual(list(repo.releases), [current])
        self.assertEqual(len(repo.calls), 3)


if __name__ == "__main__":
    unittest.main()
