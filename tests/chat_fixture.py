"""Shared chat participants and line-oriented assertions for socket tests."""

from member_fixture import register_station_members


def register_members(binary, data, members, admins):
    register_station_members(binary, data, members, ('alice', 'bob', 'carol'))
    admins.write_text('1\n')


def until(c, prefix):
    for _ in range(80):
        line = c.line()
        if line.startswith(prefix):
            return line
    raise AssertionError(prefix)


def join(c):
    c.send(b'CHAT\n')
    c.expect(b'CHAT OPEN')
    ident = c.greeting.split()[1]
    return until(c, b'CHAT JOIN ' + ident + b' ')


def command(c, text, prefix):
    c.send(text.encode() + b'\n')
    return until(c, prefix)


def roster(c, forbidden=b'private-secret'):
    c.send(b'W\n')
    lines = []
    while True:
        line = c.line()
        assert forbidden not in line and b'PRIVATE' not in line, line
        if line == b'CHAT END':
            return lines
        lines.append(line)
