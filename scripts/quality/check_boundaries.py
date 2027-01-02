"""Exercise architecture checks on archived, reformatted and current disposable trees."""

from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from audit import ROOT, reference
from formatting import executable, source_batches
from scope import inventory, materialize

TEST = Path("tests/test_session_boundaries.py")
# Each specimen must fail in the named test, independently of all other checks.
SPECIMENS = (
    (
        "session_policy_core.c",
        "core_policy_has_no_adapter_or_io_dependencies",
        "#include <stdio.h>",
    ),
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
    (
        "session_auth.c",
        "adapters_only_restore_accepted_mail_preferences",
        "if (completion->auth > 0) session_mail_notify(s, completion->mail_notify_user, "
        "completion->mail_notify_deny, completion->mail_notify_revision);",
    ),
    (
        "session_results.c",
        "adapters_only_restore_accepted_mail_preferences",
        "void probe(Session *s) { s->core.mail_notify_revision = 0; }",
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
        "runtime_limits.h",
        "runtime_deadline_policy_has_one_owner",
        "void probe(void) { (void)&connection_idle_check; }",
    ),
    (
        "connection_core.h",
        "runtime_deadline_policy_has_one_owner",
        '# include "./session.h"',
    ),
    (
        "board.c",
        "worker_audit_does_not_infer_events_from_display",
        'int probe(void) { return strcmp( rs -> text, "OK"); }',
    ),
)


def fixture(name):
    if name.startswith(("src/", "resources/default/")):
        return True
    if name.startswith("tests/test_") and name.endswith(".c"):
        return True
    return name in (
        "Makefile",
        "ports/comms/liner-notes/files/liner_notes.in",
        "scripts/ssh-key-fingerprint.py",
        "docs/development/core/DISPLAY_MENU_RESOURCES.tsv",
        "tests/ssh_openssh.py",
        "tests/ssh_screen.py",
    )


def populate(root, files):
    materialize(root, files, names=filter(fixture, files))
    for test in (TEST, "tests/test_ssh_sources.py", "tests/display_menu_inventory.py"):
        shutil.copyfile(ROOT / test, root / test)


def reformat_copy(root):
    """Test real clang-format output and Makefile continuations, without touching the checkout."""
    style = f"--style=file:{ROOT / '.clang-format'}"
    paths = [p for p in sorted((root / "src").glob("*.[ch]"))]
    if not paths:
        raise ValueError("No C fixtures")
    for batch in source_batches(paths, limit=40):
        subprocess.run([executable("clang-format"), style, "-i", *batch], check=True)
    makefile = root / "Makefile"
    make = makefile.read_text(encoding="utf-8")
    make = make.replace("SESSION_SOURCES= ", "SESSION_SOURCES = \\\n    ")
    make = make.replace(" $(SESSION_SOURCES)", " \\\n\t$(SESSION_SOURCES)")
    make = make.replace("\t$(CC) ", "\t  $(CC) \\\n\t")
    makefile.write_text(make, encoding="utf-8", newline="\n")


def reject_change(root, path, changed, command, expected):
    """Only the intended diagnostic counts. Always restore the disposable fixture."""
    original = path.read_bytes()
    if changed == original:
        raise AssertionError(f"No change to {path.name} for {expected}")
    try:
        path.write_bytes(changed)
        result = subprocess.run(command, cwd=root, capture_output=True, check=False, timeout=60)
        if result.returncode != 1 or expected.encode() not in result.stderr:
            detail = result.stderr.decode("utf-8", errors="replace")
            raise AssertionError(f"Expected {expected} for {path.name}: {detail}")
    finally:
        path.write_bytes(original)


def expect_rejection(root, source, case, extra):
    path = root / "src" / source
    changed = path.read_bytes() + b"\n" + extra.encode("ascii") + b"\n"
    method = "test_" + case
    command = [sys.executable, "-B", TEST, "SessionBoundaries." + method]
    reject_change(root, path, changed, command, f"FAIL: {method} ")


def check_source_replacement(root, command, filename, original, replacement, expected):
    """Establish a clean result before testing a substitution in the disposable tree."""
    subprocess.run(command, cwd=root, check=True, timeout=60)
    source = root / "src" / filename
    changed = source.read_bytes().replace(original, replacement)
    reject_change(root, source, changed, command, expected)


def check_message_order(root, inventory_check):
    """Keep the set and size unchanged so only the positional check can reject this."""
    catalog = root / "src/display_resources.c"
    swapped = re.sub(
        rb'"LANGUAGE_CHANGED",(\s*)"LANGUAGE_ERROR"',
        rb'"LANGUAGE_ERROR",\1"LANGUAGE_CHANGED"',
        catalog.read_bytes(),
        count=1,
    )
    reject_change(root, catalog, swapped, inventory_check, "display message order differs")


def check_registries(root, ssh_source):
    """A layout edit must not alter packaged screen discovery or static SSH checks."""
    inventory_check = [sys.executable, "-B", "tests/display_menu_inventory.py", "--check"]
    check_source_replacement(
        root,
        inventory_check,
        "session_ui.c",
        b"session_ui_rtbbs(",
        b"session_ui_missing(",
        "registered UI and packaged UI directories disagree",
    )
    check_source_replacement(
        root,
        [sys.executable, "-B", "tests/test_ssh_sources.py", "SshSources"],
        ssh_source,
        b"OPENSSL_cleanse",
        b"missing_cleanse",
        "FAIL: test_authentication_uses_worker",
    )
    check_message_order(root, inventory_check)
    print("PASS inventory and SSH checks rejected altered source and message order")


def check_tree(root, stage, *, ssh_source):
    subprocess.run([sys.executable, "-B", TEST], cwd=root, check=True, timeout=90)
    check_registries(root, ssh_source)
    for specimen in SPECIMENS:
        expect_rejection(root, *specimen)
    print(f"{stage}: rejected {len(SPECIMENS)} forbidden paths")


def main():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        populate(root, reference())
        check_tree(root, "baseline", ssh_source="runtime.c")
        reformat_copy(root)
        check_tree(root, "formatted", ssh_source="runtime.c")
    # The candidate centralizes request cleanup in session_submit_owned.
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        populate(root, inventory(ROOT))
        check_tree(root, "candidate", ssh_source="session.c")


if __name__ == "__main__":
    main()
