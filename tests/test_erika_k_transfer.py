"""Erika-K file actions through a real ZMODEM helper and Telnet transport."""

from contextlib import closing
from pathlib import Path
import re
import sys
import tempfile

from test_board import Server
from test_erika_k_ui import FILE, OPTIONS, login, tool
from test_members import auth
from test_runtime import Client as Raw
from test_telnet import Client
from test_zmodem_menu import install_zmodem_host, transfer


def prepare_files(vaultctl, vault, source):
    payload = bytes(range(256)) * 4
    (source / "send.bin").write_bytes(payload)
    (source / "extra.bin").write_bytes(b"another file\0\xff\r\n")
    tool(vaultctl, "init", vault)
    tool(vaultctl, "import", vault, source / "extra.bin", "extra.bin", "Second file")
    return payload


def upload_file(terminal, sender, source):
    assert b"zmodem" in terminal.cmd("PROTOCOL zmodem", FILE)
    terminal.cmd("FW Sample upload", b"1 GiB.\r\n")
    code, out, error = transfer(
        terminal, str(sender), ["--", "send.bin"], source, prompt=FILE
    )
    assert code == 0 and b"Transfer complete:" in out, (code, out, error)


def check_download(terminal, receiver, target, payload):
    files = terminal.cmd("FIND send.bin", FILE)
    match = re.search(rb"(?m)^#([0-9]+) [0-9]+ +send\.bin", files)
    assert match, files
    ident = match[1].decode()
    terminal.cmd("GET " + ident, b"1 GiB.\r\n")
    code, out, error = transfer(
        terminal, str(receiver), ["--restricted"], target, prompt=FILE
    )
    assert (
        code == 0
        and b"Transfer complete:" in out
        and (target / "send.bin").read_bytes() == payload
    )
    (target / "send.bin").unlink()
    return ident


def check_batch(terminal, receiver, target, source, ident, payload):
    assert b"File selected" in terminal.cmd("ADD " + ident, FILE)
    assert b"File selected" in terminal.cmd("ADD 1", FILE)
    terminal.cmd("BAT", b"16 GiB total.\r\n")
    code, out, error = transfer(
        terminal, str(receiver), ["--restricted"], target, prompt=FILE
    )
    assert code == 0 and (target / "send.bin").read_bytes() == payload, (
        code,
        out,
        error,
    )
    assert (target / "extra.bin").read_bytes() == (source / "extra.bin").read_bytes()


def run(binary, vaultctl, receiver, sender):
    with tempfile.TemporaryDirectory(prefix="ln-erika-wire-") as name:
        root = Path(name)
        notes, members, vault, source, target, spool = (
            root / p for p in ("notes", "members", "vault", "src", "dst", "spool")
        )
        for directory in (source, target, spool):
            directory.mkdir(mode=0o700)
        payload = prepare_files(vaultctl, vault, source)
        helper = root / "helper"
        script = Path(__file__).resolve().parents[1] / "scripts/zmodem_host.py"
        install_zmodem_host(helper, script, str(receiver), str(sender), spool, encoding='utf-8')

        with (
            closing(Server(str(binary), notes, members=members)) as seed,
            closing(Raw(seed.port)) as raw,
        ):
            auth(raw, "erikafile", True)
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
                options=OPTIONS,
            )
        ) as server:
            with closing(Client(server.port)) as terminal:
                login(terminal, "erikafile")
                terminal.cmd("FM", FILE)
                upload_file(terminal, sender, source)
                ident = check_download(terminal, receiver, target, payload)
                check_batch(terminal, receiver, target, source, ident, payload)
    print("PASS Erika-K ZMODEM upload, download and two-file batch")


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
