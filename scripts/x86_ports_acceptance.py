"""Verify the FreeBSD 14 i386 Python Link runtime and its distributed Ports packages.

The caller authenticates candidate/evidence provenance before invoking this check.
Read archive members in place. Never install packages or execute their contents.
"""

import hashlib
import json
import os
import re
import stat
import subprocess
import sys
import tarfile
from contextlib import contextmanager
from pathlib import Path


PORTS_COMMIT = "d275435bb2ee37a6b3c47d9e90b5e684d4963788"
PLATFORM = "freebsd14-i386"
ABI = "FreeBSD:14:i386"
PORTS = {
    "openssl": ("3.5.10_1,1", "security/openssl"),
    "python312": ("3.12.16_1", "lang/python312"),
    "py312-cryptography": ("50.0.2_1,1", "security/py-cryptography"),
}
TLS = {"/usr/local/lib/libcrypto.so.17", "/usr/local/lib/libssl.so.17"}
SSL_MODULE = "/usr/local/lib/python3.12/lib-dynload/_ssl.cpython-312.so"
RUST_MODULE = "/usr/local/lib/python3.12/site-packages/cryptography/hazmat/bindings/_rust.abi3.so"
BBS_RUNTIME = "/usr/local/sbin/liner-notes"
MEMBERS = {
    "openssl": TLS,
    "python312": {"/usr/local/bin/python3.12", SSL_MODULE},
    "py312-cryptography": {RUST_MODULE},
    "liner-notes": {
        BBS_RUNTIME,
        "/usr/local/bin/liner-notes-link",
        "/usr/local/share/liner-notes/scripts/link_service.py",
    },
}


def release_filename(name):
    version = PORTS[name][0].replace(",", "-epoch")
    return f"{name}-{version}-{PLATFORM}.pkg"


def require(condition, message):
    if not condition:
        raise ValueError("FreeBSD Ports acceptance: " + message)


def unique_object(pairs):
    obj = dict(pairs)
    require(len(obj) == len(pairs), "duplicate JSON key")
    return obj


def regular_path(path, *, directory=False):
    """Reject symlinks (including parent components) and Windows reparse points."""
    for item in (*path.parents, path):
        mode = item.lstat()
        require(
            not stat.S_ISLNK(mode.st_mode)
            and not (getattr(mode, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT),
            f"linked evidence path: {item.name}",
        )
    require(path.is_dir() if directory else path.is_file(), f"wrong file type: {path.name}")
    return path


def receipt(path):
    regular_path(path)
    require(0 < path.stat().st_size <= 2 * 1024 * 1024, f"unexpected size: {path.name}")
    return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique_object)


@contextmanager
def pkg_stream(path, expected):
    # The subprocess reads the same OS offset as this handle. A buffered prefix read
    # could leave it several KiB into the compressed frame even after Python seek(0).
    with path.open("rb", buffering=0) as raw:
        require(
            os.fstat(raw.fileno()).st_size == expected["size"]
            and type(expected["size"]) is int
            and 0 < expected["size"] <= 256 * 1024 * 1024,
            f"{path.name} archive size mismatch",
        )
        require(
            hashlib.file_digest(raw, "sha256").hexdigest() == expected["sha256"],
            f"{path.name} archive digest mismatch",
        )
        raw.seek(0)
        magic = raw.read(4)
        raw.seek(0)
        if magic != b"\x28\xb5\x2f\xfd" or sys.version_info >= (3, 14):
            with tarfile.open(fileobj=raw, mode="r|*") as archive:
                yield archive
            return
        # Python 3.11–3.13 have no zstd tar reader. Use the release runner's zstd.
        with subprocess.Popen(["zstd", "-dq", "-c"], stdin=raw, stdout=subprocess.PIPE) as process:
            try:
                with tarfile.open(fileobj=process.stdout, mode="r|") as archive:
                    yield archive
                while process.stdout.read(65536):
                    pass
                require(process.wait() == 0, "damaged compressed pkg")
            finally:
                process.stdout.close()
                if process.poll() is None:
                    process.kill()


def _member_digest(data, name, member_name):
    """Include the bytes consumed by the ELF check in the streaming digest."""
    header = data.read(20)
    if name != "liner-notes" or member_name == BBS_RUNTIME:
        require(
            header[:8] == b"\x7fELF\x01\x01\x01\x09"
            and header[18:20] == b"\x03\x00",
            f"{member_name} is not a FreeBSD i386 ELF",
        )
    return hashlib.file_digest(
        data, lambda: hashlib.sha256(header)
    ).hexdigest()


def _check_pkg_identity(name, version, origin, manifest, members):
    require(
        isinstance(manifest, dict) and members.keys() == MEMBERS[name], f"{name} incomplete archive"
    )
    require(
        (
            manifest["name"],
            manifest["version"],
            manifest["origin"],
            manifest["abi"],
            manifest["arch"],
        )
        == (name, version, origin, ABI, "freebsd:14:x86:32"),
        f"{name} archive identity mismatch",
    )


def inspect_pkg(path, name, version, origin, expected):
    regular_path(path)
    members = {}
    manifest = None
    with pkg_stream(path, expected) as archive:
        for member in archive:
            require(
                member.offset_data + member.size <= 768 * 1024 * 1024,
                f"unexpected unpacked size for {name}",
            )
            if member.name != "+COMPACT_MANIFEST" and member.name not in MEMBERS[name]:
                continue
            require(
                member.isfile() and not member.issparse() and 0 < member.size <= 64 * 1024 * 1024,
                f"{name} invalid selected archive member",
            )
            with archive.extractfile(member) as data:
                if member.name == "+COMPACT_MANIFEST":
                    require(
                        manifest is None and member.size <= 1024 * 1024, f"{name} invalid manifest"
                    )
                    manifest = json.load(data, object_pairs_hook=unique_object)
                else:
                    require(member.name not in members, f"{name} duplicate archive member")
                    members[member.name] = _member_digest(data, name, member.name)
    _check_pkg_identity(name, version, origin, manifest, members)
    return manifest, members


def check_runtime(link, source_sha):
    bsd, peer = link["freebsd_i386"], link["linux_amd64"]
    runtime = bsd["ports_openssl"]
    require(
        all(item["source_sha"] == source_sha for item in (link, bsd, peer, runtime))
        and runtime["ports_commit"] == PORTS_COMMIT,
        "source or Ports revision mismatch",
    )
    require(
        (bsd["machine"], bsd["elf_class"], bsd["python_pointer_bits"]) == ("i386", 1, 32)
        and re.fullmatch(r"FreeBSD 14\.5-RELEASE(?:-p[0-9]+)?", bsd["os"])
        and (peer["machine"], peer["elf_class"], peer["python_pointer_bits"]) == ("x86_64", 2, 64),
        "unexpected link peer platform",
    )
    require(
        link["cleanup"] is True
        and bsd["signed_reply_from_amd64"] is True
        and bsd["post_while_peer_stopped_then_reply"] is True
        and peer["signed_parent_from_i386"] is True
        and peer["outage_resync_confirmed"] is True,
        "signed parent/reply, resync or cleanup incomplete",
    )
    for station, minimum in ((bsd, 2), (peer, 4)):
        count = station["independently_verified_ed25519_peer_events"]
        require(
            type(count) is int
            and count >= minimum
            and station["peer_certificate_pinned"] is True
            and station["separate_daemon"] is True,
            "missing peer authentication or signed events",
        )
    require(
        all(type(runtime[key]) is int and runtime[key] > 0 for key in ("daemon_pid", "daemon_uid")),
        "missing unprivileged live daemon",
    )
    openssl = "OpenSSL 3.5.10 1 Dec 2026"
    require(
        runtime["python"] == "3.12.16"
        and runtime["cryptography"] == "50.0.2"
        and runtime["python_ssl"] == runtime["cryptography_openssl"] == openssl
        and runtime["python_ssl_api"] == runtime["python_ssl_runtime"] == [3, 5, 0, 10, 0]
        and runtime["cryptography_openssl_number"] == "0x305000a0",
        "unexpected live TLS versions",
    )
    ldd = runtime["module_ldd"]
    require(
        set(runtime["procstat_libraries"]) == TLS
        and set(ldd) == {SSL_MODULE, RUST_MODULE}
        and set(ldd[SSL_MODULE]) == TLS
        and {"/usr/local/lib/libcrypto.so.17"} <= set(ldd[RUST_MODULE]) <= TLS,
        "unexpected live daemon or Python extension library path",
    )
    return runtime


def _check_build_receipt(build, source_sha):
    require(
        build["source_sha"] == source_sha
        and build["ports_commit"] == PORTS_COMMIT
        and build["freebsd_abi"] == ABI
        and build["ssl_default"] == "openssl"
        and build["lease_released"] is True
        and build["packages"].keys() == PORTS.keys(),
        "unexpected dependencies build receipt",
    )


def _checked_inventory(folder, runtime):
    archives = runtime["package_archives"]
    live_files = runtime["verified_package_files"]
    require(
        archives.keys() == MEMBERS.keys() and live_files.keys() == set.union(*MEMBERS.values()),
        "unexpected live package inventory",
    )
    binary_folder = regular_path(folder / "ports-packages", directory=True)
    require(
        {entry.name for entry in binary_folder.iterdir()} == {release_filename(n) for n in PORTS},
        "missing or unexpected Ports package files",
    )
    return archives, live_files, binary_folder


def _bbs_candidate(measured, bbs_pkg_sha256, bbs_pkg_path):
    version, origin = measured["version"], "comms/liner-notes"
    require(
        re.fullmatch(r"[0-9][A-Za-z0-9.+_~-]*", version)
        and measured["filename"] == f"liner-notes-{version}-{PLATFORM}.pkg"
        and measured["sha256"] == bbs_pkg_sha256,
        "BBS candidate mismatch",
    )
    path = Path(bbs_pkg_path).absolute()
    require(path.name == measured["filename"], "unexpected BBS candidate filename")
    return version, origin, path


def _ports_candidate(name, measured, build, binary_folder):
    version, origin = PORTS[name]
    built = build["packages"][name]
    require(
        measured["filename"] == name + ".pkg"
        and all(
            built[k] == measured[k] for k in ("filename", "origin", "size", "sha256", "version")
        ),
        f"{name} installed archive differs from build receipt",
    )
    path = binary_folder / release_filename(name)
    return version, origin, path


def _check_installed_files(name, version, members, live_files):
    for member, digest in members.items():
        measured_file = live_files[member]
        require(
            measured_file["owner_pkg"] == f"{name}-{version}"
            and measured_file["sha256"] == digest
            and measured_file["mapped_in_daemon"] is (name != "liner-notes"),
            f"live owner, digest or mapping differs for {member}",
        )


def _check_port_dependencies(name, manifest, build):
    deps = manifest.get("deps", {})
    require(
        sorted(deps) == sorted(build["packages"][name]["dependencies"]),
        f"{name} build dependencies differ from archive",
    )
    for dep in {
        "python312": ("openssl",),
        "py312-cryptography": ("openssl", "python312"),
    }.get(name, ()):
        require(
            (deps[dep]["version"], deps[dep]["origin"]) == PORTS[dep],
            f"{name} has an inconsistent {dep} package dependency",
        )


def verify_ports_dependencies(folder, source_sha, bbs_pkg_sha256, *, bbs_pkg_path):
    """Return release metadata only after checking both receipts and the four real pkg files."""
    folder = regular_path(Path(folder).absolute(), directory=True)
    require(
        re.fullmatch(r"[0-9a-f]{40}", source_sha) and re.fullmatch(r"[0-9a-f]{64}", bbs_pkg_sha256),
        "invalid source or BBS digest",
    )
    try:
        build = receipt(folder / "dependencies.json")
        link = receipt(folder / "SIGNED-LINK.json")
        runtime = check_runtime(link, source_sha)
        _check_build_receipt(build, source_sha)
        archives, live_files, binary_folder = _checked_inventory(folder, runtime)
        packages = {}
        for name, measured in archives.items():
            if name == "liner-notes":
                version, origin, path = _bbs_candidate(measured, bbs_pkg_sha256, bbs_pkg_path)
            else:
                version, origin, path = _ports_candidate(name, measured, build, binary_folder)
            require(
                measured["version"] == version and measured["origin"] == origin,
                f"{name} measured identity mismatch",
            )
            manifest, members = inspect_pkg(path, name, version, origin, measured)
            _check_installed_files(name, version, members, live_files)
            if name == "liner-notes":
                require(
                    link["freebsd_i386"]["runtime_sha256"] == members[BBS_RUNTIME],
                    "live BBS runtime differs from package",
                )
                continue
            _check_port_dependencies(name, manifest, build)
            packages[name] = {
                "filename": path.name,
                "binary_path": f"{PLATFORM}/ports-packages/{path.name}",
                "version": version,
                "origin": origin,
                "abi": ABI,
                "size": measured["size"],
                "sha256": measured["sha256"],
                "source_url": f"https://cgit.freebsd.org/ports/tree/{origin}?id={PORTS_COMMIT}",
            }
        return {
            "profile": "freebsd14-i386-ports-openssl-link",
            "source_sha": source_sha,
            "ports_commit": PORTS_COMMIT,
            "bbs_pkg_sha256": bbs_pkg_sha256,
            "architecture": "i386",
            "abi": ABI,
            "os_version": link["freebsd_i386"]["os"],
            "version": archives["liner-notes"]["version"],
            "packages": packages,
            "scope": "Python BBS link service with Ports OpenSSL 3.5.10",
            "limitations": [
                "The base OpenSSL used by the BBS ELF and memberctl is outside this profile."
            ],
        }
    except (AttributeError, KeyError, TypeError, tarfile.TarError, EOFError) as error:
        raise ValueError("Malformed FreeBSD Ports acceptance evidence or package") from error
