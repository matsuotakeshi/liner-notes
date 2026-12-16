"""Check shipped Web assets and query OSV for exact npm/PyPI versions."""

import argparse
import hashlib
import json
import re
import tarfile
from pathlib import Path
from urllib.request import Request, urlopen

ROOT = Path(__file__).resolve().parents[1]
ASSETS = {
    "@xterm/xterm": {
        "lib/xterm.js": "xterm.js",
        "css/xterm.css": "xterm.css",
        "LICENSE": "xterm-LICENSE",
    },
    "@xterm/addon-fit": {"lib/addon-fit.js": "xterm-fit.js", "LICENSE": "xterm-fit-LICENSE"},
}


def bundled_versions():
    directory = ROOT / "third_party"
    sources = json.loads((directory / "SOURCES.json").read_text(encoding="utf-8"))
    if sorted(source["package"] for source in sources) != sorted(ASSETS):
        raise ValueError("Bundled component inventory differs from the reviewed asset list")
    versions = []
    for source in sources:
        name, version = source["package"], source["version"]
        if not re.fullmatch(r"[A-Za-z0-9.+-]+\.tgz", source["archive"]):
            raise ValueError("Unexpected dependency archive name")
        archive = directory / source["archive"]
        with archive.open("rb") as payload:
            if hashlib.file_digest(payload, "sha256").hexdigest() != source["sha256"]:
                raise ValueError(f"Archive checksum mismatch for {name}")
        with tarfile.open(archive, "r:gz") as package:
            metadata = json.load(package.extractfile("package/package.json"))
            if (metadata["name"], metadata["version"]) != (name, version):
                raise ValueError(f"Package identity mismatch for {name}")
            if sorted(source["installed_files"]) != sorted(ASSETS[name].values()):
                raise ValueError(f"Installed file inventory differs for {name}")
            for member, filename in ASSETS[name].items():
                with package.extractfile("package/" + member) as original:
                    if (ROOT / "webui/static" / filename).read_bytes() != original.read():
                        raise ValueError(f"Bundled Web file differs from its source: {filename}")
        versions.append(("npm", name, version))
    return versions


def advisory_check(versions):
    queries = [
        {"package": {"ecosystem": ecosystem, "name": name}, "version": version}
        for ecosystem, name, version in versions
    ]
    request = Request(
        "https://api.osv.dev/v1/querybatch",
        json.dumps({"queries": queries}).encode(),
        headers={"Content-Type": "application/json"},
    )
    with urlopen(request, timeout=45) as response:
        results = json.load(response)["results"]
    if not isinstance(results, list) or len(results) != len(versions):
        raise ValueError("Incomplete OSV response")
    affected = False
    for component, result in zip(versions, results):
        if not isinstance(result, dict) or set(result) - {"vulns", "next_page_token"}:
            raise ValueError("Unexpected OSV result")
        advisories = sorted(item["id"] for item in result.get("vulns", []))
        print(*component, ", ".join(advisories) if advisories else "no match")
        affected |= bool(advisories or result.get("next_page_token"))
    if affected:
        raise SystemExit("Review the reported dependency advisories")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--pip-report", type=Path, help="Also check all resolved versions against OSV"
    )
    args = parser.parse_args()
    components = bundled_versions()
    if args.pip_report:
        report = json.loads(args.pip_report.read_text(encoding="utf-8"))
        if report.get("version") != "1" or not report.get("install"):
            raise ValueError("Missing pip resolution data")
        components.extend(
            ("PyPI", item["metadata"]["name"], item["metadata"]["version"])
            for item in report["install"]
        )
        advisory_check(components)
    else:
        print("Verified archives and shipped assets:", ", ".join(name for _, name, _ in components))
