"""Classify the Git inventory before applying any language tools."""

from pathlib import Path
import re
import subprocess

LANGUAGES = {
    ".c": "c",
    ".h": "header",
    ".inc": "fragment",
    ".def": "definitions",
    ".py": "python",
    ".js": "javascript",
    ".cjs": "javascript",
    ".sh": "shell",
    ".css": "css",
    ".html": "html",
    ".yaml": "yaml",
    ".yml": "yaml",
    ".spec": "rpm",
    ".te": "selinux",
    ".fc": "selinux",
    ".service": "systemd",
}
C_INPUTS = {"c", "header", "fragment", "definitions"}
EXCLUSIONS = {
    "vendor": "別配布物。依存更新時に再確認",
    "generated": "生成物。normalized_fields.py と生成元を検査",
    "resource": "表示・翻訳の空白とバイト列を維持。資源検査で照合",
    "record": "保存済みの証跡。再整形で記録を変えない",
    "data": "設定・文書・素材。形式変更時に再分類",
}
DATA_FILES = {
    ".editorconfig",
    ".clang-format",
    ".clang-format-ignore",
    ".gitattributes",
    ".gitignore",
    ".git-blame-ignore-revs",
    ".github/ssh/production_config",
    ".github/ssh/production_known_hosts",
    "Doxyfile",
    "LICENSE",
    "docs/manual/LICENSE",
    "liner_notes.rc.conf.example",
    "linux/liner-notes.env",
}


def protected_kind(name):
    """Recognize byte-sensitive trees and generated files before inspecting script hints."""
    if name.startswith(("third_party/", "webui/static/xterm")):
        return "vendor"
    if name == "src/storage_normalized_fields.inc":
        return "generated"
    if name.startswith(("resources/", "help/", "menus/", "src/locales/", "webui/messages/")):
        return "resource"
    if name.startswith("evidence/"):
        return "record"
    return None


def interpreter_kind(name, first_line):
    """An explicit but unknown interpreter must not fall through to package metadata."""
    if b"python" in first_line:
        return "python"
    if re.search(rb"(?:/|\s)(?:ba|da|k)?sh\b", first_line):
        return "shell"
    raise ValueError(f"Unclassified interpreter: {name}")


def classify(path, first_line):
    """Return the language or the reason this path is outside mechanical review."""
    name = path.as_posix()
    protected = protected_kind(name)
    if protected is not None:
        return protected
    if path.name == "Makefile" or name == "debian/rules" or path.suffix == ".mk":
        return "make"
    if path.suffix in LANGUAGES:
        return LANGUAGES[path.suffix]
    if first_line.startswith(b"#!"):
        return interpreter_kind(name, first_line)
    if name.startswith("linux/apparmor/"):
        return "apparmor"
    if name.startswith("solaris/") and path.suffix == ".xml":
        return "smf"
    if path.suffix in {".md", ".txt", ".json", ".csv", ".log", ".tsv", ".png", ".toml", ".conf"}:
        return "data"
    if name.startswith("debian/") or name.startswith("ports/"):
        return "package"
    if name in DATA_FILES:
        return "data"
    raise ValueError(f"Review new file type before extending scope: {name}")


def source_kind(name, data):
    """Use the same bounded first line in the audit and all formatting passes."""
    return classify(Path(name), data[:160].split(b"\n", 1)[0])


def inventory(root):
    """Use only tracked files. Do not follow a link outside the source tree."""
    listing = subprocess.check_output(["git", "ls-files", "-z"], cwd=root)
    files = {}
    for name in listing.decode("utf-8").split("\0"):
        if not name:
            continue
        path = root / name
        if not path.resolve(strict=True).is_relative_to(root) or path.is_symlink():
            raise ValueError(f"Unsupported link: {name}")
        files[name] = path.read_bytes()
    if not files or "Makefile" not in files:
        raise ValueError("Missing repository inventory or Makefile")
    return files


def materialize(directory, files, *, names=None, error_prefix="Unsafe path "):
    """Write a byte-for-byte copy of the selected snapshot inside a private directory."""
    if names is None:
        names = files
    for name in names:
        path = directory / name
        if not path.resolve().is_relative_to(directory):
            raise ValueError(f"{error_prefix}{name}")
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(files[name])


def quoted_includes(files):
    """Resolve each quoted include next to its source first, then under src."""
    included = set()
    for name, data in files.items():
        source = Path(name)
        if source.suffix not in {".h", ".c", ".inc", ".def"}:
            continue
        for ref in re.findall(rb'^\s*#\s*include\s*"([^"]+)"', data, re.MULTILINE):
            target = ref.decode("utf-8")
            local = (source.parent / target).as_posix()
            if local in files:
                included.add(local)
                continue
            shared = (Path("src") / target).as_posix()
            if shared in files:
                included.add(shared)
    return included


def probe_references(files):
    """Collect possible C test names from scripts and CI, even outside the Makefile."""
    probes = set()
    for name, data in files.items():
        if name.endswith((".py", ".yml", ".sh")):
            for target in re.findall(rb"\b[\w-]+\.c\b", data):
                probes.add("tests/" + target.decode("ascii"))
    return probes


def build_inputs(files):
    """Separate Makefile references from quoted includes. Never infer reachability from a suffix."""
    make = files["Makefile"].decode("utf-8")
    inputs = set(re.findall(r"\b(?:src|tests|solaris)/[\w./-]+\.(?:c|h|inc|def)\b", make))
    return inputs, quoted_includes(files), probe_references(files)
