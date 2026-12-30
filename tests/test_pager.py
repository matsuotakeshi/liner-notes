import pathlib
import sys
import tempfile
from test_board import Server, post
from test_runtime import Client
from test_ui import Menu
from test_telnet import Client as TelnetClient

MORE = b'[Enter/Q/OFF]> '
JA = '[続:Enter/止:Q/OFF]> '.encode()


def chunk(c, more=MORE):
    while True:
        for end in [more, JA, b'] > ']:
            if end in c.buf:
                n = c.buf.index(end) + len(end)
                out, c.buf = c.buf[:n], c.buf[n:]
                return out, end
        if isinstance(c, TelnetClient):
            c.receive()
        else:
            data = c.sock.recv(8192)
            assert data
            c.buf += data


def command(c, text):
    c.send(text.encode() + b'\r\n')
    return chunk(c)


def seed_articles(binary, board):
    server = Server(binary, board)
    reader = Client(server.port)
    body = '\n'.join(f'row-{i:02d} 本文' for i in range(40))
    long_line = '日本語' * 90
    try:
        post(reader, 'paged', body)
        post(reader, 'long', long_line)
    finally:
        reader.close()
        server.close()
    return long_line


def check_page_delivery(reader, other):
    assert 'row-39' in reader.cmd('READ 1')
    assert 'OFF' in reader.cmd('PAGER')
    reader.cmd('PAGER ON')
    reader.cmd('PAGER SIZE 80 8')
    first, end = command(reader, 'READ 1')
    assert end == MORE and b'row-39' not in first
    assert 'row-39' in other.cmd('READ 1')
    assert 'PONG' in other.cmd('PING')
    combined = first.replace(MORE, b'')
    pages = 1
    while end == MORE:
        out, end = command(reader, '')
        combined += out.replace(MORE, b'')
        pages += 1
        assert pages < 30
    for i in range(40):
        assert combined.count(f'row-{i:02d}'.encode()) == 1
    assert pages > 2


def check_cancel_and_flush(reader):
    command(reader, 'READ 1')
    out, end = command(reader, 'Q')
    assert end == b'] > ' and b'row-39' not in out
    command(reader, 'READ 1')
    out, end = command(reader, 'OFF')
    assert end == b'] > ' and b'row-39' in out
    assert 'OFF' in reader.cmd('PAGER') and 'row-39' in reader.cmd('READ 1')
    reader.cmd('PAGER ON')
    reader.cmd('LANG ja')
    out, end = command(reader, 'READ 1')
    assert end == JA
    command(reader, '/CANCEL')
    reader.cmd('LANG en')


def check_narrow_wrapping(reader, long_line):
    reader.cmd('PAGER SIZE 20 5')
    out, end = command(reader, 'READ 2')
    combined = out.replace(MORE, b'')
    while end == MORE:
        out, end = command(reader, '')
        combined += out.replace(MORE, b'')
    text = combined.decode()
    assert long_line in text.replace('\r\n', '')
    assert 'width 20-240' in reader.cmd('PAGER SIZE 0 0')


def check_raw_bypass(reader):
    reader.cmd('RAW', 'RAW\r\n')
    reader.send(b'READ 1\n')
    raw = reader.until('END\r\n')
    assert 'row-39' in raw and 'Enter/Q/OFF' not in raw


def check_menu_paging(binary, board, long_line):
    server = Server(binary, board, menu=True, language='en')
    reader, other = Menu(server.port), Menu(server.port)
    try:
        reader.until()
        other.until()
        check_page_delivery(reader, other)
        check_cancel_and_flush(reader)
        check_narrow_wrapping(reader, long_line)
        check_raw_bypass(reader)
        reader.close()
        reader = Menu(server.port)
        reader.until()
        assert 'OFF' in reader.cmd('PAGER')
    finally:
        reader.close()
        other.close()
        server.close()


def check_article_resize(binary, board):
    server = Server(binary, board, menu=True, telnet=True, language='en')
    reader = TelnetClient(server.port)
    try:
        reader.until()
        reader.cmd('PAGER ON')
        reader.send(bytes([255, 250, 31, 0, 80, 0, 8, 255, 240]))
        out, end = command(reader, 'READ 1')
        assert end == MORE and out.count(b'\r\n') <= 6
        # A new NAWS height affects the next page of an already open article.
        reader.send(bytes([255, 250, 31, 0, 80, 0, 60, 255, 240]))
        out, end = command(reader, '')
        assert end == b'] > ' and b'row-39' in out
        reader.send(bytes([255, 250, 31, 0, 0, 0, 0, 255, 240]))
        out, end = command(reader, 'READ 1')
        assert end == MORE and b'row-39' not in out
        command(reader, 'Q')
    finally:
        reader.close()
        server.close()


def check_local_prompt(binary, board, directory):
    local = pathlib.Path(directory) / 'site'
    resource = local / 'ui/rtbbs/en/menus/article-more.txt'
    resource.parent.mkdir(parents=True)
    resource.write_text('Local continue> ', encoding='utf-8')
    server = Server(
        binary,
        board,
        menu=True,
        telnet=True,
        language='en',
        options=['--display-local-dir', str(local)],
    )
    reader = TelnetClient(server.port)
    try:
        reader.until()
        reader.cmd('PAGER ON')
        reader.cmd('PAGER SIZE 80 8')
        more = b'Local continue> '
        combined = reader.cmd('READ 1', more)
        retry = reader.cmd('?', more)
        assert b'row-' not in retry, retry
        for _ in range(30):
            reader.send(b'\r\n')
            page, end = chunk(reader, more)
            combined += page
            if end != more:
                break
        assert end == b'] > ', combined
        assert all(combined.count(f'row-{i:02d}'.encode()) == 1 for i in range(40)), combined
    finally:
        reader.close()
        server.close()


def run(binary):
    binary = str(pathlib.Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='pager-') as directory:
        board = pathlib.Path(directory) / 'board'
        long_line = seed_articles(binary, board)
        snapshot = board.read_bytes()
        check_menu_paging(binary, board, long_line)
        print(
            'PASS: default OFF, per-session toggle, Enter/stop/flush, Japanese/English, raw bypass and reconnect isolation'
        )
        print(
            'PASS: long UTF-8 lines wrap without splitting characters, all article text delivered once, other connections remain usable'
        )
        check_article_resize(binary, board)
        check_local_prompt(binary, board, directory)
        assert board.read_bytes() == snapshot
        print(
            'PASS: Telnet NAWS dimensions, resize during paging, zero-size fallback and unchanged article storage'
        )


if __name__ == '__main__':
    run(sys.argv[1])
