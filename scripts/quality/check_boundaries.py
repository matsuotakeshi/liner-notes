"""Exercise actual architecture checks before and after formatting disposable trees."""

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from audit import ROOT, reference
from formatting import executable

TEST = Path("tests/test_session_boundaries.py")
# Each specimen must fail in the named test, independently of all other checks.
SPECIMENS = (
    (
        "session_mmm.c",
        "adapter_include_graph_and_calls_stay_above_storage",
        '# include "./members.h"',
    ),
    (
        "session_mmm.c",
        "adapter_include_graph_and_calls_stay_above_storage",
        "void probe(void) { sqlite3_open (0, 0); }",
    ),
    (
        "session_mmm.c",
        "core_contract_does_not_expose_worker_lifecycle",
        "void probe(Session *s) { s -> core . admin\n = 1; }",
    ),
    (
        "session_mmm.c",
        "core_contract_does_not_expose_worker_lifecycle",
        "void probe(Session *s) { s -> core . board_grants [ 1 ] = 1; }",
    ),
    (
        "session_mmm.c",
        "control_effects_do_not_parse_display_payload",
        'int probe(void) { return strcmp (\n completion -> text, "OK"); }',
    ),
    ("session_core.c", "operation_boundary_is_ui_independent", '# include "session_internal.h"'),
    (
        "session.c",
        "runtime_and_dispatcher_cannot_access_rtbbs_state",
        "void probe(Session *s) { s -> presentation = 0; }",
    ),
    (
        "session_chat.c",
        "runtime_and_dispatcher_cannot_access_rtbbs_state",
        "void probe(void) { route(0, session_impl_chat_event,\n s, 0); }",
    ),
    (
        "board.c",
        "worker_audit_does_not_infer_events_from_display",
        'int probe(void) { return strcmp( rs -> text, "OK"); }',
    ),
)


def populate(root, files):
    for name, data in files.items():
        if name == "Makefile" or name.startswith("src/"):
            path = root / name
            path.parent.mkdir(exist_ok=True, parents=True)
            path.write_bytes(data)
    (root / "tests").mkdir()
    shutil.copyfile(ROOT / TEST, root / TEST)


def reformat_copy(root):
    """Test real clang-format output and Makefile continuations, without touching the checkout."""
    style = f"--style=file:{ROOT / '.clang-format'}"
    paths = [p for p in sorted((root / "src").glob("*.[ch]"))]
    if not paths:
        raise ValueError("No C fixtures")
    for start in range(0, len(paths), 40):
        subprocess.run(
            [executable("clang-format"), style, "-i", *paths[start : start + 40]], check=True
        )
    makefile = root / "Makefile"
    make = makefile.read_text(encoding="utf-8")
    make = make.replace("SESSION_SOURCES= ", "SESSION_SOURCES = \\\n    ")
    make = make.replace(" $(SESSION_SOURCES)", " \\\n\t$(SESSION_SOURCES)")
    make = make.replace("\t$(CC) ", "\t  $(CC) \\\n\t")
    makefile.write_text(make, encoding="utf-8", newline="\n")


def expect_rejection(root, source, case, extra):
    path = root / "src" / source
    original = path.read_bytes()
    try:
        path.write_bytes(original + b"\n" + extra.encode("ascii") + b"\n")
        method = "test_" + case
        result = subprocess.run(
            [sys.executable, "-B", TEST, "SessionBoundaries." + method],
            cwd=root,
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=False,
            timeout=60,
        )
        if result.returncode != 1 or f"FAIL: {method} " not in result.stderr:
            raise AssertionError(f"Expected rejection in {method} for {source}: {result.stderr}")
    finally:
        path.write_bytes(original)


def main():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        populate(root, reference())
        for stage in ("baseline", "formatted"):
            if stage == "formatted":
                reformat_copy(root)
            subprocess.run([sys.executable, "-B", TEST], cwd=root, check=True, timeout=90)
            for specimen in SPECIMENS:
                expect_rejection(root, *specimen)
            print(f"{stage}: rejected {len(SPECIMENS)} forbidden paths")


if __name__ == "__main__":
    main()
