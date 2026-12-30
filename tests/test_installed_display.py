"""Exercise installed standard and station resources over disposable loopback Telnet."""

import argparse
from contextlib import closing
import os
from pathlib import Path
import secrets
import tempfile
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_board import Server
from test_members import auth
from test_runtime import Client as Raw, test_wait_timeout
from test_telnet import Client


def pending_login(port, secret):
    with closing(Raw(port)) as pending:
        pending.sock.settimeout(test_wait_timeout("LINER_TEST_AUTH_TIMEOUT", 15))
        pending.send(b"LOGIN ln00002\n")
        pending.expect(b"PASSWORD")
        pending.send(secret + b"\n")
        pending.expect(b"ERR authentication")


def approved_login(binary, board, members, options, ui, secret):
    # A new process per UI, with no operator configuration. Closing registration
    # must not lock out a previously approved account.
    args = [*options, "--ui-default", ui, "--ui-allow", ui, "--registration", "closed"]
    with closing(
        Server(
            str(binary),
            board,
            members=members,
            bind="127.0.0.1",
            options=args,
            telnet=True,
            menu=True,
            language="en",
        )
    ) as server:
        with closing(Client(server.port)) as client:
            client.sock.settimeout(test_wait_timeout("LINER_TEST_AUTH_TIMEOUT", 15))
            client.until(b"LOGIN>> ")
            client.send(b"login ln00002\r\n" + secret + b"\r\n")
            screen = client.until(b"MAIN>> ")
            if secret in screen or b"Review fixture" in screen:
                raise AssertionError("Sensitive field in approved login output")


def approve(root, binary, options, operator_secret, applicant_secret):
    admins = root / "admins"
    admins.write_text("1\n", encoding="ascii")
    with closing(
        Server(
            str(binary),
            root / "board",
            members=root / "members",
            admins=admins,
            bind="127.0.0.1",
            options=[*options, "--registration", "approval"],
        )
    ) as server:
        pending_login(server.port, applicant_secret)
        with closing(Raw(server.port)) as operator:
            operator.sock.settimeout(test_wait_timeout("LINER_TEST_AUTH_TIMEOUT", 15))
            operator.send(b"LOGIN ln00001\n")
            operator.expect(b"PASSWORD")
            operator.send(operator_secret + b"\n")
            operator.expect(b"LOGGED IN ln00001")
            operator.send(b"APPROVE 2\n")
            if not operator.line().startswith(b"RIGHTS 2 "):
                raise AssertionError("Operator failed to approve pending login")
    for ui in ("mmm", "mash"):
        approved_login(binary, root / "board", root / "members", options, ui, applicant_secret)


def read_station_markers(display, local, x86):
    # FreeBSD 15 and the x86 transaction fixtures preserve a Japanese prompt and
    # an English MMM menu. The other package fixtures override English RTBBS.
    language = "ja" if x86 else "en"
    menu_ui = "mmm" if x86 else "rtbbs"
    prompt = (local / f"ui/rtbbs/{language}/menus/password-prompt.txt").read_bytes()
    menu = (local / f"ui/{menu_ui}/en/menus/main.txt").read_bytes().rstrip()
    if not prompt.strip() or not menu:
        raise ValueError("Missing station display marker")
    if prompt == (display / f"ui/rtbbs/{language}/menus/password-prompt.txt").read_bytes():
        raise ValueError("Password marker indistinguishable from the default")
    if menu == (display / f"ui/{menu_ui}/en/menus/main.txt").read_bytes().rstrip():
        raise ValueError("Menu marker indistinguishable from the default")
    return language, menu_ui, prompt, menu


def check_open_registration(station, language, prompt, secret, x86):
    with closing(station(language, "open")) as server, closing(Client(server.port)) as client:
        client.until()
        intro = client.cmd("REGISTER", prompt)
        if ("自動発行".encode() if x86 else b"assigned automatically") not in intro:
            raise AssertionError("Missing automatic registration guide")
        receipt = client.cmd(
            secret, ("会員IDは ".encode() if x86 else b"Your ID is ") + b"ln00001"
        )
        if secret in receipt + client.until():
            raise AssertionError("Secret appeared in the registration output")


def check_retained_menu(server, x86, prompt, secret, menu):
    with closing(Client(server.port)) as client:
        client.until()
        client.cmd("LOGIN ln00001", b"> " if x86 else prompt)
        answer = client.cmd(secret)
        if secret in answer or b"Logged in as ln00001" not in answer:
            raise AssertionError("Installed runtime failed to restore the member")
        page = client.cmd("UI mmm", b"MAIN>> ") if x86 else client.cmd("MENU")
        if menu not in page:
            raise AssertionError("Retained menu was not used")


def check_application_receipt(server, x86, prompt, applicant):
    with closing(Client(server.port)) as client:
        client.until()
        client.cmd("REGISTER", b"> " if x86 else prompt)
        result = client.cmd(applicant)
        if (
            applicant in result
            or b"Keep your ID ln00002" not in result
            or b"Logged in as" in result
        ):
            raise AssertionError("Missing or incorrect pending receipt")


def check_next_id(root, binary, options):
    # The allocator must continue after both an immediate registration and
    # an approval, even across independent installed runtime processes.
    next_secret = secrets.token_hex(16)
    for create in (True, False):
        mode = "open" if create else "closed"
        with closing(
            Server(
                str(binary),
                root / "board",
                members=root / "members",
                bind="127.0.0.1",
                options=[*options, "--registration", mode],
            )
        ) as server:
            with closing(Raw(server.port)) as client:
                auth(client, "ln00003", create=create, password=next_secret)


def exercise(binary, display, local, x86):
    if not __debug__ or not os.geteuid():
        raise RuntimeError("Run installed display checks as the non-root fixture account")
    language, menu_ui, prompt, menu = read_station_markers(display, local, x86)
    binary, display, local = (path.resolve(strict=True) for path in (binary, display, local))
    options = [
        "--display-dir",
        str(display),
        "--display-local-dir",
        str(local),
        "--id-mode",
        "auto",
        "--id-prefix",
        "ln",
        "--id-digits",
        "5",
        "--ui-policy",
        "MEMBERS",
    ]
    secret = secrets.token_hex(16).encode()
    applicant = secrets.token_hex(16).encode()
    with tempfile.TemporaryDirectory(prefix="ln-installed-display-") as tmp:
        root = Path(tmp)

        def station(lang, registration):
            return Server(
                str(binary),
                root / "board",
                members=root / "members",
                language=lang,
                menu=True,
                telnet=True,
                bind="127.0.0.1",
                options=[
                    *options,
                    "--ui-allow",
                    "rtbbs,mmm",
                    "--ui-default",
                    "rtbbs",
                    "--registration",
                    registration,
                ],
            )

        check_open_registration(station, language, prompt, secret, x86)

        with closing(station("en", "approval")) as server:
            check_retained_menu(server, x86, prompt, secret, menu)
            check_application_receipt(server, x86, prompt, applicant)
        approve(root, binary, options, secret, applicant)
        check_next_id(root, binary, options)
    print("PASS installed allocator: next ID and restart with registration closed")
    print("PASS installed approval: pending rejected, approved login after restart in MMM and MASH")
    print(
        f"PASS installed Telnet: {language} station prompt, registration, restart, "
        f"{menu_ui} station menu, approval receipt"
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("display", type=Path)
    parser.add_argument("local", type=Path)
    parser.add_argument("--x86-fixture", "--ja-mmm-fixture", action="store_true")
    args = parser.parse_args()
    exercise(args.binary, args.display, args.local, args.x86_fixture)
