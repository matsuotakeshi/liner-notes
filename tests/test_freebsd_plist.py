#!/usr/bin/env python3
"""Match staged manual, HELP, scripts and services against pkg-plist."""

from pathlib import Path
import re
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PLIST = ROOT / "ports/comms/liner-notes/pkg-plist"


def check_help_samples(content):
    makefile = PLIST.with_name("Makefile").read_text(encoding="utf-8")
    languages = re.search(r"^\.for lang in +(.+)$", makefile, re.MULTILINE)
    topics = re.search(r"^\.for topic in +(.+)$", makefile, re.MULTILINE)
    assert languages and topics, "FreeBSD HELP install loops missing"
    prefix = "@sample %%DATADIR%%/help/"
    recipes = {
        f"{prefix}{lang}/{topic}.txt.sample"
        for lang in languages[1].split()
        for topic in topics[1].split()
    }
    sources = {
        f"{prefix}{lang}/{path.name}.sample"
        for lang in ("ja", "en")
        for path in (ROOT / "help" / lang).glob("*.txt")
    }
    listed = {line for line in content if line.startswith(prefix)}
    for label, entries in (("install recipe", recipes), ("pkg-plist", listed)):
        assert entries == sources, (
            f"FreeBSD HELP {label} mismatch",
            sorted(sources - entries),
            sorted(entries - sources),
        )
    return len(sources)


def check_private_state_directories(content):
    # Ports may create a real passwd home before pkg applies the plist modes.
    uid_file = PLIST.parent / "files/UIDs"
    accounts = [line.split(":") for line in uid_file.read_text(encoding="utf-8").splitlines()]
    for user in ("liner_notes", "liner_notes_web", "liner_notes_link"):
        (account,) = [fields for fields in accounts if fields[0] == user]
        assert account[8] == "/nonexistent", f"{user}: state must not be created as a passwd home"

    for user, option, state in (
        ("liner_notes", "", "/var/db/liner-notes"),
        ("liner_notes_web", "%%WEBUI%%", "/var/db/liner-notes-web"),
    ):
        for path in (state, state + "/spool"):
            entries = [line for line in content if "@dir" in line and line.endswith(" " + path)]
            assert entries == [f"{option}@dir({user},{user},0700) {path}"], (path, entries)

    # Let pkg own the directories without shell hooks changing existing site data.
    hook = re.compile(r"@(?:pre|post)?(?:un)?exec\s")
    mutation = re.compile(r"\b(?:chmod|chown|chgrp|install|mkdir)\s")
    state_path = re.compile(r"/var/db/liner-notes(?:-web)?(?![\w-])")
    for line in content:
        assert not (hook.search(line) and mutation.search(line) and state_path.search(line)), line


def check_display_resources(content):
    display = ROOT / "resources/default"
    expected_display = {
        f"%%DATADIR%%/display/{p.relative_to(display).as_posix()}" for p in display.rglob("*.txt")
    }
    actual_display = {line for line in content if "%%DATADIR%%/display/" in line}
    assert expected_display and actual_display == expected_display, (
        expected_display - actual_display,
        actual_display - expected_display,
    )
    assert not any("/display-local/" in line for line in content)


def check_link_state_directory(content):
    assert any(
        line.startswith('%%LINK%%@postexec ')
        and 'install -d -m 0700 -o liner_notes_link -g liner_notes_linkctl /var/db/liner-notes-link'
        in line
        for line in content
    ), 'Missing private link-state directory setup'


def staged_manual_entries():
    sys.path.insert(0, str(ROOT / 'scripts/manual'))
    from build import build

    with tempfile.TemporaryDirectory(prefix='manual-plist-') as tmp:
        book = Path(tmp) / 'book'
        build(book)
        expected = {
            f"%%PORTDOCS%%%%DOCSDIR%%/{p.relative_to(book).as_posix()}"
            for p in book.rglob('*')
            if p.is_file()
        }
    return expected


def check_door_services(content, expected):
    for role in ('broker', 'isolation'):
        name = 'liner_notes_door_' + role
        template = ROOT / 'ports/comms/liner-notes/files' / (name + '.in')
        assert template.is_file()
        sample = '%%DATADIR%%/door-services/freebsd/' + name
        active = 'etc/rc.d/' + name
        expected.add(f'@sample(root,wheel,0755) {sample} {active}')
        assert active not in content, 'The package must preserve a manually installed rc.d'
        assert ': ${' + name + '_enable:=NO}' in template.read_text(encoding='utf-8')
        assert not any(
            line.startswith(('@preexec ', '@postexec ')) and name in line for line in content
        ), 'The package must not start the service'


def check_staged_entries(content, expected):
    actual = set(content)
    missing = sorted(expected - actual)
    extra = sorted(x for x in actual - expected if x.startswith('%%PORTDOCS%%'))
    if extra:
        raise AssertionError(('Unexpected published documentation', extra))
    if missing:
        for entry in missing:
            print(f"UNLISTED FreeBSD stage file: {entry}", file=sys.stderr)
        raise SystemExit(1)


def main():
    content = PLIST.read_text(encoding="utf-8").splitlines()
    help_count = check_help_samples(content)
    check_display_resources(content)
    check_private_state_directories(content)
    check_link_state_directory(content)
    expected = staged_manual_entries()
    expected.update(
        {f"%%DATADIR%%/scripts/{p.name}" for p in (ROOT / "scripts").glob("*.py") if p.is_file()}
    )
    check_door_services(content, expected)
    check_staged_entries(content, expected)
    print(
        f"PASS: pkg-plist covers {len(expected)} staged manual/script/service files and {help_count} HELP samples"
    )


if __name__ == "__main__":
    main()
