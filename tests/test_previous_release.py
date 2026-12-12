"""Offline upgrade rehearsal using two independently built BBS releases."""
import argparse
import asyncio
from contextlib import closing, contextmanager
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tempfile

from test_board import Server, post, read
from test_mail import send, read as read_mail
from test_members import PASSWORD, auth
from test_runtime import Client
from test_stage58 import cmd

ROOT = Path(__file__).resolve().parents[1]
MODES = {"journal": None, "sqlite": "--database", "structured": "--database-structured"}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def hashes(root):
    return {str(p.relative_to(root)): digest(p) for p in root.rglob("*") if p.is_file()}


def maintenance(release, *args):
    if release == Path("/usr"):
        subprocess.run(["/usr/bin/liner-notes-admin", *map(str, args)], check=True,
                       timeout=90, stdout=subprocess.DEVNULL)
        return
    subprocess.run([sys.executable, "-B", str(release / "scripts/maintenance.py"), *map(str, args)],
                   cwd=release, check=True, timeout=90, stdout=subprocess.DEVNULL,
                   env={**os.environ, "LINER_NOTES_TOOLS_DIR": str(release)})


@contextmanager
def station(release, data, mode):
    options = ["--ui-policy", "MEMBERS", "--id-mode", "auto", "--id-prefix", "ln", "--id-digits", "5"]
    if MODES[mode]:
        options.extend([MODES[mode], str(data / "liner.sqlite")])
    binary = release / ("sbin/liner-notes" if release == Path("/usr") else "runtime")
    with closing(Server(str(binary), data / "notes", members=data / "members",
                        bind="127.0.0.1", options=options)) as server:
        with closing(Client(server.port)) as client:
            yield server, client


def backup(release, data, mode, archive):
    args = ["--root", data, "--board", "notes", "--members", "members"]
    if MODES[mode]:
        maintenance(release, "db-backup", *args, "--database", data / "liner.sqlite", archive)
    else:
        maintenance(release, "backup", *args, archive)
        maintenance(release, "verify", archive)


def restore(release, archive, mode, target):
    maintenance(release, "db-restore" if MODES[mode] else "restore", archive, target)
    if MODES[mode]:
        with closing(sqlite3.connect((target / "liner.sqlite").as_uri() + "?mode=ro", uri=True)) as db:
            assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
            assert not db.execute("PRAGMA foreign_key_check").fetchall()
            assert db.execute("SELECT profile FROM ui_preferences WHERE user=1").fetchone() == ("rtbbs",)


def original_content(client):
    auth(client, "ln00001")
    assert read(client, 1) == (0, "旧版の親記事", "original body\r\n")
    assert read(client, 2) == (1, "old reply", "以前の返信\r\n")
    assert b"private original" in read_mail(client, 1)
    assert cmd(client, "0") == b"MAIL CLOSED"


def seed(previous, work, mode):
    source, before = work / "old", work / "before.tar.gz"
    source.mkdir(mode=0o700)
    with station(previous, source, mode) as (_, client):
        auth(client, "ln00001", create=True)
        assert cmd(client, "UI RTBBS") == b"UI PREF SAVED rtbbs"
        assert post(client, "旧版の親記事", "original body") == 1
        assert post(client, "old reply", "以前の返信", 1) == 2
        assert send(client, "ln00001", "old mail", "private original") == 1
    saved = hashes(source)
    # v0.77 itself can create SQLite sidecars on a read-only open. Run
    # that unmodified tool on an exact stopped copy and retain the original.
    staging = work / "old-backup-input"
    shutil.copytree(source, staging)
    assert hashes(staging) == saved
    backup(previous, staging, mode, before)
    exported = hashes(staging)
    assert all(exported.get(k) == v for k, v in saved.items())
    sidecars = sorted(exported.keys() - saved.keys())
    assert set(sidecars) <= ({"liner.sqlite-wal", "liner.sqlite-shm"} if MODES[mode] else set()), sidecars
    if "liner.sqlite-wal" in sidecars:
        assert (staging / "liner.sqlite-wal").stat().st_size == 0
    print("Previous backup generated", mode, sidecars)
    return dict(frozen=digest(before), saved=saved, sidecars=sidecars)


def upgrade(release, work, mode):
    candidate = work / "updated"
    before, after = work / "before.tar.gz", work / "after.tar.gz"
    # Both paths start with the very same pre-upgrade archive. Never run
    # the old program on data already written by the new one.
    restore(release, before, mode, candidate)
    with station(release, candidate, mode) as (server, client):
        original_content(client)
        assert post(client, "new reply", "更新後の返信", 2) == 3
        assert send(client, "ln00001", "new mail", "private after upgrade") == 2
        with closing(Client(server.port)) as other:
            assert cmd(other, "REGISTER") == b"PASSWORD"
            assert cmd(other, PASSWORD) == b"LOGGED IN ln00002"
    updated = hashes(candidate)
    backup(release, candidate, mode, after)
    assert hashes(candidate) == updated, "Candidate backup changed station files"
    restored = work / "restored"
    restore(release, after, mode, restored)
    with station(release, restored, mode) as (server, client):
        original_content(client)
        assert read(client, 3) == (2, "new reply", "更新後の返信\r\n")
        assert b"private after upgrade" in read_mail(client, 2)
        with closing(Client(server.port)) as other:
            auth(other, "ln00002")


def check_rollback(previous, work, mode, frozen, saved, sidecars):
    source, before, rollback = work / "old", work / "before.tar.gz", work / "rollback"
    assert digest(before) == frozen and hashes(source) == saved
    restore(previous, before, mode, rollback)
    with station(previous, rollback, mode) as (_, client):
        original_content(client)
        # New records must not have leaked into the rollback copy.
        assert post(client, "rollback", "restored prior state", 1) == 3
        assert send(client, "ln00001", "rollback", "prior mailbox") == 2
    assert digest(before) == frozen and hashes(source) == saved
    print("PASS previous release", mode, "ID, articles, replies, mail, upgrade, restore and rollback", flush=True)
    return dict(storage=mode, original_unchanged=True, previous_sidecars=sidecars,
                candidate_unchanged=True, login=True, articles=True, mail=True,
                next_id=True, candidate_restore=True, previous_restore=True)


def rehearsal(previous, work, mode):
    state = seed(previous, work, mode)
    upgrade(ROOT, work, mode)
    return check_rollback(previous, work, mode, **state)


def version(release):
    sha = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=release, text=True).strip()
    return {"sha": sha, "sha256": {path: digest(release / path) for path in (
        "runtime", "dbconvert", "scripts/link_service.py", "webui/bbs_transport.py")}}


def mixed_link(previous):
    # Keep the independent storage rehearsal usable on a minimal offline host.
    from test_link_service import exercise
    with tempfile.TemporaryDirectory(prefix="ln-mixed-") as tmp:
        checks = asyncio.run(exercise(str(ROOT / "runtime"), Path(tmp),
                                      peer_binary=str(previous / "runtime"),
                                      peer_script=previous / "scripts/link_service.py"))
    print("PASS mixed release protocol", checks["protocol"], "bidirectional posts, withdrawal and replay")
    return checks


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("previous", type=Path)
    parser.add_argument("--with-link-report", type=Path,
                        help="Also run two signed peers from Git checkouts and save both results")
    args = parser.parse_args()
    previous = args.previous.resolve(strict=True)
    if not __debug__ or not os.geteuid() or (previous / "runtime").samefile(ROOT / "runtime"):
        parser.error("Use separate builds and a non-root account with assertions enabled")
    if args.with_link_report:
        old = version(previous)
        new = version(ROOT)
        if (old["sha"] != "2cff97172faaf45931c9a89f301352737923158c" or old["sha"] == new["sha"]
                or old["sha256"]["runtime"] == new["sha256"]["runtime"]):
            parser.error("Expected v0.77 and an independent candidate build")
    results = []
    for mode in MODES:
        with tempfile.TemporaryDirectory(prefix="ln-previous-") as directory:
            results.append(rehearsal(previous, Path(directory), mode))
    if args.with_link_report:
        report = dict(scope="source-rehearsal", previous=old, candidate=new,
                      run_id=os.getenv("GITHUB_RUN_ID"), attempt=os.getenv("GITHUB_RUN_ATTEMPT"),
                      storage=results, link=mixed_link(previous))
        args.with_link_report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf8")
