"""Registration receipts over actual terminal sessions and the legacy line protocol."""

from concurrent.futures import ThreadPoolExecutor
from contextlib import closing
import argparse
import shutil
from pathlib import Path
import tempfile

from test_board import Server
from test_board_reachability import login
from test_members import PASSWORD, auth
from test_runtime import Client as Raw, test_wait_timeout
from test_stage58 import cmd
from test_telnet import Client, naws_frame


AUTO = ["--id-mode", "auto", "--id-prefix", "ln", "--id-digits", "5"]
UI = {
    "rtbbs": ("REGISTER", b"] > "),
    "mmm": ("register", b"LOGIN>> "),
    "mash": ("register", b"LOGIN>> "),
    "ktbbs": ("REGISTER", b"User ID > "),
    "big-model": ("REGISTER", b"ID > "),
    "wani-bbs": ("register", b"Login> "),
    "net-cock": ("JOIN", b"ID> "),
    "vs": ("REGISTER", b"VS ID> "),
    "wwiv": ("REGISTER", b"WWIV Login: "),
    "erika-k": ("0", b"ID> "),
}


def terminal(binary, root, ui, options, lang="en"):
    return Server(
        binary,
        root / "board",
        members=root / "members",
        telnet=True,
        menu=True,
        language=lang,
        options=["--ui-default", ui, "--ui-allow", ui, *options],
    )


def signup(server, command, gate, marker, capture=None):
    with closing(Client(server.port)) as client:
        client.sock.settimeout(test_wait_timeout("LINER_TEST_AUTH_TIMEOUT", 15))
        welcome = client.until(gate)
        client.send((command + "\r\n" + PASSWORD + "\r\n").encode())
        response = client.until(marker)
        if capture:
            # Only synthetic, decoded text through the complete receipt line.
            # Never save a wire transcript, password or authenticated menu.
            response += client.until(b"\r\n")
            screen = welcome + response
            if PASSWORD.encode() in screen:
                raise AssertionError("Registration output contains secret input")
            screen.decode("utf8", errors="strict")
            capture.write_bytes(screen)
        assert PASSWORD.encode() not in response
        return response


def _check_receipt(result, ui, ja, approval):
    assert ("自動発行".encode() if ja else b"assigned automatically") in result, ui
    if approval:
        assert ("申請を受け付けました".encode() if ja else b"Application received") in result
        assert ("登録完了".encode() if ja else b"Registration complete") not in result


def profiles(binary, root, language, output, display=None, *, site_options=()):
    ja = language == "ja"
    for number, (ui, (command, gate)) in enumerate(UI.items(), 1):
        for approval in (False, True):
            mode = "approval" if approval else "open"
            print("Registration:", ui, language, mode, flush=True)
            if ja and ui == "wani-bbs":
                gate = "ログイン> ".encode()
            login = f"ln{2 * number - 1 + approval:05d}".encode()
            target = b"Keep your ID " if approval else b"Your ID is "
            if ja:
                target = ("会員ID " if approval else "会員IDは ").encode()
            options = [*site_options, *AUTO, "--registration", mode]
            if display is not None:
                options.extend(["--display-dir", str(display)])
            capture = output / f"{ui}-{language}-{mode}.txt" if output else None
            with closing(terminal(binary, root, ui, options, language)) as server:
                result = signup(server, command, gate, target + login, capture)
                _check_receipt(result, ui, ja, approval)
    print("PASS ten UIs: no requested ID, open and pending receipts", language)


def verify_approvals(binary, root, language, display, *, site_options=()):
    """Use the actual pending accounts, then reconnect after a process restart."""
    admins = root / "admins"
    admins.write_text("1\n", encoding="ascii")
    catalog = root / "catalog"
    catalog.write_text("1|0|all|member|General\n", encoding="ascii")
    for number, ui in enumerate(UI, 1):
        member = 2 * number
        name = f"ln{member:05d}"
        print("Approval and reconnect:", ui, language, name, flush=True)
        with closing(
            Server(
                binary,
                root / "board",
                members=root / "members",
                admins=admins,
                bind="127.0.0.1",
                language="en",
                options=[*site_options, *AUTO, "--registration", "approval"],
            )
        ) as server:
            with closing(Raw(server.port)) as admin, closing(Raw(server.port)) as pending:
                auth(admin, "ln00001")
                pending.sock.settimeout(test_wait_timeout("LINER_TEST_AUTH_TIMEOUT", 15))
                assert cmd(pending, "LOGIN " + name) == b"PASSWORD"
                assert cmd(pending, PASSWORD) == b"ERR authentication"
                assert cmd(admin, f"APPROVE {member}").startswith(f"RIGHTS {member} ".encode())

        # Use a known board title for the WWIV prompt. Registration is now
        # closed, so a login cannot silently create another account.
        options = [
            *site_options,
            *AUTO,
            "--registration",
            "closed",
            "--ui-default",
            ui,
            "--ui-allow",
            ui,
        ]
        if display is not None:
            options.extend(["--display-dir", str(display)])
        with closing(
            Server(
                binary,
                root / "board",
                members=root / "members",
                catalog=catalog,
                telnet=True,
                menu=True,
                language="en",
                options=options,
            )
        ) as server:
            with closing(Client(server.port)) as client:
                client.sock.settimeout(test_wait_timeout("LINER_TEST_AUTH_TIMEOUT", 15))
                login(client, ui, name)
                if ui == "rtbbs":  # Same input prompt before and after login.
                    assert b"Logged in as " + name.encode() in client.wire
                assert PASSWORD.encode() not in client.wire
    print("PASS ten UIs: pending login denied, approved, restarted, reconnected", language)


def _check_account_help(help_text, language, mode, width):
    ja = language == "ja"
    choices = {
        "free": ("REGISTER 名前", "REGISTER name"),
        "auto": ("自動発行", "assigned automatically"),
        "closed": ("入会受付を停止", "Registration is closed"),
    }
    assert b"u000001" not in help_text
    for policy, labels in choices.items():
        label = labels[0 if ja else 1].encode()
        assert (label in help_text) == (mode == policy), (
            language,
            mode,
            width,
            policy,
        )
    assert ("LOGIN 会員ID".encode() if ja else b"LOGIN ID") in help_text


def _check_station_account_help(binary, root, standard, language):
    legacy = root / "help" / language
    (legacy / "account.txt").write_text("Station account guide\n", encoding="utf8")
    with (
        closing(
            terminal(
                binary,
                root,
                "rtbbs",
                [*AUTO, "--display-dir", str(standard), "--help-dir", str(legacy.parent)],
                language,
            )
        ) as server,
        closing(Client(server.port)) as c,
    ):
        c.until()
        assert b"Station account guide" in c.cmd("HELP ACCOUNT")


def station_guides(binary, root):
    standard = Path(__file__).resolve().parents[1] / "resources/default"
    shutil.copytree(standard.parents[1] / "help", root / "help")
    for language in ("ja", "en"):
        ja = language == "ja"
        closed = "入会受付停止中".encode() if ja else b"Registration closed"
        register = "A 入会・登録".encode() if ja else b"A Register / apply"
        for mode in ("free", "auto", "closed"):
            options = ["--display-dir", str(standard)]
            if mode != "free":
                options.extend(AUTO)
            if mode == "closed":
                options.extend(["--registration", "closed"])
            with (
                closing(terminal(binary, root, "rtbbs", options, language)) as server,
                closing(Client(server.port)) as c,
            ):
                c.until()
                menu = c.cmd("MENU")
                assert (register in menu) == (mode != "closed")
                assert (closed in menu) == (mode == "closed")
                for width in (80, 40):
                    c.send(naws_frame(width, 24))  # Telnet NAWS
                    help_text = c.cmd("HELP ACCOUNT")
                    _check_account_help(help_text, language, mode, width)
                if mode == "closed":
                    assert (
                        "入会受付を停止".encode() if ja else b"Registration is closed"
                    ) in c.cmd("A")
        _check_station_account_help(binary, root, standard, language)
    print("PASS RTBBS registration guides: free, automatic, closed and explicit station help")


def _check_closed_and_cancelled(start, binary, root):
    with (
        closing(start([*AUTO, "--registration", "closed"])) as server,
        closing(Raw(server.port)) as c,
    ):
        assert cmd(c, "REGISTER") == b"PASSWORD"
        assert cmd(c, PASSWORD) == b"ERR registration closed"
    with (
        closing(
            terminal(binary, root, "mmm", [*AUTO, "--registration-form", "detailed"])
        ) as server,
        closing(Client(server.port)) as c,
    ):
        c.until(b"LOGIN>> ")
        assert b"assigned automatically" in c.cmd("register", b"REALNAME")
        c.cmd("/CANCEL", b"LOGIN>> ")


def _check_approval_and_login(start, binary, root):
    with (
        closing(start([*AUTO, "--registration", "approval"])) as server,
        closing(Raw(server.port)) as admin,
        closing(Raw(server.port)) as c,
    ):
        auth(admin, "operator")
        assert cmd(c, "REGISTER oldargument") == b"PASSWORD"
        assert cmd(c, PASSWORD) == b"APPLICATION SAVED ln00002"
        assert cmd(c, "ADMIN") == b"ROLE guest"
        with closing(Raw(server.port)) as pending:
            assert cmd(pending, "LOGIN ln00002") == b"PASSWORD"
            assert cmd(pending, PASSWORD) == b"ERR authentication"
        assert cmd(admin, "APPROVE 2").startswith(b"RIGHTS 2 ")
    for ui in ("mmm", "mash"):
        with closing(terminal(binary, root, ui, AUTO)) as server:
            signup(server, "login ln00002", UI[ui][1], b"MAIN>> ")


def _check_retired_id(start):
    with closing(start(["--id-mode", "free"])) as server, closing(Raw(server.port)) as c:
        auth(c, "ln00003", create=True)
        assert cmd(c, "RETIRE CONFIRM").startswith((b"MEMBER REMOVED", b"ERR session revoked"))
    with closing(start(["--id-mode", "free"])) as server, closing(Raw(server.port)) as c:
        assert cmd(c, "REGISTER ln00003") == b"PASSWORD"
        assert cmd(c, PASSWORD) == b"ERR authentication"


def _check_concurrent_ids(start):
    with closing(start(AUTO)) as server:

        def create(i):
            with closing(Raw(server.port)) as c:
                c.sock.settimeout(test_wait_timeout("LINER_TEST_AUTH_TIMEOUT", 15))
                assert cmd(c, "REGISTER") == b"PASSWORD"
                return cmd(c, PASSWORD)

        with ThreadPoolExecutor(4) as pool:
            assert set(pool.map(create, range(4))) == {
                f"LOGGED IN ln{i:05d}".encode() for i in range(4, 8)
            }


def _check_prefix_and_charsets(start, binary, root):
    with (
        closing(start(["--id-mode", "auto", "--id-prefix", "xy", "--id-digits", "2"])) as server,
        closing(Raw(server.port)) as c,
    ):
        auth(c, "xy08", create=True)
    for i, codec in enumerate(("UTF-8", "CP932", "Shift_JIS", "EUC-JP"), 9):
        options = ["--id-mode", "auto", "--id-prefix", "jp", "--id-digits", "1", "--charset", codec]
        with closing(terminal(binary, root, "mmm", options, "ja")) as server:
            result = signup(server, "register", b"LOGIN>> ", f"会員IDは jp{i}".encode(codec))
            assert "自動発行".encode(codec) in result


def lifecycle(binary, root):
    admins = root / "admins"

    def start(options):
        return Server(
            binary,
            root / "board",
            members=root / "members",
            admins=admins if admins.exists() else None,
            language="en",
            options=options,
        )

    with (
        closing(start([*AUTO, "--id-first", "operator"])) as server,
        closing(Raw(server.port)) as admin,
    ):
        auth(admin, "operator", create=True)
    admins.write_text("1\n", encoding="ascii")
    _check_closed_and_cancelled(start, binary, root)
    _check_approval_and_login(start, binary, root)
    _check_retired_id(start)
    _check_concurrent_ids(start)
    _check_prefix_and_charsets(start, binary, root)
    print(
        "PASS first ID, cancellation, approval, cross-UI login, retirement, restart and concurrent allocation"
    )


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Registration checks require Python assertions")
    parser = argparse.ArgumentParser()
    parser.add_argument("runtime", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument(
        "--profiles-only",
        action="store_true",
        help="Exercise open/approval receipts and reconnection for every UI with the standard display tree",
    )
    args = parser.parse_args()
    runtime = str(args.runtime.resolve())
    if args.output:
        args.output.mkdir(parents=True, exist_ok=True)
    for lang in ("en", "ja"):
        with tempfile.TemporaryDirectory() as folder:
            display = (
                Path(__file__).resolve().parents[1] / "resources/default"
                if args.profiles_only
                else None
            )
            profiles(runtime, Path(folder), lang, args.output, display)
            verify_approvals(runtime, Path(folder), lang, display)
    if args.profiles_only:
        raise SystemExit(0)
    for check in (station_guides, lifecycle):
        with tempfile.TemporaryDirectory() as folder:
            check(runtime, Path(folder))
