"""Single-file Telnet transfer peers shared by vault and private mail scenarios."""

import sys

from test_zmodem_menu import transfer


def send_xy(client, sender, source, name, *, xmodem):
    args = ['--xmodem' if xmodem else '--ymodem', '--', name]
    return transfer(client, sender, args, source)


def receive_xy(client, receiver, target, name, *, xmodem):
    args = ['--xmodem', '--with-crc', '--', name] if xmodem else ['--ymodem', '--protect']
    return transfer(client, receiver, args, target)


def transfer_legacy(client, root, code, direction, name, directory):
    args = [str(root / 'tests/legacy_wire_peer.py'), code, direction, name]
    return transfer(client, sys.executable, args, directory, base_options=[])
