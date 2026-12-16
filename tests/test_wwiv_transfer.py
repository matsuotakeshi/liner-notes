"""WWIV PDS over a real Telnet connection and the existing lrzsz helper."""

from contextlib import closing
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

from test_board import Server
from test_members import auth
from test_runtime import Client as Raw
from test_telnet import Client
from test_wwiv_ui import BATCH, PDS, OPTIONS, login, tool
from test_zmodem_menu import transfer


def run(binary, vaultctl, receiver, sender):
    with tempfile.TemporaryDirectory(prefix="ln-wwiv-wire-") as tmp:
        root = Path(tmp)
        vault, notes, members, source, target, spool = (
            root / name for name in ("vault", "notes", "members", "source", "target", "spool")
        )
        for directory in (source, target, spool):
            directory.mkdir(mode=0o700)
        extra = "extra.bin"
        (source / extra).write_bytes(b"Second batch file\0\xff\r\n")
        tool(vaultctl, "init", vault)
        tool(vaultctl, "import", vault, source / extra, extra, "Second batch item")
        helper = root / "helper"
        repository = Path(__file__).resolve().parents[1]
        script = repository / "scripts/zmodem_host.py"
        command = shlex.join(
            [
                sys.executable,
                str(script),
                "--receiver",
                str(receiver),
                "--sender",
                str(sender),
                "--spool-root",
                str(spool),
                "--timeout",
                "5",
            ]
        )
        helper.write_text(f'#!/bin/sh\nexec {command} -- "$@"\n', encoding="utf-8")
        helper.chmod(0o700)

        with closing(Server(str(binary), notes, members=members)) as seed:
            with closing(Raw(seed.port)) as raw:
                auth(raw, "wwiver", True)

        with closing(
            Server(
                str(binary),
                notes,
                members=members,
                vault=vault,
                zhelper=helper,
                telnet=True,
                menu=True,
                language="en",
                options=[*OPTIONS, "--display-dir", str(repository / "resources/default")],
            )
        ) as server:
            with closing(Client(server.port)) as client:
                login(client, "wwiver")
                client.cmd("T", PDS)
                name = "WWIV-TRANSFER.BIN"
                payload = bytes(range(256)) * 8
                (source / name).write_bytes(payload)
                client.cmd("U WWIV wire verification", b"Protocol (or Q)> ")
                client.cmd("Z", b"1 GiB.\r\n")
                code, out, error = transfer(client, str(sender), ["--", name], source, prompt=PDS)
                assert code == 0 and b"Transfer complete:" in out, (code, out, error)

                page = client.cmd("S " + name, PDS)
                match = re.search(rb"(?m)^ *([0-9]+) +[0-9]+ +WWIV-TRANSFER\.BIN", page)
                assert match, page
                ident = int(match[1])
                client.cmd("D " + str(ident), b"Protocol (or Q)> ")
                client.cmd("Z", b"1 GiB.\r\n")
                code, out, error = transfer(
                    client, str(receiver), ["--restricted"], target, prompt=PDS
                )
                assert code == 0 and b"Transfer complete:" in out, (code, out, error)
                assert (target / name).read_bytes() == payload
                (target / name).unlink()

                client.cmd("X", BATCH)
                assert b"File selected" in client.cmd("A " + str(ident), BATCH)
                assert b"File selected" in client.cmd("A 1", BATCH)
                client.cmd("O", b"16 GiB total.\r\n")
                client.send(b"\x18" * 8 + b"\x08" * 8)
                cancelled = client.until(BATCH)
                if b"Transfer timed out" in cancelled:
                    server.expected_errors.append("ZMODEM failure: TIMEOUT")
                assert b"pending" in client.cmd("L", BATCH)

                client.cmd("O", b"16 GiB total.\r\n")
                code, out, error = transfer(
                    client, str(receiver), ["--restricted"], target, prompt=b"Transfer complete:"
                )
                assert code == 0 and (target / name).read_bytes() == payload, (code, out, error)
                assert (target / extra).read_bytes() == (source / extra).read_bytes()
                while client.sock.recv(8192):
                    pass  # The socket timeout bounds the wait for the expected disconnect.
    print(
        "PASS WWIV PDS real ZMODEM upload/download, cancelled batch, batch bytes and success-only disconnect"
    )


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
