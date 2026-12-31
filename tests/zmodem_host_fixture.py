"""Construct the local ZMODEM test launcher without starting a transfer."""

import shlex
import sys


def zmodem_host_command(script, receiver, sender, spool, *, timeout):
    return shlex.join(
        [
            sys.executable,
            str(script),
            '--receiver',
            receiver,
            '--sender',
            sender,
            '--spool-root',
            str(spool),
            '--timeout',
            str(timeout),
        ]
    )


def install_zmodem_host(helper, script, receiver, sender, spool, *, encoding, timeout=5):
    command = zmodem_host_command(script, receiver, sender, spool, timeout=timeout)
    helper.write_text('#!/bin/sh\nexec ' + command + ' -- "$@"\n', encoding=encoding)
    helper.chmod(0o700)


def write_transfer_helper(workdir, root, receiver, sender, spool, *, timeout=5):
    helper = workdir / 'helper'
    install_zmodem_host(
        helper,
        root / 'scripts/zmodem_host.py',
        receiver,
        sender,
        spool,
        encoding=None,
        timeout=timeout,
    )
    return helper
