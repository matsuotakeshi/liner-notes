"""Reject invalid options; failed exec and empty/limited menus remain usable."""

from pathlib import Path
import subprocess
import sys
import tempfile
import time
from test_board import Server
from test_telnet import Client


def prepare_invalid_game(directory):
    game = directory / 'bad-exec'
    game.write_text('#!/nonexistent/liner-notes-interpreter\n')
    game.chmod(0o700)
    config = directory / 'doors'
    base = f'1|0|30|{game}|{directory}|Broken executable'
    return game, config, base


def try_invalid_config(binary, config, directory):
    result = subprocess.run(
        [binary, '--doors', str(config), '0', str(directory / 'notes')],
        capture_output=True,
        timeout=10,
    )
    return result


def check_invalid_options(binary, directory, game, config, base):
    for bad in [
        '',
        'dorinfo1:0',
        'dorinfo1:33',
        'dorinfo1:-1',
        'dorinfo1:1junk',
        'dorinfo1:1|extra',
        'none:0',
        'none:999999999999999999999',
        'unknown:1',
    ]:
        config.write_text(
            f'9|0|30|{game}|{directory}|Accepted before invalid row\n' + base + '|' + bad + '\n'
        )
        result = try_invalid_config(binary, config, directory)
        assert result.returncode and b'LISTEN ' not in result.stdout, (
            bad,
            result.stdout,
            result.stderr,
        )


def check_invalid_rows(binary, directory, game, config, base):
    invalid_rows = [
        base + '\n' + base,  # duplicate identity
        f'1|0|30|{game}|{directory}/missing|Missing directory',
        f'1|0|30|{directory}|{directory}|Executable is a directory',
        f'1|0|30|{game}|{directory}|Control\x1btitle',
        '#' + ('x' * 4096),
    ]
    for row in invalid_rows:
        config.write_text(row + '\n')
        result = try_invalid_config(binary, config, directory)
        assert result.returncode and b'LISTEN ' not in result.stdout, (
            row[:120],
            result.stdout,
            result.stderr,
        )


def configured_server(binary, directory, config):
    return Server(
        binary,
        directory / 'notes',
        members=directory / 'members',
        menu=True,
        telnet=True,
        language='en',
        options=['--doors', str(config)],
    )


def check_failed_launch(binary, directory, config, base, options):
    config.write_text(base + '|' + options + '\n')
    server = configured_server(binary, directory, config)
    player = Client(server.port)
    try:
        player.until()
        player.send(
            b'REGISTER alice\r\nconfig-password\r\n'
            if options == 'none:1'
            else b'LOGIN alice\r\nconfig-password\r\n'
        )
        assert b'Logged in' in player.until()
        player.cmd('GAMES', b'0:main] > ')
        for _ in range(2):
            out = player.cmd('1', b'0:main] > ')
            assert b'Back to BBS' in out, out
            time.sleep(0.1)
        assert not list(directory.glob('.liner-door-run-*'))
    finally:
        player.close()
        server.close()


def check_empty_menu(binary, directory):
    server = Server(
        binary,
        directory / 'notes',
        members=directory / 'members',
        menu=True,
        telnet=True,
        language='en',
    )
    player = Client(server.port)
    try:
        player.until()
        player.send(b'LOGIN alice\r\nconfig-password\r\n')
        player.until()
        assert b'No games are available' in player.cmd('GAMES', b'0:main] > ')
        assert b'MAIN' in player.cmd('0')
    finally:
        player.close()
        server.close()


def check_unavailable_lobby(binary, directory, config):
    config.write_text('26|0|30|-|-|AREA-PC88 - Multiplayer Lobby|none:2|route=areapc88\n')
    server = configured_server(binary, directory, config)
    player = Client(server.port)
    try:
        player.until()
        player.send(b'LOGIN alice\r\nconfig-password\r\n')
        assert b'Logged in' in player.until()
        assert b'AREA-PC88 - Multiplayer Lobby' in player.cmd('GAMES', b'0:main] > ')
        assert b'Game unavailable' in player.cmd('26', b'0:main] > ')
        assert b'MAIN' in player.cmd('0')
    finally:
        player.close()
        server.close()


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='ln-door-config-') as tmp:
        directory = Path(tmp)
        game, config, base = prepare_invalid_game(directory)
        check_invalid_options(binary, directory, game, config, base)
        check_invalid_rows(binary, directory, game, config, base)
        for options in ['none:1', 'dorinfo1:1']:
            check_failed_launch(binary, directory, config, base, options)
        check_empty_menu(binary, directory)
        check_unavailable_lobby(binary, directory, config)
    print(
        'PASS Door config validation, failed exec cleanup/retry, slots without dropfiles and empty menu'
    )


if __name__ == '__main__':
    run(sys.argv[1])
