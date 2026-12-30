"""Interactive Telnet flows, including returning from auxiliary editor commands."""

from pathlib import Path
import sys
import tempfile
import subprocess
import time
import datetime
from test_board import Server
from test_runtime import Client
from test_telnet import Client as Telnet
from test_members import auth, PASSWORD
from test_stage58 import cmd

ROOT = Path(__file__).resolve().parents[1]


def ui(c, text):
    return c.cmd(text, b'> ')


def prepare_files(ctl, root, vault_path):
    subprocess.run([ctl, 'init', str(vault_path)], check=True, capture_output=True)

    def cli(*args):
        subprocess.run([ctl, *map(str, args)], check=True, capture_output=True)

    for path in ('-', 'files', 'files/child', 'target'):
        cli('board-set', vault_path, path, 'member', 'member')
    src = root / 'src'
    src.write_text('file contents\n')
    cli('import-in', vault_path, 'files', src, 'readme.txt', 'file description')
    for name in ('welcome', 'systemnews', 'birthday'):
        (root / (name + '.txt')).write_text(name.upper() + ' MESSAGE\n')


def create_accounts(binary, notes, users, admins):
    server = Server(binary, notes, members=users)
    admin, bob = Client(server.port), Client(server.port)
    auth(admin, 'admin', True)
    auth(bob, 'bob', True)
    today = datetime.datetime.now(datetime.timezone.utc).strftime('%m-%d')
    assert cmd(bob, 'PROFILESET BIRTHDAY 2000-' + today) == b'PROFILE SAVED'
    admin.close()
    bob.close()
    server.close()
    admins.write_text('1\n')


def check_login_and_birthday(admin, bob):
    first = admin.until()
    second = bob.until()
    assert b'WELCOME MESSAGE' in first and b'SYSTEMNEWS MESSAGE' in first
    admin_line = first.split(b'RTBBS-PROBE ')[1].split()[0].decode()
    bob_line = second.split(b'RTBBS-PROBE ')[1].split()[0].decode()
    assert admin_line != bob_line, 'the TALK destination must be a different connection'
    ui(admin, 'LOGIN admin')
    ui(admin, PASSWORD)
    ui(bob, 'LOGIN bob')
    birth = ui(bob, PASSWORD)
    assert b'BIRTHDAY MESSAGE' in birth, birth
    ui(admin, 'PAGER OFF')
    ui(bob, 'PAGER OFF')
    return bob_line


def check_profile_search(admin):
    ui(admin, 'P')
    assert b'Field' in ui(admin, 'E') + ui(admin, '2')
    assert b'Field' in ui(admin, '14')
    assert b'Value' in ui(admin, '8')
    assert b'saved' in ui(admin, 'X68000').lower()
    ui(admin, 'PROFILESET MACHINE X68000')
    ui(admin, 'MENU')
    ui(admin, 'P')
    ui(admin, 'S')
    ui(admin, '8')
    result = ui(admin, 'X68000')
    assert (
        b'PROFILE 1 admin' in result
        and b'MACHINE X68000' in result
        and b'Next:Enter' in result
    ), result
    result = ui(admin, '')
    assert b'PROFILE 2 bob' in result and b'MACHINE X68000' in result, result
    # The same field/query must survive the continuation request.
    if b'Next:Enter' in result:
        ui(admin, '0')
    ui(admin, 'MENU')


def check_file_selection_and_batch(admin):
    ui(admin, 'VAULT')
    ui(admin, 'FILEBOARD files')
    assert b'CHILD 1 files/child' in ui(admin, 'DIR')
    ui(admin, 'FILEBOARD absent')
    assert b'CHILD 1 files/child' in ui(
        admin, 'DIR'
    )  # Failed selection retains current directory.
    assert b'files/child' in ui(admin, '1')
    assert b'files|' in ui(admin, '0')
    assert b'readme.txt' in ui(admin, 'L')
    selected = ui(admin, '1')
    assert b'T:view' in selected and b'file description' in selected, selected
    assert b'BATCH FILE 1 PENDING' in ui(admin, 'b')
    ui(admin, '0')
    ui(admin, 'B')
    assert b'BATCH FILE 1 PENDING' in ui(admin, 'L')
    ui(admin, 'C')
    result = ui(admin, 'N')
    assert b'BATCH' in result
    ui(admin, 'M')
    result = ui(admin, 'target')
    assert b'FILE COPIED 1 2' in result, result
    assert b'BATCH COPY 1 DONE' in ui(admin, 'L')
    ui(admin, '0')
    ui(admin, 'MENU')


def check_editor_search_and_numbering(admin):
    ui(admin, 'BUFFER')
    ui(admin, '/EDITOR LINE')
    ui(admin, 'A')
    ui(admin, 'one needle needle')
    ui(admin, 'two needle')
    ui(admin, 'three needle')
    ui(admin, '//')
    result = ui(admin, 'S2-2 needle')
    assert b'Matches: 1' in result and b'one needle' not in result, result
    result = ui(admin, 'S1-2 needle')
    assert b'Matches: 3' in result and result.count(b'\x1b[33m') == 3, result
    ui(admin, 'M')
    result = ui(admin, 'L')
    assert b'1 one needle' in result, result
    ui(admin, 'M')
    result = ui(admin, 'L')
    assert b'1 one needle' not in result and b'one needle' in result, result


def check_editor_talk_return(admin, bob_line):
    ui(admin, '\\')
    assert b'updated' in ui(admin, 'MixedCaseMemo').lower()
    result = ui(admin, 'W')
    assert b'MixedCaseMemo' in result and b'bob' in result, result
    result = ui(admin, '#')
    assert b'STATUS' in result and b'SECONDS' in result, result
    ui(admin, 'T ' + bob_line)
    result = ui(admin, 'PrivateMixedCase')
    assert b'TEXT EDIT' in result, result
    # Auxiliary talk returns to the same draft, and retains body case/content.
    result = ui(admin, 'L')
    assert b'one needle needle' in result and b'PrivateMixedCase' not in result, result
    ui(admin, 'T ' + bob_line)
    assert b'TEXT EDIT' in ui(admin, '//')
    ui(admin, '/CANCEL')
    ui(admin, 'MENU')


def check_private_and_public_chat(admin, bob_line):
    ui(admin, 'CHAT')
    result = ui(admin, 'W')
    assert b'bob' in result, result  # Bob is outside chat.
    result = ui(admin, '#')
    assert b'STATUS' in result and b'ONLINE' in result, result
    time.sleep(0.55)
    ui(admin, 'T ' + bob_line)
    result = ui(admin, 'OneShotPrivate')
    assert b'Chat>' in result, result
    time.sleep(0.55)
    result = ui(admin, 'PublicAfterTalk')
    assert b'PublicAfterTalk' in result, result
    ui(admin, '//')


def check_local_copy_receipt(binary, root, notes, users, vault_path, admins):
    # A separate installation uses a local receipt for the same authorized operation.
    local = root / 'local'
    receipt = local / 'ui/rtbbs/en/notices/file-copied.txt'
    receipt.parent.mkdir(parents=True)
    receipt.write_text('Copy receipt from ${ROW_PARENT_ID} to ${ITEM_ID}\n', encoding='utf8')
    server = Server(
        binary,
        notes,
        members=users,
        vault=vault_path,
        admins=admins,
        menu=True,
        telnet=True,
        language='en',
        options=['--display-local-dir', str(local)],
    )
    admin, bob = Telnet(server.port), Telnet(server.port)
    try:
        for client, name in ((admin, 'admin'), (bob, 'bob')):
            client.until()
            ui(client, 'LOGIN ' + name)
            ui(client, PASSWORD)
        denied = ui(bob, 'FILECOPY 1 files/child')
        assert b'Copy receipt' not in denied and (
            b'do not have permission' in denied or b'ERR vault denied' in denied
        ), denied
        result = ui(admin, 'FILECOPY 1 files/child')
        assert b'Copy receipt from 1 to 3' in result, result
    finally:
        admin.close()
        bob.close()
        server.close()


def fill_registration_form(applicant, handle):
    for i in range(14):
        review = applicant.cmd(handle if i == 6 else '', b'> ' if i == 13 else b': ')
    return review


def check_registration_confirmation(binary, root):
    # New automatic ID format and confirmation precede account allocation.
    server = Server(
        binary,
        root / 'newnotes',
        members=root / 'newusers',
        menu=True,
        telnet=True,
        language='en',
        options=[
            '--id-mode',
            'auto',
            '--id-prefix',
            'bbs',
            '--id-digits',
            '5',
            '--registration-form',
            'detailed',
        ],
    )
    applicant = Telnet(server.port)
    try:
        applicant.until()
        applicant.cmd('REGISTER', b': ')
        fill_registration_form(applicant, 'MixedName')
        assert b'Y / E' in applicant.cmd('N', b'> ')
        assert b'REALNAME' in applicant.cmd('E', b': ')
        review = fill_registration_form(applicant, 'FinalHandle')
        assert b'HANDLE|FinalHandle' in review and b'MixedName' not in review, review
        ui(applicant, 'Y')
        result = ui(applicant, PASSWORD)
        assert b'bbs00001' in result, result
        assert b'FinalHandle' in ui(applicant, 'PROFILE bbs00001')
    finally:
        applicant.close()
        server.close()


def run(binary, ctl):
    binary, ctl = map(lambda path: str(Path(path).resolve()), (binary, ctl))
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        notes = root / 'notes'
        users = root / 'users'
        vault_path = root / 'vault'
        admins = root / 'admins'
        prepare_files(ctl, root, vault_path)
        create_accounts(binary, notes, users, admins)
        server = Server(
            binary,
            notes,
            members=users,
            vault=vault_path,
            admins=admins,
            menu=True,
            telnet=True,
            language='en',
            options=['--login-text-dir', str(root)],
        )
        admin, bob = Telnet(server.port), Telnet(server.port)
        try:
            bob_line = check_login_and_birthday(admin, bob)
            check_profile_search(admin)
            check_file_selection_and_batch(admin)
            check_editor_search_and_numbering(admin)
            check_editor_talk_return(admin, bob_line)
            check_private_and_public_chat(admin, bob_line)
        finally:
            admin.close()
            bob.close()
            server.close()
        check_local_copy_receipt(binary, root, notes, users, vault_path, admins)
        check_registration_confirmation(binary, root)
    print(
        'PASS stage69 Telnet file/batch/hierarchy, profile forms, editor ranges/highlights/numbers, memo, W/#/one-shot T, birthday and registration confirmation'
    )


if __name__ == '__main__':
    run(*sys.argv[1:])
