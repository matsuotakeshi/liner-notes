"""Verify the signed-link receipt against packaged payloads without running any ELF."""

from contextlib import contextmanager
import hashlib
import io
import json
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from x86_ports_acceptance import (
    ABI,
    BBS_RUNTIME,
    MEMBERS,
    PLATFORM,
    PORTS,
    PORTS_COMMIT,
    RUST_MODULE,
    SSL_MODULE,
    TLS,
    release_filename,
    verify_ports_dependencies,
)

SHA = "c" * 40
ELF = bytes.fromhex("7f454c4601010109000000000000000003000300")


def add_bytes(archive, name, content):
    member = tarfile.TarInfo(name)
    member.size = len(content)
    archive.addfile(member, io.BytesIO(content))


@contextmanager
def changed_field(record, key, value):
    """Restore the original evidence even when a rejection check fails."""
    saved = record[key]
    record[key] = value
    try:
        yield
    finally:
        record[key] = saved


class PortsAcceptanceTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve() / PLATFORM
        self.binaries = self.root / "ports-packages"
        self.binaries.mkdir(parents=True)
        self.bbs = self.root.parent / "liner-notes-0.77-freebsd14-i386.pkg"
        self.prepare_build()
        self.prepare_runtime()
        self.prepare_link()
        for name in MEMBERS:
            self.make_package(name)
        self.bbs_digest = self.runtime["package_archives"]["liner-notes"]["sha256"]

    def prepare_build(self):
        self.build = {
            "source_sha": SHA,
            "ports_commit": PORTS_COMMIT,
            "ssl_default": "openssl",
            "freebsd_abi": ABI,
            "lease_released": True,
            "packages": {},
        }

    def prepare_runtime(self):
        tls = "OpenSSL 3.5.10 1 Dec 2026"
        self.runtime = {
            "ports_commit": PORTS_COMMIT,
            "source_sha": SHA,
            "daemon_pid": 53,
            "daemon_uid": 1001,
            "python": "3.12.16",
            "cryptography": "50.0.2",
            "python_ssl": tls,
            "cryptography_openssl": tls,
            "python_ssl_api": [3, 5, 0, 10, 0],
            "python_ssl_runtime": [3, 5, 0, 10, 0],
            "cryptography_openssl_number": "0x305000a0",
            "procstat_libraries": sorted(TLS),
            "module_ldd": {
                RUST_MODULE: ["/usr/local/lib/libcrypto.so.17"],
                SSL_MODULE: sorted(TLS),
            },
            "verified_package_files": {},
            "package_archives": {},
        }

    def prepare_link(self):
        peer = {"source_sha": SHA, "peer_certificate_pinned": True, "separate_daemon": True}
        self.link = {
            "source_sha": SHA,
            "cleanup": True,
            "freebsd_i386": dict(
                peer,
                machine="i386",
                os="FreeBSD 14.5-RELEASE-p5",
                elf_class=1,
                python_pointer_bits=32,
                ports_openssl=self.runtime,
                signed_reply_from_amd64=True,
                post_while_peer_stopped_then_reply=True,
                independently_verified_ed25519_peer_events=2,
            ),
            "linux_amd64": dict(
                peer,
                machine="x86_64",
                elf_class=2,
                python_pointer_bits=64,
                signed_parent_from_i386=True,
                outage_resync_confirmed=True,
                independently_verified_ed25519_peer_events=4,
            ),
        }

    def make_package(self, name, *, abi=ABI, manifest_version=None, binary=ELF):
        version, origin = PORTS.get(name, ("0.77", "comms/liner-notes"))
        needs = {
            "openssl": [],
            "python312": ["openssl"],
            "py312-cryptography": ["python312", "openssl"],
        }
        deps = {n: {"version": PORTS[n][0], "origin": PORTS[n][1]} for n in needs.get(name, ())}
        meta = {
            "name": name,
            "version": manifest_version or version,
            "origin": origin,
            "abi": abi,
            "arch": "freebsd:14:x86:32",
            "deps": deps,
        }
        path = self.bbs if name == "liner-notes" else self.binaries / release_filename(name)
        with tarfile.open(path, "w:xz") as archive:
            add_bytes(archive, "+COMPACT_MANIFEST", json.dumps(meta).encode())
            for member in sorted(MEMBERS[name]):
                content = binary + member.encode()
                add_bytes(archive, member, content)
                digest = hashlib.sha256(content).hexdigest()
                self.runtime["verified_package_files"][member] = {
                    "owner_pkg": f"{name}-{version}",
                    "sha256": digest,
                    "mapped_in_daemon": name != "liner-notes",
                }
                if member == BBS_RUNTIME:
                    self.link["freebsd_i386"]["runtime_sha256"] = digest
        item = {
            "filename": self.bbs.name if name == "liner-notes" else name + ".pkg",
            "version": version,
            "origin": origin,
            "size": path.stat().st_size,
            "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        }
        self.runtime["package_archives"][name] = item
        if name in PORTS:
            self.build["packages"][name] = dict(item, dependencies=sorted(deps))

    def verify(self):
        (self.root / "dependencies.json").write_text(json.dumps(self.build), encoding="utf-8")
        (self.root / "SIGNED-LINK.json").write_text(json.dumps(self.link), encoding="utf-8")
        return verify_ports_dependencies(self.root, SHA, self.bbs_digest, bbs_pkg_path=self.bbs)

    def test_verified_packages_have_separate_sources_and_binary_paths(self):
        summary = self.verify()
        self.assertEqual(summary["packages"].keys(), PORTS.keys())
        self.assertEqual(summary["bbs_pkg_sha256"], self.bbs_digest)
        for name, package in summary["packages"].items():
            self.assertEqual(
                (self.root.parent / package["binary_path"]).read_bytes(),
                (self.binaries / release_filename(name)).read_bytes(),
            )
            self.assertIn(PORTS_COMMIT, package["source_url"])
            self.assertEqual(package["sha256"], self.build["packages"][name]["sha256"])

    def test_other_source_or_ports_revision_rejected(self):
        for obj, key in (
            (self.link, "source_sha"),
            (self.link["linux_amd64"], "source_sha"),
            (self.runtime, "source_sha"),
            (self.build, "source_sha"),
            (self.runtime, "ports_commit"),
            (self.build, "ports_commit"),
        ):
            with self.subTest(key=key), changed_field(obj, key, "7" * 40):
                with self.assertRaises(ValueError):
                    self.verify()

    def test_wrong_bbs_digest_or_runtime_rejected(self):
        self.bbs_digest = "0" * 64
        with self.assertRaisesRegex(ValueError, "BBS candidate"):
            self.verify()
        self.bbs_digest = self.runtime["package_archives"]["liner-notes"]["sha256"]
        self.link["freebsd_i386"]["runtime_sha256"] = "f" * 64
        with self.assertRaisesRegex(ValueError, "live BBS runtime"):
            self.verify()

    def test_same_version_archive_replacement_rejected(self):
        path = self.binaries / release_filename("openssl")
        data = path.read_bytes()
        path.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
        with self.assertRaisesRegex(ValueError, "archive digest"):
            self.verify()

    @unittest.skipUnless(shutil.which("zstd"), "external zstd is not installed")
    def test_external_zstd_reads_pkg_from_its_first_byte(self):
        path = self.binaries / release_filename("python312")
        with tarfile.open(path, "r:xz") as archive, io.BytesIO() as buffer:
            with tarfile.open(fileobj=buffer, mode="w") as plain:
                for member in archive:
                    plain.addfile(member, archive.extractfile(member))
            compressed = subprocess.check_output(["zstd", "-qc"], input=buffer.getvalue())
        path.write_bytes(compressed)
        for item in (
            self.build["packages"]["python312"],
            self.runtime["package_archives"]["python312"],
        ):
            item.update(size=len(compressed), sha256=hashlib.sha256(compressed).hexdigest())
        with patch.object(sys, "version_info", (3, 12)):
            self.assertEqual(self.verify()["packages"]["python312"]["size"], len(compressed))

    def test_wrong_inner_version_abi_and_elf_rejected_even_with_agreeing_receipts(self):
        for kwargs in (
            {"manifest_version": "3.0.22"},
            {"abi": "FreeBSD:14:amd64"},
            {"binary": ELF[:4] + b"\x02" + ELF[5:]},
        ):
            with self.subTest(kwargs=kwargs):
                self.make_package("openssl", **kwargs)
                with self.assertRaises(ValueError):
                    self.verify()

    def test_mapping_owner_and_contents_verified_individually(self):
        measured = self.runtime["verified_package_files"][SSL_MODULE]
        for key, value in (
            ("mapped_in_daemon", False),
            ("owner_pkg", "python312-3.12.16"),
            ("sha256", "e" * 64),
        ):
            with self.subTest(key=key), changed_field(measured, key, value):
                with self.assertRaisesRegex(ValueError, "live owner, digest or mapping"):
                    self.verify()
        self.runtime["procstat_libraries"].append("/usr/lib/libssl.so.30")
        with self.assertRaisesRegex(ValueError, "live daemon"):
            self.verify()

    def test_signed_resync_and_cleanup_required(self):
        self.link["linux_amd64"]["outage_resync_confirmed"] = False
        with self.assertRaises(ValueError):
            self.verify()
        self.link["linux_amd64"]["outage_resync_confirmed"] = True
        self.build["lease_released"] = False
        with self.assertRaises(ValueError):
            self.verify()

    def test_untrusted_filenames_and_extra_packages_rejected(self):
        self.runtime["package_archives"]["python312"]["filename"] = "../python312.pkg"
        with self.assertRaises(ValueError):
            self.verify()
        self.runtime["package_archives"]["python312"]["filename"] = "python312.pkg"
        (self.binaries / "unmeasured.pkg").touch()
        with self.assertRaisesRegex(ValueError, "unexpected Ports package files"):
            self.verify()

    def test_linked_package_rejected(self):
        original = self.binaries / release_filename("python312")
        destination = original.rename(self.root / "moved.pkg")
        try:
            original.symlink_to(destination)
        except OSError as error:
            self.skipTest(f"symlinks unavailable: {error}")
        with self.assertRaisesRegex(ValueError, "linked evidence"):
            self.verify()


if __name__ == "__main__":
    unittest.main()
