"""Exercise installed standard and station resources over disposable loopback Telnet."""
import argparse
from contextlib import closing
import os
from pathlib import Path
import secrets
import tempfile

from test_board import Server
from test_telnet import Client


def exercise(binary, display, local, x86):
    if not os.geteuid():
        raise RuntimeError("Run installed display checks as the non-root fixture account")
    # The existing x86 transaction fixtures preserve a Japanese prompt and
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
    binary, display, local = (path.resolve(strict=True) for path in (binary, display, local))
    options = ["--bind", "127.0.0.1", "--display-dir", str(display), "--display-local-dir", str(local),
               "--id-mode", "auto", "--id-prefix", "ln", "--id-digits", "5",
               "--ui-policy", "MEMBERS", "--ui-allow", "rtbbs,mmm", "--ui-default", "rtbbs"]
    secret = secrets.token_hex(16).encode()
    with tempfile.TemporaryDirectory(prefix="ln-installed-display-") as tmp:
        root = Path(tmp)

        def station(lang, registration):
            return Server(str(binary), root / "board", members=root / "members", language=lang,
                          menu=True, telnet=True, options=[*options, "--registration", registration])

        with closing(station(language, "open")) as server, closing(Client(server.port)) as client:
            client.until()
            intro = client.cmd("REGISTER", prompt)
            if ("自動発行".encode() if x86 else b"assigned automatically") not in intro:
                raise AssertionError("Missing automatic registration guide")
            receipt = client.cmd(secret, ("会員IDは ".encode() if x86 else b"Your ID is ") + b"ln00001")
            if secret in receipt + client.until():
                raise AssertionError("Secret appeared in the registration output")

        with closing(station("en", "approval")) as server:
            with closing(Client(server.port)) as client:
                client.until()
                client.cmd("LOGIN ln00001", b"> " if x86 else prompt)
                answer = client.cmd(secret)
                if secret in answer or b"Logged in as ln00001" not in answer:
                    raise AssertionError("Installed runtime failed to restore the member")
                page = client.cmd("UI mmm", b"MAIN>> ") if x86 else client.cmd("MENU")
                if menu not in page:
                    raise AssertionError("Retained menu was not used")
            with closing(Client(server.port)) as client:
                client.until()
                client.cmd("REGISTER", b"> " if x86 else prompt)
                result = client.cmd(secret)
                if secret in result or b"Keep your ID ln00002" not in result or b"Logged in as" in result:
                    raise AssertionError("Missing or incorrect pending receipt")
    print(f"PASS installed Telnet: {language} station prompt, registration, restart, "
          f"{menu_ui} station menu, approval receipt")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("display", type=Path)
    parser.add_argument("local", type=Path)
    parser.add_argument("--x86-fixture", action="store_true")
    args = parser.parse_args()
    exercise(args.binary, args.display, args.local, args.x86_fixture)
