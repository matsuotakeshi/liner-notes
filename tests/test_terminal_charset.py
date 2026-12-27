#!/usr/bin/env python3
"""Exercise connection encodings with real Telnet, persistence and RAW sockets."""

import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

from test_board import Server
from test_members import auth
from test_runtime import Client as RawClient
from test_telnet import Client


def independent_charsets(port, first, codec):
    """A saved preference and an explicit override have different logout behavior."""
    second = Client(port)
    try:
        assert "日本語の案内".encode(codec) in second.until()
        first.cmd("LANG en")
        second.cmd("LANG en")
        utf8 = b"CHARSET UTF-8\r\n"
        default = f"CHARSET {codec}\r\n".encode()
        assert utf8 in first.cmd("CHARSET UTF-8")
        first.send(b"REGISTER reader\r\nverified-reader-4812\r\n")
        assert b"Logged in as reader" in first.until()
        first.cmd("CHARSET SAVE", b"CHARSET SAVED\r\n")
        first.until()
        first.cmd("LOGOUT")
        assert utf8 in first.cmd("CHARSET")
        assert default in second.cmd("CHARSET")

        second.cmd("LOGIN reader", b"> ")
        second.send(b"verified-reader-4812\r\n")
        restored = second.until()
        assert restored.index(utf8) < restored.index(b"Logged in as reader")
        assert default in second.cmd("LOGOUT")
        assert default in second.cmd("CHARSET")
        assert utf8 in first.cmd("CHARSET")
    finally:
        second.close()


def run(binary):
    with tempfile.TemporaryDirectory(prefix="ln-charset-") as folder:
        root = Path(folder)
        banner = root / "banner.txt"
        banner.write_text("日本語の案内\n", encoding="utf-8")
        options = ["--banner", str(banner), "--ui-policy", "MEMBERS", "--ui-allow", "rtbbs,mmm"]
        server = Server(
            binary,
            root / "board",
            members=root / "members",
            telnet=True,
            menu=True,
            language="en",
            options=options,
        )
        client = Client(server.port)
        try:
            assert "日本語の案内".encode() in client.until()
            choices = client.cmd("CHARSET LIST")
            assert b"Available: UTF-8" in choices, choices
            for command in ("CHARSET list", "charset    LIST", "cHaRsEt   list"):
                assert b"Available: UTF-8" in client.cmd(command)
            for command in ("CHARSET LISTS", "CHARSET SAVED", "CHARSET RESET!", "cHaRsEt LiSt"):
                assert b"Unsupported charset" in client.cmd(command)
            for command in ("CHARSET SAVE", "CHARSET RESET", "CHARSET save", "CHARSET reset"):
                assert b"Please log in" in client.cmd(command)
            for codec in ("CP932", "Shift_JIS", "EUC-JP"):
                if codec.encode() not in choices:
                    assert not os.environ.get("LINER_NOTES_REQUIRE_CHARSETS"), choices
                    print(f"UNAVAILABLE: {codec} in this system iconv")
                    continue
                assert f"CHARSET {codec}\r\n".encode() in client.cmd(f"charset {codec}")
                current = client.cmd("CHARSET LIST")
                assert f"CHARSET {codec}\r\n".encode() in current
                assert b"Available: UTF-8" in current
                encoded = "日本語".encode(codec)
                client.send(b"ECHO " + encoded[:1])
                client.send(b"\xff\xf1")
                client.send(encoded[1:] + b"\r\n")
                assert client.until().count(encoded) >= 2
                assert b"Unsupported charset" in client.cmd("CHARSET UTF-16")
                assert encoded in client.cmd(b"ECHO " + encoded)
            assert b"CHARSET UTF-8\r\n" in client.cmd("CHARSET UTF-8")
            codec = next(
                (name for name in ("CP932", "Shift_JIS", "EUC-JP") if name.encode() in choices),
                None,
            )
            if codec:
                assert f"CHARSET {codec}".encode() in client.cmd(f"CHARSET {codec}")
                bad_lead = b"\xa4" if codec == "EUC-JP" else b"\x82"
                assert b"Invalid text for this terminal charset" in client.cmd(b"PING " + bad_lead)
                client.cmd("LANG ja")
                assert "通信文字コードに合わない入力".encode(codec) in client.cmd(
                    b"PING " + bad_lead
                )
                client.cmd("LANG en")
                assert b"PONG" in client.cmd("PING")
                password = "verified-日本語-4812"
                client.send(b"REGISTER kana\r\n" + password.encode(codec) + b"\r\n")
                assert b"Logged in as kana" in client.until()
                assert password.encode(codec) not in client.wire
                client.cmd("UI mmm", b"UI preference saved.")
                client.until(b"MAIN>> ")
                assert f"CHARSET {codec}\r\n".encode() in client.cmd("CHARSET", b"MAIN>> ")
                client.cmd("UI RESET", b"UI PREF SAVED DEFAULT")
                client.until()
                client.cmd("CHARSET SAVE", b"CHARSET SAVED\r\n")
                client.until()
                client.cmd("POST", b"> ")
                client.cmd("受入記事".encode(codec), b"Body > ")
                body = "日本語と①" if codec == "CP932" else "日本語の本文"
                client.cmd(body.encode(codec), b"Body > ")
                client.cmd("CHARSET RESET", b"Body > ")
                assert b"Saved article #1" in client.cmd(".")
                article = client.cmd("1")
                assert body.encode(codec) in article and b"CHARSET RESET" in article
                client.close()
                server.close()
                raw_server = Server(binary, root / "board", members=root / "members")
                raw = RawClient(raw_server.port)
                try:
                    auth(raw, "kana", password=password)
                    raw.send(b"ECHO " + body.encode() + b"\n")
                    raw.expect(body.encode())
                finally:
                    raw.close()
                    raw_server.close()
                server = Server(
                    binary,
                    root / "board",
                    members=root / "members",
                    telnet=True,
                    menu=True,
                    language="en",
                    options=options,
                )
                client = Client(server.port)
                client.until()
                # Listing and rejected choices must still allow login restoration.
                assert b"Available: UTF-8" in client.cmd("CHARSET LIST")
                assert b"Unsupported charset" in client.cmd("CHARSET UTF-16")
                assert b"CHARSET UTF-8\r\n" in client.cmd("CHARSET")
                client.cmd("LOGIN kana", b"> ")
                client.send(password.encode() + b"\r\n")
                restored = client.until()
                switch = f"CHARSET {codec}\r\n".encode()
                assert restored.index(switch) < restored.index(b"Logged in as kana"), restored
                assert password.encode() not in client.wire
                assert body.encode(codec) in client.cmd("1")
                assert b"CHARSET UTF-8\r\n" in client.cmd("LOGOUT")
                client.close()
                client = Client(server.port)
                client.until()
                assert b"CHARSET UTF-8\r\n" in client.cmd("CHARSET UTF-8")
                # A failed switch must not undo a successful connection override.
                assert b"Unsupported charset" in client.cmd("CHARSET UTF-16")
                assert b"Available: UTF-8" in client.cmd("CHARSET LIST")
                client.cmd("LOGIN kana", b"> ")
                client.send(password.encode() + b"\r\n")
                signed_in = client.until()
                assert b"Logged in as kana" in signed_in and switch not in signed_in
                assert body.encode() in client.cmd("1")
                client.cmd("MENU")
                client.cmd("CHARSET RESET", b"CHARSET SAVED DEFAULT\r\n")
                client.until()
                client.close()
                client = Client(server.port)
                client.until()
                client.cmd("LOGIN kana", b"> ")
                client.send(password.encode() + b"\r\n")
                reset = client.until()
                assert b"Logged in as kana" in reset and switch not in reset
                print(
                    "PASS: member charset save, restart restore, logout, explicit override and reset"
                )
        finally:
            client.close()
            server.close()

        if codec:
            server = Server(
                binary,
                root / "startup",
                members=root / "startup-users",
                menu=True,
                telnet=True,
                options=["--charset", codec, "--banner", str(banner)],
            )
            client = Client(server.port)
            try:
                welcome = client.until()
                assert "日本語の案内".encode(codec) in welcome
                independent_charsets(server.port, client, codec)
            finally:
                client.close()
                server.close()

            server = Server(binary, root / "raw", options=["--charset", codec])
            try:
                opaque = "日本語①".encode()
                with socket.create_connection(("127.0.0.1", server.port), timeout=5) as sock:
                    sock.sendall(b"ECHO " + opaque + b"\n")
                    data = b""
                    while opaque not in data:
                        packet = sock.recv(4096)
                        assert packet, data
                        data += packet
                    assert b"RTBBS-PROBE" in data
            finally:
                server.close()

        rejected = subprocess.run(
            [binary, "--charset", "CP932//IGNORE", "0"], capture_output=True, check=False, timeout=5
        )
        assert rejected.returncode == 2 and b"invalid --charset" in rejected.stderr
        print("PASS: Telnet charset selection and fragmented input")
        if codec:
            print(f"PASS: {codec} Telnet with UTF-8 authentication/storage and RAW passthrough")


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
