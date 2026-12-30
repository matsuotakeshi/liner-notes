"""12,000 articles plus 12,000 mails: body loading and bounded RSS growth."""

from pathlib import Path
import json
import os
import subprocess
import sys
import tempfile
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth
from test_mail import send, read as mail_read
from test_stage58 import cmd, rows


def rss(process):
    if os.name == 'nt':
        import ctypes
        from ctypes import wintypes

        class Counters(ctypes.Structure):
            _fields_ = [('cb', wintypes.DWORD), ('faults', wintypes.DWORD)] + [
                (s, ctypes.c_size_t)
                for s in (
                    'peak',
                    'working',
                    'pagedpeak',
                    'paged',
                    'nonpagedpeak',
                    'nonpaged',
                    'pagefile',
                    'pagefilepeak',
                )
            ]

        value = Counters()
        value.cb = ctypes.sizeof(value)
        call = ctypes.windll.psapi.GetProcessMemoryInfo
        call.argtypes = [wintypes.HANDLE, ctypes.POINTER(Counters), wintypes.DWORD]
        assert call(wintypes.HANDLE(int(process._handle)), ctypes.byref(value), value.cb)
        return value.working
    return int(subprocess.check_output(['ps', '-o', 'rss=', '-p', str(process.pid)]).strip()) * 1024


def open_clients(binary, station):
    server = Server(binary, station / 'notes', members=station / 'members')
    alice = Client(server.port)
    bob = Client(server.port)
    return server, alice, bob


def close_clients(server, alice, bob):
    alice.close()
    bob.close()
    server.close()


def measure_baseline(binary, station):
    server, alice, bob = open_clients(binary, station)
    try:
        auth(alice, 'alice', True)
        auth(bob, 'bob', True)
        baseline = rss(server.proc)
    finally:
        close_clients(server, alice, bob)
    return baseline


def check_loaded_store(binary, station, baseline):
    server, alice, bob = open_clients(binary, station)
    try:
        auth(alice, 'alice')
        auth(bob, 'bob')
        loaded = rss(server.proc)
        assert loaded - baseline < 48 * 1024 * 1024, (baseline, loaded)
        assert read(alice, 12000)[2].startswith('scaled-body')
        assert b'scaled-mail' in mail_read(bob, 12000)
        assert any(b'scaled' in x for x in rows(alice, 'FIND ALL * scaled-body'))
        assert post(alice, 'after', 'body', 12000) == 12001
        assert send(alice, 'bob', 'after', 'body') == 12001
        assert cmd(alice, 'SEEN 12000') == b'SEEN 12000'
    finally:
        close_clients(server, alice, bob)
    return loaded


def report_growth(baseline, loaded):
    print(
        json.dumps(
            dict(
                articles=12000,
                mails=12000,
                body_bytes=4096,
                baseline_rss=baseline,
                loaded_rss=loaded,
                growth=loaded - baseline,
            )
        )
    )


def run(binary, generator):
    binary, generator = [str(Path(executable).resolve()) for executable in (binary, generator)]
    with tempfile.TemporaryDirectory(prefix='memory63-') as tmp:
        station = Path(tmp)
        baseline = measure_baseline(binary, station)
        subprocess.run(
            [generator, str(station / 'notes'), str(station / 'members.mail'), '12000'], check=True
        )
        loaded = check_loaded_store(binary, station, baseline)
        report_growth(baseline, loaded)
    print(
        'PASS stage63 memory: body storage on disk; 12000 article/mail read/search/reply/send/seen; RSS growth <48MiB'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
