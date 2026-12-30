"""Web presentation of the shared unprivileged BBS transport."""

import re
from .bbs_transport import (
    Bridge as Bridge,
    BridgeError as BridgeError,
    TelnetDecoder as TelnetDecoder,
)
from .reports import parse_report


def empty_view():
    return {
        'boards': [],
        'notes': [],
        'mail': [],
        'profiles': [],
        'files': [],
        'file_boards': [],
        'tree': [],
        'matches': [],
        'next': 0,
    }


def _read_file_row(data, line):
    m = re.fullmatch(r'VBOARD ([01]) (\S+)(?: \| (.*))?', line)
    if m:
        data['file_boards'].append({'upload': m[1] == '1', 'path': m[2], 'title': m[3] or m[2]})
    m = re.fullmatch(r'FILEITEM (\d+) (\d+) (.*)', line)
    if m:
        data['files'].append({'id': int(m[1]), 'size': int(m[2]), 'name': m[3]})
    m = re.fullmatch(r'FILEDETAIL (\d+) (ASCII|BINARY) (\d+) (.*)', line)
    if m:
        for item in data['files']:
            if item['id'] == int(m[1]):
                item.update(attribute=m[2], downloads=int(m[3]), description=m[4])


# These list fields stay strings, even for IDs and counts. A board row may
# also match a tree entry, so the response header gates only the latter.
_BOARD_ROW = re.compile(
    r'\s*#(?P<id>\d+) parent=(?P<parent>\d+) depth=(?P<depth>\d+) '
    r'write=(?P<write>yes|no) unread=(?P<unread>\d+|-) (?P<title>.*)'
)
_NOTE_ROW = re.compile(
    r'#(?P<id>\d+) replies=(?P<replies>\d+) latest=(?P<latest>\d+) '
    r'updated=(?P<updated>\S+) unread=(?P<unread>\d+|-) (?P<title>.*)'
)
_MAIL_ROW = re.compile(
    r'MAIL ROW (?P<id>\d+) (?P<sender>\S+) (?P<recipient>\S+) (?P<read>[01]) (?P<title>.*)'
)
_TREE_ROW = re.compile(r'\s*#(?P<id>\d+) parent=(?P<parent>\d+) depth=(?P<depth>\d+) (?P<title>.*)')
_MATCH_ROW = re.compile(r'(?P<id>\d+) (?P<board>\d+) (?P<parent>\d+) (?P<title>.*)')


def _read_list_rows(data, text, lines):
    """Apply details to prior rows only, retaining the last continuation position."""
    tree = text.startswith('TREE ')
    matches = text.startswith(('FIND ', 'NEWS '))
    for line in lines:
        _read_file_row(data, line)
        if m := _BOARD_ROW.fullmatch(line):
            data['boards'].append(m.groupdict())
        if m := _NOTE_ROW.fullmatch(line):
            data['notes'].append(m.groupdict())
        if m := _MAIL_ROW.fullmatch(line):
            data['mail'].append(m.groupdict())
        if m := re.fullmatch(r'(?:MAIL )?END NEXT (\d+)', line):
            data['next'] = int(m[1])
        if tree and (m := _TREE_ROW.fullmatch(line)):
            data['tree'].append(m.groupdict())
        if matches and (m := _MATCH_ROW.fullmatch(line)):
            data['matches'].append(m.groupdict())


def _sized_body(text, start, length):
    """The record offset is in characters, the body length is in UTF-8 bytes."""
    return text[start:].encode('utf-8')[: int(length)].decode('utf-8')


def _read_article(data, text):
    m = re.search(
        r'(?:^|\r\n)ARTICLE (\d+) PARENT (\d+)([^\r\n]*)\r\nTITLE ([^\r\n]*)\r\nBODY (\d+)\r\n',
        text,
    )
    if m:
        body = _sized_body(text, m.end(), m[5])
        data['article'] = {
            'id': int(m[1]),
            'parent': int(m[2]),
            'meta': m[3].strip(),
            'title': m[4],
            'body': body,
        }


def _read_mail(data, text):
    """Only attachment records preceding the message header belong to the envelope."""
    m = re.search(
        r'(?:^|\r\n)MAIL ITEM (\d+) FROM (\S+) TO (\S+) READ (\d+) REPLY (\d+)\r\nTITLE ([^\r\n]*)\r\nBODY\r\n',
        text,
    )
    if m:
        end = text.rfind('MAIL END\r\n')
        attachments = [
            {'id': int(row[1]), 'size': int(row[2]), 'name': row[3]}
            for row in re.finditer(
                r'^MAIL ATTACHMENT (\d+) SIZE (\d+) NAME ([^\r\n]+)\r?$', text[: m.start()], re.M
            )
        ]
        data['message'] = {
            'id': int(m[1]),
            'sender': m[2],
            'recipient': m[3],
            'read': int(m[4]),
            'parent': int(m[5]),
            'title': m[6],
            'body': text[m.end() : end],
            'attachments': attachments,
        }


def _read_profiles(data, text, lines):
    if text.startswith('PROFILES '):
        for line in lines[1:]:
            m = re.fullmatch(r'(\d+) (\S+) (.*)', line)
            if m:
                data['profiles'].append({'id': int(m[1]), 'login': m[2], 'handle': m[3]})
    m = re.match(r'PROFILE (\d+) (\S+)\r\n', text)
    if m:
        profile = {'id': int(m[1]), 'login': m[2], 'fields': {}}
        for line in lines[1:]:
            if line.startswith(('PROFILEBODY ', 'END PROFILE')):
                break
            key, _, value = line.partition(' ')
            if key:
                profile['fields'][key] = value
        bio = re.search(r'\r\nPROFILEBODY (\d+)\r\n', text)
        if bio:
            profile['fields']['BIO'] = _sized_body(text, bio.end(), bio[1])
        data['profile'] = profile


def response_data(text):
    """Interpret documented raw records. Never turn user content into HTML."""
    lines = text.splitlines()
    data = empty_view()
    _read_list_rows(data, text, lines)
    _read_article(data, text)
    _read_mail(data, text)
    _read_profiles(data, text, lines)
    report = parse_report(text)
    if report:
        data['report'] = report
    return data
