"""Registration receipts over actual terminal sessions and the legacy line protocol."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing
from pathlib import Path
import sys
import tempfile

from test_board import Server
from test_members import PASSWORD, auth
from test_runtime import Client as Raw, test_wait_timeout
from test_stage58 import cmd
from test_telnet import Client


AUTO = ["--id-mode", "auto", "--id-prefix", "ln", "--id-digits", "5"]
UI = {
    "rtbbs": ("REGISTER", b"] > "), "mmm": ("register", b"LOGIN>> "),
    "mash": ("register", b"LOGIN>> "), "ktbbs": ("REGISTER", b"User ID > "),
    "big-model": ("REGISTER", b"ID > "), "wani-bbs": ("register", b"Login> "),
    "net-cock": ("JOIN", b"ID> "), "vs": ("REGISTER", b"VS ID> "),
    "wwiv": ("REGISTER", b"WWIV Login: "), "erika-k": ("0", b"ID> "),
}


def terminal(binary, root, ui, options, lang="en"):
    return Server(binary, root / "board", members=root / "members", telnet=True, menu=True,
                  language=lang, options=["--ui-default", ui, "--ui-allow", ui, *options])


def signup(server, command, gate, marker):
    with closing(Client(server.port)) as client:
        client.sock.settimeout(test_wait_timeout("LINER_TEST_AUTH_TIMEOUT", 15))
        client.until(gate)
        client.send((command + "\r\n" + PASSWORD + "\r\n").encode())
        response = client.until(marker)
        assert PASSWORD.encode() not in response
        return response


def profiles(binary, root):
    for number, (ui, (command, gate)) in enumerate(UI.items(), 1):
        for approval in (False, True):
            print("Registration:", ui, "approval" if approval else "open", flush=True)
            login = f"ln{2 * number - 1 + approval:05d}".encode()
            target = b"Keep your ID " if approval else b"Your ID is "
            options = AUTO + ["--registration", "approval" if approval else "open"]
            with closing(terminal(binary, root, ui, options)) as server:
                result = signup(server, command, gate, target + login)
                assert b"assigned automatically" in result, ui
                if approval:
                    assert b"Application received" in result and b"Registration complete" not in result
    print("PASS ten UIs: no requested ID, open and pending receipts")


def lifecycle(binary, root):
    admins = root / "admins"

    def start(options):
        return Server(binary, root / "board", members=root / "members", admins=admins if admins.exists() else None,
                      language="en", options=options)

    with closing(start([*AUTO, "--id-first", "operator"])) as server, closing(Raw(server.port)) as admin:
        auth(admin, "operator", create=True)
    admins.write_text("1\n", encoding="ascii")
    with closing(start([*AUTO, "--registration", "closed"])) as server, closing(Raw(server.port)) as c:
        assert cmd(c, "REGISTER") == b"PASSWORD"
        assert cmd(c, PASSWORD) == b"ERR registration closed"
    with closing(terminal(binary, root, "mmm", [*AUTO, "--registration-form", "detailed"])) as server, \
            closing(Client(server.port)) as c:
        c.until(b"LOGIN>> ")
        assert b"assigned automatically" in c.cmd("register", b"REALNAME")
        c.cmd("/CANCEL", b"LOGIN>> ")
    with closing(start([*AUTO, "--registration", "approval"])) as server, \
            closing(Raw(server.port)) as admin, closing(Raw(server.port)) as c:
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
    with closing(start(["--id-mode", "free"])) as server, closing(Raw(server.port)) as c:
        auth(c, "ln00003", create=True)
        assert cmd(c, "RETIRE CONFIRM").startswith((b"MEMBER REMOVED", b"ERR session revoked"))
    with closing(start(["--id-mode", "free"])) as server, closing(Raw(server.port)) as c:
        assert cmd(c, "REGISTER ln00003") == b"PASSWORD"
        assert cmd(c, PASSWORD) == b"ERR authentication"
    with closing(start(AUTO)) as server:
        def create(i):
            with closing(Raw(server.port)) as c:
                c.sock.settimeout(test_wait_timeout("LINER_TEST_AUTH_TIMEOUT", 15))
                assert cmd(c, "REGISTER") == b"PASSWORD"
                return cmd(c, PASSWORD)
        with ThreadPoolExecutor(4) as pool:
            assert set(pool.map(create, range(4))) == {f"LOGGED IN ln{i:05d}".encode() for i in range(4, 8)}
    with closing(start(["--id-mode", "auto", "--id-prefix", "xy", "--id-digits", "2"])) as server, \
            closing(Raw(server.port)) as c:
        auth(c, "xy08", create=True)
    for i, codec in enumerate(("UTF-8", "CP932", "Shift_JIS", "EUC-JP"), 9):
        options = ["--id-mode", "auto", "--id-prefix", "jp", "--id-digits", "1", "--charset", codec]
        with closing(terminal(binary, root, "mmm", options, "ja")) as server:
            result = signup(server, "register", b"LOGIN>> ", f"会員IDは jp{i}".encode(codec))
            assert "自動発行".encode(codec) in result
    print("PASS first ID, cancellation, approval, cross-UI login, retirement, restart and concurrent allocation")


if __name__ == "__main__":
    runtime = str(Path(sys.argv[1]).resolve())
    for check in (profiles, lifecycle):
        with tempfile.TemporaryDirectory() as folder:
            check(runtime, Path(folder))
