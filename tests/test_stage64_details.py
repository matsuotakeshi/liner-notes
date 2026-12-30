"""Stage64 actual 256 KiB content, registration review, readers and timed editor."""

from pathlib import Path
import sys
import tempfile
import time
from test_board import Server, post, read
from test_runtime import Client
from test_members import auth, PASSWORD
from test_mail import send, read as read_mail
from test_stage58 import cmd, rows


def until(c, marker):
    c.sock.settimeout(15)
    while marker not in c.buf:
        try:
            data = c.sock.recv(8192)
        except TimeoutError:
            raise AssertionError(('waiting for', marker, 'received', c.buf[:300], c.buf[-200:]))
        assert data, c.buf
        c.buf += data
    at = c.buf.index(marker) + len(marker)
    out, c.buf = c.buf[:at], c.buf[at:]
    return out


def check_article_and_draft(admin, body, expected):
    literal = 'FIND all MiXeD ' + 'x' * (4096 - len('FIND all MiXeD '))
    assert post(admin, 'input4096', literal) == 1
    assert read(admin, 1)[2] == literal + '\r\n'
    assert post(admin, 'large', body) == 2
    assert read(admin, 2)[2] == expected
    assert cmd(admin, 'POST overflow').startswith(b'EDIT')
    admin.send((body + '\nextra\n').encode())
    assert admin.line().startswith(b'ERR body limit 262144')
    assert cmd(admin, '/SAVE').startswith(b'DRAFT STORED')
    assert cmd(admin, '/CANCEL') == b'CANCELLED'


def check_mail_scan_and_import(admin, member, body, expected):
    assert send(admin, 'alice', 'large-mail', body) == 1
    assert b'END-LARGE' in read_mail(member, 1)
    assert send(admin, 'alice', 'second', 'secondbody') == 2
    member.send(b'MAIL SCAN DESC\n')
    assert b'MAIL ITEM 2' in until(member, b'MAIL END\r\n')
    member.send(b'-1\n')
    assert b'MAIL ITEM 1' in until(member, b'MAIL END\r\n')
    assert cmd(member, 'CONTINUE') == b'MAIL SCAN END'
    assert cmd(member, 'MAIL GET 1') == b'MAIL IMPORTED TO BUFFER'
    cmd(member, 'MAIL EXIT')
    assert cmd(member, 'POST imported').startswith(b'EDIT')
    assert cmd(member, '/BUFFER') == b'BUFFER IMPORTED'
    assert cmd(member, '.') == b'SAVED 3'
    assert read(member, 3)[2] == expected


def check_reverse_scan(admin):
    # SCAN preserves its starting subtree while it moves to a child board.
    admin.send(b'MAIL EXIT\n')
    admin.line()
    admin.send(b'SCAN DESC ALL * *\n')
    assert b'ARTICLE 3' in until(admin, b'END\r\n')
    admin.send(b'-2\n')
    assert b'ARTICLE 1' in until(admin, b'END\r\n')
    assert cmd(admin, 'CONTINUE') == b'SCAN END'


def check_timed_input(admin):
    # Receive mode ends on idle and never posts without confirmation.
    assert cmd(admin, 'EDITOR LINE')
    assert cmd(admin, 'POST receive').startswith(b'EDIT')
    admin.send(b'U\n')
    assert b'Receiving text' in admin.line()
    admin.send(b'Mixed Needle Needle\n')
    until(admin, b'Text received. Continue editing.\r\n')
    admin.send(b'S Needle\n')
    assert b'Mixed Needle Needle' in admin.line()
    assert admin.line() == b'Matches: 2'
    admin.send(b'0\n')
    assert b'W: write' in until(admin, b'> ')
    assert cmd(admin, 'w') == b'SAVED 4'
    assert read(admin, 4)[2] == 'Mixed Needle Needle\r\n'


def check_content_limits(binary, board, members):
    server = Server(binary, board, members=members, language='en')
    admin = Client(server.port)
    member = Client(server.port)
    body = '\n'.join(['x' * 4094] * 63 + ['y' * 4085 + 'END-LARGE'])
    expected = body.replace('\n', '\r\n') + '\r\n'
    assert len(expected) == 262144
    try:
        auth(admin, 'admin', True)
        auth(member, 'alice', True)
        check_article_and_draft(admin, body, expected)
        check_mail_scan_and_import(admin, member, body, expected)
        check_reverse_scan(admin)
        check_timed_input(admin)
    finally:
        admin.close()
        member.close()
        server.close()
    return expected


def submit_application(applicant):
    applicant.send(b'REGISTER\n')
    until(applicant, b': ')
    assert cmd(applicant, '/cAnCeL') == b'CANCELLED'
    applicant.send(b'REGISTER\n')
    fields = [
        'Jane Doe',
        'Kana',
        'Private Street',
        '012345',
        '2000-02-29',
        'X68000',
        'Handle',
        'Tokyo',
        'Coder',
        'Music',
        'https://example.org',
        'Contact',
        'Other BBS',
        'Private note',
    ]
    for value in fields:
        until(applicant, b': ')
        applicant.send((value + '\n').encode())
    review = until(applicant, b'> ')
    assert b'Jane Doe' in review and b'Y:confirm' in review
    applicant.send(b'Y\n')
    applicant.expect(b'PASSWORD')
    assert cmd(applicant, PASSWORD) == b'APPLICATION SAVED u000003'


def check_application_review(admin, applicant):
    details = rows(admin, 'APPLICATION 3', b'END APPLICATION')
    assert b'REALNAME Jane Doe' in details and b'SYSOPNOTE Private note' in details, details
    assert cmd(admin, 'APPLICATIONSET 3 MACHINE FreeBSD') == b'PROFILE SAVED'
    assert cmd(admin, 'APPLICATIONSET 3 SYSOPNOTE Corrected note') == b'APPLICATION SAVED'
    assert cmd(admin, 'APPROVE 3').startswith(b'RIGHTS')
    time.sleep(1.05)
    auth(applicant, 'u000003')
    assert b'MACHINE FreeBSD' in rows(applicant, 'PROFILE', b'END PROFILE')
    assert cmd(applicant, 'APPLICATION 3') == b'ERR admin required'


def check_registration_and_resume(binary, board, members, admins, expected):
    admins.write_text('1\n')
    registration_options = [
        '--registration',
        'approval',
        '--id-mode',
        'auto',
        '--registration-form',
        'detailed',
    ]
    server = Server(
        binary, board, members=members, admins=admins, language='en', options=registration_options
    )
    admin = Client(server.port)
    applicant = Client(server.port)
    try:
        auth(admin, 'admin')
        submit_application(applicant)
        check_application_review(admin, applicant)
        assert cmd(admin, 'RESUME').startswith(b'DRAFT RESUMED')
        assert cmd(admin, '.') == b'SAVED 5'
        assert read(admin, 5)[2] == expected
    finally:
        admin.close()
        applicant.close()
        server.close()


def check_approved_account_after_restart(binary, board, members, admins, expected):
    server = Server(binary, board, members=members, admins=admins, language='en')
    approved = Client(server.port)
    try:
        auth(approved, 'u000003')
        assert b'MACHINE FreeBSD' in rows(approved, 'PROFILE', b'END PROFILE')
        assert read(approved, 5)[2] == expected
    finally:
        approved.close()
        server.close()


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='stage64-details-') as d:
        directory = Path(d)
        board = directory / 'notes'
        members = directory / 'members'
        admins = directory / 'admins'
        expected = check_content_limits(binary, board, members)
        check_registration_and_resume(binary, board, members, admins, expected)
        check_approved_account_after_restart(binary, board, members, admins, expected)
    print(
        'PASS stage64 4096-byte input, 256KiB article/mail/draft/buffer, reverse/relative reads, timed U, confirmation, generated IDs, detailed application and review/restart'
    )


if __name__ == '__main__':
    run(sys.argv[1])
