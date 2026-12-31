"""Service listings, transfers, call messages and connected users."""

from contextlib import ExitStack, closing
import hashlib
from pathlib import Path
import re
import subprocess
import time

from display_resource_fixture import defaults, put
from test_board import Server, post
from test_mail import listing as raw_mail, send as send_mail
from test_mail_resources import MailConnector, files as raw_mail_files
from test_members import PASSWORD, auth
from test_runtime import Client as Raw
from test_telnet import Client
from test_terminal_menu_layout import cell_count, resize


def _seed_service_vault(runtime, vault, source):
    source.write_bytes(b"local resource fixture\n")
    vaultctl = Path(runtime).with_name("vaultctl")
    for args in (
        ("init", vault),
        ("board-set", vault, "-", "all", "member"),
        ("board-set", vault, "UTILITY", "all", "member"),
        ("board-set", vault, "PRIVATE", "g7", "g7"),
        ("import-in", vault, "UTILITY", source, "Guide.txt", "Utility documentation"),
    ):
        subprocess.run([vaultctl, *args], check=True, capture_output=True)
    for i in range(9):
        subprocess.run(
            [vaultctl, "board-set", vault, f"DIR{i}", "all", "member"],
            check=True,
            capture_output=True,
        )
    subprocess.run(
        [vaultctl, "import-in", vault, "DIR8", source, "Last.txt", "Last directory guide"],
        check=True,
        capture_output=True,
    )
    for i in range(9):
        subprocess.run(
            [vaultctl, "import-in", vault, "UTILITY", source, f"Extra{i}.txt", "extra"],
            check=True,
            capture_output=True,
        )
    subprocess.run(
        [vaultctl, "import-in", vault, "PRIVATE", source, "Hidden-Extra.txt", "private"],
        check=True,
        capture_output=True,
    )


def _stage_owned_and_foreign_files(server, password, body, digest):
    owner = []
    for user, names in (
        ("reader", [f"owned-{i}.bin" for i in range(9)]),
        ("author", ["foreign.bin"]),
    ):
        with closing(MailConnector("127.0.0.1", server.port, user, password)) as client:
            for name in names:
                fid = client.begin(len(body), digest, name, "")
                client.write(fid, 0, body)
                client.finish(fid)
                if user == "reader":
                    owner.append(fid)
                else:
                    attachment = fid
    return owner, attachment


def _send_mail_with_attachment(author, reader, attachment, owner):
    author.send(b"MAIL SEND reader Subject @BOLD@ ${ITEM_ID}\r\n")
    author.expect(b"MAIL EDIT end with . or /CANCEL")
    author.send(f"/ATTACH {attachment}\r\n".encode())
    author.expect(f"MAIL ATTACHMENT {attachment}".encode())
    mail_text = "Body from author @BOLD@ ${ITEM_ID}\r\n" + "".join(
        f"Mail line {line}\r\n" for line in range(1, 19)
    )
    author.send(mail_text.encode() + b".\r\n")
    sent = author.line()
    assert sent.startswith(b"MAIL SENT "), sent
    mid = int(sent.split()[-1])
    send_mail(author, "author", "Owner-only mail", "Unrelated private body")
    assert any(row.startswith(f"MAIL ROW {mid} ".encode()) for row in raw_mail(reader))
    assert len(raw_mail_files(reader)) == len(owner)
    return mid


def _write_service_list_overrides(local):
    put(
        local,
        "common/en/lists/mail-row.txt",
        "Inbox ${ITEM_ID}: ${ROW_AUTHOR} -> ${ROW_RECIPIENT} ${ITEM_TITLE}\n",
    )
    put(local, "common/en/reader/mail-heading.txt", "Opened mail ${ITEM_ID}\n")
    put(
        local,
        "common/en/lists/attachment-row.txt",
        "Owned ${ITEM_ID} / ${ITEM_SIZE} ${ITEM_TITLE}\n",
    )
    put(local, "common/en/lists/attachments-footer.txt", "Next attachment cursor ${LIST_NEXT}\n")
    put(local, "common/en/lists/directory-row.txt", "Directory ${ITEM_TITLE}\n")
    put(
        local,
        "common/en/lists/file-row.txt",
        "Vault file ${ITEM_ID}: ${ITEM_TITLE} / ${ROW_DESCRIPTION}\n",
    )
    put(
        local,
        "ui/wani-bbs/en/lists/articles-heading.txt",
        "@IF HAS_LIST_PARENT@Pages for ${LIST_PARENT}@ELSE@Notebook index@ENDIF@\n",
    )
    put(
        local,
        "ui/wani-bbs/en/lists/article-row.txt",
        "@IF HAS_LIST_PARENT@Position ${ROW_NUMBER} / @ENDIF@Article ${ITEM_ID}: ${ITEM_TITLE}\n",
    )
    put(local, "ui/wani-bbs/en/reader/index-end.txt", "End of selection\n")
    put(
        local,
        "ui/wani-bbs/en/reader/article-heading.txt",
        "@IF IS_FLAT@Flat@ELSE@@IF IS_PAGES@Page@ELSE@Cover@ENDIF@@ENDIF@ ${ITEM_ID} ${ITEM_TITLE}\n",
    )
    put(local, "common/en/files/detail.txt", "Detail ${ITEM_ID}: ${ROW_DESCRIPTION}\n")
    put(local, "ui/rtbbs/en/lists/mail-row.txt", "RT mail ${ITEM_ID}: ${ITEM_TITLE}\n")
    put(local, "ui/rtbbs/en/reader/mail-heading.txt", "RT opened ${ITEM_ID}\n")
    put(local, "ui/rtbbs/en/reader/mail-attachment.txt", "Delivered ${ITEM_ID}: ${ITEM_TITLE}\n")
    put(local, "ui/rtbbs/en/lists/attachment-row.txt", "RT owned ${ITEM_ID}: ${ITEM_TITLE}\n")
    put(local, "ui/rtbbs/en/lists/file-row.txt", "RT file ${ITEM_ID}: ${ITEM_TITLE}\n")
    put(local, "ui/rtbbs/en/lists/directory-row.txt", "RT child ${ROW_NUMBER}: ${ITEM_TITLE}\n")


def _check_rtbbs_mail_paging(client, mail, mid, attachment, owner, main):
    inbox = client.cmd("MAIL", mail)
    assert (
        f"RT mail {mid}: Subject @BOLD@ ${{ITEM_ID}}".encode() in inbox
        and b"Owner-only mail" not in inbox
    ), inbox
    opened = client.cmd(f"READ {mid}", mail)
    assert (
        f"RT opened {mid}".encode() in opened
        and b"Body from author @BOLD@ ${ITEM_ID}" in opened
        and b"End mail" in opened
    ), opened
    assert f"Delivered {attachment}: foreign.bin".encode() in opened, opened
    files = client.cmd("FILES", mail)
    assert (
        len(re.findall(rb"(?m)^RT owned ", files)) == 8 and b"foreign.bin" not in files
    ), files
    cursor = re.search(rb"Next: MAIL FILES (\d+)", files)
    assert cursor and int(cursor[1]), files
    tail = client.cmd(b"FILES " + cursor[1], mail)
    assert (
        f"RT owned {owner[-1]}: owned-8.bin".encode() in tail
        and b"Next: MAIL FILES 0" in tail
    ), tail
    client.cmd("0", main)
    resize(client, 80, 12)
    client.cmd("PAGER ON", main)
    first_page = client.cmd(f"MAIL READ {mid}", b"[Enter/Q/OFF]> ")
    assert (
        f"RT opened {mid}".encode() in first_page and b"Mail line 18" not in first_page
    ), first_page
    remaining = client.cmd("OFF", mail)
    assert b"Mail line 18" in remaining and b"End mail" in remaining, remaining
    client.cmd("0", main)
    client.cmd("PAGER OFF", main)
    resize(client, 80, 24)


def _check_rtbbs_vault_search(client, vault_menu, source):
    prompt = client.cmd("VAULT", vault_menu)
    assert (
        b"Vault (L list/U upload/D download/" in prompt
        and b"B batch/N date/I info/" in prompt
    ), prompt
    first = client.cmd("FILESEARCH Extra", vault_menu)
    assert first.count(b"RT file ") == 8 and b"Vault search: Extra" in first, first
    second = client.cmd("+", vault_menu)
    assert (
        b"Vault search: Extra" in second
        and b"Extra8.txt" in second
        and b"Hidden-Extra.txt" not in first + second
    ), second
    detail = client.cmd("FILE 1", vault_menu)
    assert (
        b"Utility documentation" in detail
        and hashlib.sha256(source.read_bytes()).hexdigest().encode() in detail
    ), detail
    # Opening a detail must not replace the search or consume its next page.
    again = client.cmd("FILESEARCH Extra", vault_menu)
    assert again.count(b"RT file ") == 8, again
    assert b"Utility documentation" in client.cmd("FILE 1", vault_menu)
    resumed = client.cmd("+", vault_menu)
    assert (
        b"Vault search: Extra" in resumed
        and b"Extra8.txt" in resumed
        and b"Hidden-Extra.txt" not in resumed
        and resumed.count(b"RT file ") == second.count(b"RT file ")
    ), resumed
    dirs = client.cmd("DIR", vault_menu)
    selection = re.search(rb"(?m)^RT child (\d+): UTILITY", dirs)
    assert selection and b"PRIVATE" not in dirs, dirs
    client.cmd(selection[1], vault_menu)
    scope = client.cmd("L", vault_menu)
    assert (
        b"Category: UTILITY" in scope
        and b"Guide.txt" in scope
        and b"Last.txt" not in scope
    ), scope


def _check_mmm_inbox_files(client, mail, mid, owner, body, main):
    inbox = client.cmd("mail", mail)
    assert (
        f"Inbox {mid}: author -> reader Subject @BOLD@ ${{ITEM_ID}}".encode() in inbox
    ), inbox
    assert b"Owner-only mail" not in inbox and b"\x1b" not in inbox, inbox
    opened = client.cmd(f"read {mid}", mail)
    assert f"Opened mail {mid}".encode() in opened and b"Body from author" in opened, (
        opened
    )
    files = client.cmd("files", mail)
    assert (
        len(re.findall(rb"(?m)^Owned ", files)) == 8 and b"foreign.bin" not in files
    ), files
    cursor = re.search(rb"Next attachment cursor (\d+)", files)
    assert cursor, files
    last = client.cmd(b"files " + cursor[1], mail)
    assert f"Owned {owner[-1]} / {len(body)} owned-8.bin".encode() in last, last
    assert b"foreign.bin" not in last and b"Next attachment cursor" not in last, last
    client.cmd(".", main)


def _check_mmm_filer(client, filer):
    client.cmd("filer", filer)
    dirs = client.cmd("dirs", filer)
    assert len(re.findall(rb"(?m)^Directory ", dirs)) == 10, dirs
    assert b"Directory UTILITY" in dirs and b"PRIVATE" not in dirs, dirs
    client.cmd("cd UTILITY", filer)
    listing = client.cmd("list", filer)
    assert b"Vault file 1: Guide.txt / Utility documentation" in listing, listing
    assert b"Detail 1: Utility documentation" in client.cmd("info 1", filer)


def _check_wani_notebook_pages(client, article):
    client.cmd("b General", b"/board/1> ")
    index = client.cmd("l", b"/board/1 index> ")
    assert (
        b"Notebook index" in index
        and f"Article {article}: Cover fixture".encode() in index
    ), index
    cover = client.cmd(str(article), b"/board/1 read> ")
    assert (
        f"Cover {article} Cover fixture".encode() in cover
        and b"Body from cover" in cover
    ), cover
    pages = client.cmd(".", b"/board/1 pages> ")
    assert (
        f"Pages for {article}".encode() in pages
        and b"Position 1 / Article 2: Nested page" in pages
    ), pages
    assert b"End of selection" in client.cmd("more", b"/board/1 pages> ")
    page = client.cmd("1", b"/board/1 read> ")
    assert b"Page 2 Nested page" in page and b"Body from page" in page, page


def _check_wwiv_directory_paging(client):
    pds = b"(0)-(/): "
    client.cmd("T", pds)
    dirs = client.cmd("*", pds)
    assert b"WWIV | PDS directories" in dirs and b"PRIVATE" not in dirs, dirs
    assert b"MORE  Next directories" in dirs, dirs
    more = client.cmd("MORE", pds)
    number = re.search(rb"(?m)^ *(\d+) : DIR8", more)
    assert number and int(number[1]) > 8 and b"PRIVATE" not in more, more
    selected = b"(" + number[1] + b")-(DIR8): "
    client.cmd(number[1], selected)
    listing = client.cmd("L", selected)
    assert (
        b"WWIV | PDS files" in listing
        and b"Last.txt" in listing
        and b"Last directory guide" in listing
    ), listing


def check_service_lists(runtime, root):
    vault = root / "vault"
    source = root / "payload"
    _seed_service_vault(runtime, vault, source)
    password = "services-only-8732"
    body = b"attachment data"
    digest = hashlib.sha256(body).hexdigest()
    board, members = root / "board", root / "members"
    with (
        closing(Server(runtime, board, members=members)) as server,
        closing(Raw(server.port)) as author,
        closing(Raw(server.port)) as reader,
    ):
        auth(author, "author", create=True, password=password)
        auth(reader, "reader", create=True, password=password)
        article = post(author, "Cover fixture", "Body from cover")
        post(author, "Nested page", "Body from page", article)
        owner, attachment = _stage_owned_and_foreign_files(server, password, body, digest)
        mid = _send_mail_with_attachment(author, reader, attachment, owner)

    local = root / "local"
    _write_service_list_overrides(local)
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "FIXED",
    ]
    for profile, gate, main in (
        ("rtbbs", b"] > ", b"] > "),
        ("mmm", b"LOGIN>> ", b"MAIN>> "),
        ("wani-bbs", b"Login> ", b"/> "),
        ("wwiv", b"WWIV Login: ", b"[1][General]: "),
    ):
        with (
            closing(
                Server(
                    runtime,
                    board,
                    members=members,
                    vault=vault,
                    telnet=True,
                    menu=True,
                    language="en",
                    options=[*options, "--ui-default", profile, "--ui-allow", profile],
                )
            ) as server,
            closing(Client(server.port)) as client,
        ):
            client.until(gate)
            client.cmd("LOGIN reader", b"> " if profile == "rtbbs" else b"Password> ")
            client.cmd(password, main)
            if profile == "rtbbs":
                mail = b"Mail (L list/N date/T newest/E send/R reply/K delete/number/+/0 exit)> "
                vault_menu = b"DIR/CD/number select/+/0 parent] > "
                _check_rtbbs_mail_paging(client, mail, mid, attachment, owner, main)
                _check_rtbbs_vault_search(client, vault_menu, source)
            elif profile == "mmm":
                mail, filer = b"MAIL>> ", b"FILER>> "
                _check_mmm_inbox_files(client, mail, mid, owner, body, main)
                _check_mmm_filer(client, filer)
            elif profile == "wani-bbs":
                _check_wani_notebook_pages(client, article)
            else:
                _check_wwiv_directory_paging(client)


def _write_receipt_helper(root, helper):
    put(
        root,
        helper.name,
        r"""#!/bin/sh
case "$1" in
receive-resume)
    case "$4" in
        *'|missing') reason=NO_PENDING ;;
        *'|mismatch') reason=MISMATCH ;;
        *'|receiver') reason=RECEIVER ;;
        *'|timeout') reason=TIMEOUT ;;
        *) exit 2 ;;
    esac
    printf 'DONE FAIL %s\n' "$reason" >&3 ;;
receive)
    case "$4" in
        unknown) printf 'DONE RECOVER fixture\n' >&3 ;;
        failed) printf 'DONE FAIL\n' >&3 ;;
        *) printf 'FIXTURE-WIRE-DRAINED\r\n'
           printf 'PROGRESS 2147483648 4294967296\nDONE OK 41 4294967296\n' >&3 ;;
    esac ;;
x-receive-in) printf 'DONE OK 42 4294967296\n' >&3 ;;
x-send) printf 'DONE FAIL\n' >&3 ;;
receive-pfile) printf 'PFILE 610d0a\nDONE OK 0 3\n' >&3 ;;
receive-pfile-bin) printf 'PFILE 1b5b324a00ff\nDONE OK 0 6\n' >&3 ;;
send-pfile-bin)
    printf 'NEXT\n' >&3
    read -r data <&3 && test "$data" = 'DATA 1b5b324a00ff' || exit 1
    printf 'NEXT\n' >&3
    read -r end <&3 && test "$end" = END || exit 1
    printf 'DONE OK 0 6\n' >&3 ;;
*) printf 'DONE FAIL\n' >&3 ;;
esac
""",
    )
    helper.chmod(0o700)


def _write_transfer_overrides(local):
    resources = {
        "transfer-progress": "@CLEAR@Publish ${TRANSFER_BYTES}/${TRANSFER_TOTAL_BYTES} at ${TRANSFER_PERCENT}%\n",
        "transfer-received": "@CLEAR@Published ${TRANSFER_NUMBER} bytes=${TRANSFER_BYTES}\n",
        "transfer-resume-no-pending": "Resume fixture missing\n",
        "transfer-resume-mismatch": "Resume fixture mismatch\n",
        "transfer-resume-receiver": "Resume fixture receiver\n",
        "transfer-timeout": "Resume fixture timeout\n",
        "transfer-recovery": "Publication uncertain fixture\n",
        "transfer-failed": "Unconfirmed fixture\n",
        "transfer-protocol-ok": "${TRANSFER_PROTOCOL} receipt ${TRANSFER_NUMBER} / ${TRANSFER_BYTES}\n",
        "transfer-protocol-failed": "${TRANSFER_PROTOCOL} unconfirmed\n",
        "transfer-batch-error": "Local batch guidance\n",
        "transfer-personal-received": "Personal fixture received\n",
    }
    for name, template in resources.items():
        put(local, f"ui/rtbbs/en/notices/{name}.txt", template)
    put(
        local,
        "ui/mmm/en/notices/transfer-personal-received.txt",
        resources["transfer-personal-received"],
    )


def _check_zmodem_receipts(client):
    client.cmd("ZUPLOAD complete", b"1 GiB.\r\n")
    screen = client.until()
    assert (
        b"FIXTURE-WIRE-DRAINED\r\nPublish 2147483648/4294967296 at 50%\r\n"
        b"Published 41 bytes=4294967296\r\n"
    ) in screen, screen
    assert b"\x1b[2J" not in screen, screen
    for result in ("missing", "mismatch", "receiver", "timeout"):
        client.cmd(f"ZRESUME -|{result}", b"1 GiB.\r\n")
        screen = client.until()
        assert f"Resume fixture {result}\r\n".encode() in screen, screen
    for reason, expected in (
        ("unknown", b"Publication uncertain fixture"),
        ("failed", b"Unconfirmed fixture"),
    ):
        client.cmd(f"ZUPLOAD {reason}", b"1 GiB.\r\n")
        assert expected in client.until()


def _check_xmodem_and_raw_batch(client):
    client.cmd("PROTOCOL XMODEM")
    client.cmd("UPLOAD -|fixture.bin|1|receipt", b"selected protocol.\r\n")
    assert b"XMODEM receipt 42 / 4294967296\r\n" in client.until()
    client.cmd("DOWNLOAD 1", b"selected protocol.\r\n")
    assert b"XMODEM unconfirmed\r\n" in client.until()
    assert b"Local batch guidance" in client.cmd("BATCH invalid")
    client.cmd("RAW", b"RAW\r\n")
    legacy = client.cmd("BATCH invalid", b"Maximum 16 files.\r\n")
    assert b"Local batch guidance" not in legacy, legacy


def _check_mmm_personal_transfers(client, main):
    client.cmd("pfile -b", b"10240 bytes).\r\n")
    assert b"Personal fixture received\r\n" in client.until(main)
    assert b"a\r\n" in client.cmd("pfile -t", main)
    assert b"Receive with -bin" in client.cmd("pfile -get", main)
    assert b"Binary file." in client.cmd("pfile -bin", main)
    for option in ("-t", "-e"):
        out = client.cmd("pfile " + option, main)
        assert b"Binary file." in out and b"\x1b[2J" not in out
    assert b"Personal file sent." in client.cmd("pfile -get", main)
    client.cmd("pfile -d confirm", main)
    assert b"Receive with -bin" in client.cmd("pfile -get", main)


def check_transfer_notices(runtime, root):
    notes, members, vault = (root / name for name in ("notes", "members", "vault"))
    vaultctl = Path(runtime).with_name("vaultctl")
    subprocess.run([vaultctl, "init", vault], check=True, capture_output=True)
    password = "display-transfer-test-5527"
    with (
        closing(Server(runtime, notes, members=members)) as server,
        closing(Raw(server.port)) as client,
    ):
        auth(client, "notices", create=True, password=password)

    # Exercise the actual runtime control and Telnet boundaries with synthetic receipts.
    # Byte-for-byte file transfers and real resume state are tested by test-zmodem.
    helper = root / "helper"
    _write_receipt_helper(root, helper)

    local = root / "local"
    _write_transfer_overrides(local)
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local), "--display-ansi"]
    with (
        closing(
            Server(
                runtime,
                notes,
                members=members,
                vault=vault,
                zhelper=helper,
                telnet=True,
                menu=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        server.expected_errors = [
            "ZMODEM failure: " + reason
            for reason in ("NO_PENDING", "MISMATCH", "RECEIVER", "TIMEOUT")
        ]
        server.expected_errors.append("ZMODEM recovery: fixture")
        client.until()
        client.cmd("LOGIN notices", b"> ")
        client.cmd(password)
        _check_zmodem_receipts(client)
        _check_xmodem_and_raw_batch(client)

    with (
        closing(
            Server(
                runtime,
                notes,
                members=members,
                vault=vault,
                zhelper=helper,
                telnet=True,
                menu=True,
                language="en",
                options=[
                    *options,
                    "--ui-policy",
                    "FIXED",
                    "--ui-default",
                    "mmm",
                    "--ui-allow",
                    "mmm",
                ],
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until(b"LOGIN>> ")
        client.cmd("LOGIN notices", b"Password> ")
        main = b"MAIN>> "
        client.cmd(password, main)
        _check_mmm_personal_transfers(client, main)


def check_incoming_telegram(runtime, root):
    from test_erika_k_ui import CALL, login, peer_id

    board, members, local = (root / name for name in ("board", "members", "local"))
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("alice", "bob"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True)
    put(
        local,
        "ui/erika-k/en/notices/incoming-telegram.txt",
        "Delivery #${PEER_CONNECTION:02} from ${PEER_NAME}: ${TELEGRAM_TEXT}@BELL@\n",
    )
    options = [
        "--ui-policy",
        "FIXED",
        "--ui-default",
        "erika-k",
        "--ui-allow",
        "erika-k",
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
    ]
    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as alice,
        closing(Client(server.port)) as bob,
    ):
        login(alice, "alice")
        login(bob, "bob")
        dest = peer_id(alice.cmd("4", CALL), "bob")
        source = int(peer_id(bob.cmd("4", CALL), "alice"))
        payload = b"@BELL@ ${PEER_NAME}"
        for setting, bell in (("A", b""), ("B", b"\a")):
            bob.cmd(setting, CALL)
            alice.cmd(dest, b"Telegram> ")
            assert b"Telegram delivered" in alice.cmd(payload, CALL)
            expected = f"Delivery #{source:02} from alice: ".encode() + payload + bell + b"\r\n"
            received = bob.until(expected)
            assert received.count(b"\a") == len(bell), received
            bob.until(CALL)
            if not bell:
                time.sleep(0.5)


def _write_peer_overrides(local):
    put(local, "ui/rtbbs/en/lists/online-row.txt", "Online ${PEER_LOGIN}: ${PEER_MEMO}\n")
    put(local, "ui/rtbbs/en/lists/online-end.txt", "Online roster finished\n")
    put(local, "ui/rtbbs/en/menus/chat.txt", "Local chat entry\n")
    put(local, "ui/rtbbs/en/menus/chat-prompt.txt", "Local chat> ")
    put(local, "ui/rtbbs/en/notices/runtime-version.txt", "RT version ${ITEM_TITLE}\n")
    put(local, "ui/rtbbs/en/chat/wire-out.txt", "Sent to ${PEER_LOGIN}: ${TELEGRAM_TEXT}\n")
    put(local, "ui/rtbbs/en/chat/private-reception.txt", "Receive fixture ${TELEGRAM_TEXT}\n")
    put(local, "ui/rtbbs/en/chat/settings-end.txt", "Preferences end fixture\n")
    put(local, "ui/rtbbs/en/notices/chat-exit.txt", "Local chat exit\n")
    put(local, "ui/big-model/en/menus/telegram-destination.txt", "Task recipient> ")
    put(local, "ui/big-model/en/menus/telegram-text.txt", "Local telegram> ")
    put(local, "ui/big-model/en/notices/telegram-length.txt", "Telegram exceeds limit fixture\n")
    menus = "ui/rtbbs/en/menus"
    put(local, f"{menus}/private-talk-select.txt", "Local target> ")
    put(local, f"{menus}/private-talk-prompt.txt", "Local private #${TALK_TARGET}> ")
    put(local, "ui/rtbbs/en/notices/private-talk-open.txt", "Local conversation #${TALK_TARGET}\n")
    put(local, "ui/rtbbs/en/notices/private-talk-return.txt", "Local return\n")
    put(local, "ui/net-cock/en/menus/chat.txt", "Local NET-COCK chat\n")
    put(local, "ui/erika-k/en/menus/chat.txt", "Local chat room 0\n")
    put(local, "common/en/chat/speech.txt", "Spoke ${PEER_NAME}: ${TELEGRAM_TEXT}\n")
    put(local, "common/en/lists/online-row.txt", "Shared online ${PEER_LOGIN}\n")
    put(
        local,
        "ui/big-model/en/lists/peer-row.txt",
        "@IF PEER_ACCEPTS_TELEGRAM@Task ${PEER_NUMBER}@ELSE@Closed@ENDIF@ ${PEER_LOGIN}\n",
    )
    for profile in ("vs", "net-cock"):
        put(
            local,
            f"ui/{profile}/en/lists/peer-row.txt",
            "Station ${PEER_CONNECTION} ${PEER_LOGIN}@IF PEER_ACCEPTS_TELEGRAM@@ELSE@ refused@ENDIF@\n",
        )
    put(
        local,
        "ui/erika-k/en/lists/peer-row.txt",
        "Line ${PEER_CONNECTION} ${PEER_LOGIN} ${PEER_MEMO}\n",
    )
    put(local, "ui/erika-k/en/menus/telegram.txt", "Local telegram menu\n")
    put(local, "ui/erika-k/en/menus/chat-room.txt", "Local room picker\n")
    put(local, "ui/erika-k/en/menus/chat-room-prompt.txt", "Local room> ")
    put(local, "ui/ktbbs/en/menus/telegram-recipient.txt", "Local connection number> ")


def _check_online_menu_and_raw(viewer, ready, receiver, memo, extras):
    assert b"RT version Liner notes " in viewer.cmd("V")
    online = viewer.cmd("ONLINE")
    assert f"Online {receiver}: ".encode() + memo in online and b"\x1b" not in online, online
    assert (
        online.count(b"Online peer") == len(extras) and b"Online roster finished" in online
    ), online
    raw = ready.cmd("ONLINE", b"CHAT END\r\n")
    assert b"CHAT WHO " in raw and memo in raw and b"Online roster finished" not in raw, raw


def _check_chat_and_private_talk(viewer, ready, peers, receiver):
    entry = viewer.cmd("CHAT", b"Local chat> ")
    assert b"Local chat entry" in entry, entry
    status = viewer.cmd("/TALK ON", b"Local chat> ")
    assert b"Receive fixture ON" in status and b"Preferences end fixture" in status, status
    assert b"Online roster finished" not in status, status
    left = viewer.cmd("//")
    assert b"Local chat exit" in left, left
    viewer.cmd("TALK", b"Local target> ")
    number = peers[receiver]
    prompt = b"Local private #" + number + b"> "
    talk = viewer.cmd(number, prompt)
    assert b"Local conversation #" + number in talk, talk
    private = b"private display @BOLD@ ${USER_NAME}"
    assert b"Sent to " + receiver.encode() + b": " + private in viewer.cmd(private, prompt)
    ready.until(b"CHAT PRIVATE FROM ")
    assert private in ready.until(b"\r\n")
    assert b"Local return" in viewer.cmd("//")


def _check_mmm_chat_columns(ui, viewer, receiver):
    ui("mmm", b"MAIN>> ")
    assert b"Shared online " + receiver.encode() in viewer.cmd("LN ONLINE", b"MAIN>> ")
    for width in (80, 40):
        resize(viewer, width, 24)
        entry = viewer.cmd("chat", b"CHAT>> ")
        commands = entry.splitlines()
        paired = any(b"/who" in line and b"/wire ID TEXT" in line for line in commands)
        assert paired == (width == 80) and b"/wire ID TEXT" in entry, entry
        assert all(cell_count(line.decode("utf-8")) <= width for line in commands), entry
        if width == 80:
            time.sleep(0.55)  # TALK and room speech share the sender interval.
            payload = b"@BOLD@ ${PEER_NAME}"
            said = viewer.cmd(payload, b"CHAT>> ")
            assert b"Spoke viewer: " + payload in said, said
        viewer.cmd("/leave", b"MAIN>> ")
    resize(viewer, 80, 24)


def _check_big_model_telegram(ui, viewer, receiver, extras, ready):
    ui("big-model", b"BIG> ")
    choices = viewer.cmd("T", b"Task recipient> ")
    assert b"Closed refusing" in choices and b"Task 1 " + receiver.encode() in choices, choices
    assert choices.count(b"Task ") == len(extras) + 2, choices  # Eight rows and the prompt.
    viewer.cmd("1", b"Local telegram> ")
    assert b"Telegram exceeds limit fixture" in viewer.cmd("X" * 22, b"Local telegram> ")
    # The same connection keeps its chat send interval across UI switches.
    time.sleep(0.55)
    viewer.cmd("roster delivery", b"BIG> ")
    ready.until(b"CHAT PRIVATE FROM ")
    assert b"roster delivery" in ready.until(b"\r\n")


def _check_refusing_peer_rows(ui, viewer, receiver):
    ui("vs", b"VS> ")
    vs = viewer.cmd("/W", b"VS> ")
    assert re.search(rb"Station \d+ refusing refused\r\n", vs) and b"Station " in vs, vs
    assert b" viewer" not in vs, vs
    ui("net-cock", b"Menu> ")
    entry = viewer.cmd("CHAT", b"Chat> ")
    assert b"Local NET-COCK chat" in entry, entry
    net = viewer.cmd(".L", b"Chat> ")
    assert re.search(rb"Station \d+ refusing refused\r\n", net), net
    assert receiver.encode() in net and b" viewer" not in net, net
    viewer.cmd(".Q", b"Menu> ")


def _check_erika_stale_target(ui, viewer, memo, receiver, ready):
    ui("erika-k", b"MAIN> ")
    call = viewer.cmd("4", b"CALL> ")
    assert b"Local telegram menu" in call and memo in call, call
    assert re.search(rb"Line \d+ viewer ", call), call
    pick = viewer.cmd("X", b"Local room> ")
    assert b"Local room picker" in pick, pick
    entry = viewer.cmd("0", b"CHAT #0> ")
    assert b"Local chat room 0" in entry, entry
    roster = viewer.cmd("..", b"CALL> ")
    target = re.search(rb"Line (\d+) " + receiver.encode(), roster)
    assert target, roster
    viewer.cmd(target[1], b"Telegram> ")
    ready.close()
    stale = viewer.cmd("stale target", b"CALL> ")
    assert b"Telegram not delivered" in stale, stale


def check_connection_lists(runtime, root):
    board, members = root / "board", root / "members"
    password = "presence-test-only-8421"
    receiver = "longconnectionname01"
    extras = [f"peer{i}" for i in range(7)]
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("viewer", "refusing", receiver, *extras):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True, password=password)

    local = root / "local"
    _write_peer_overrides(local)
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--display-ansi",
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        "rtbbs,mmm,ktbbs,big-model,vs,net-cock,erika-k",
    ]
    with ExitStack() as stack:
        server = stack.enter_context(
            closing(
                Server(
                    runtime,
                    board,
                    members=members,
                    telnet=True,
                    menu=True,
                    language="en",
                    options=options,
                )
            )
        )
        peers = {}

        def peer(name):
            client = stack.enter_context(closing(Client(server.port)))
            hello = client.until()
            peers[name] = re.search(rb"RTBBS-PROBE (\d+)", hello)[1]
            client.cmd("RAW", b"RAW\r\n")
            client.cmd("LOGIN " + name, b"PASSWORD\r\n")
            client.cmd(password, f"LOGGED IN {name}\r\n".encode())
            return client

        refusing = peer("refusing")
        refusing.cmd("CHAT", b"CHAT OPEN\r\n")
        status = refusing.cmd("/TALK OFF", b"CHAT END\r\n")
        assert b"CHAT RECEIVE OFF" in status and b"Online roster finished" not in status, status
        refusing.cmd("//", b"CHAT CLOSED\r\n")
        ready = peer(receiver)
        memo = b"Memo @BOLD@ ${PEER_LOGIN}"
        ready.cmd(b"MEMO " + memo, b"MEMO SAVED\r\n")
        for name in extras:
            peer(name)
        viewer = stack.enter_context(closing(Client(server.port)))
        viewer.until()
        viewer.cmd("LOGIN viewer", b"> ")
        viewer.cmd(password)
        _check_online_menu_and_raw(viewer, ready, receiver, memo, extras)
        _check_chat_and_private_talk(viewer, ready, peers, receiver)

        def ui(profile, prompt):
            viewer.cmd("UI " + profile, b"UI preference saved.")
            viewer.until(prompt)

        ui("ktbbs", b"MAIN> ")
        viewer.cmd("T", b"Local connection number> ")
        viewer.cmd("0", b"MAIN> ")
        _check_mmm_chat_columns(ui, viewer, receiver)
        _check_big_model_telegram(ui, viewer, receiver, extras, ready)

        _check_refusing_peer_rows(ui, viewer, receiver)
        _check_erika_stale_target(ui, viewer, memo, receiver, ready)


def check_call_and_vault_notices(runtime, root):
    board, members, local, vault = (root / key for key in ("board", "members", "local", "vault"))
    put(root, "admins", "1\n")
    put(root, "payload", "Test payload\n")
    put(local, "ui/mash/en/messages.txt", "GUIDE_SYSOP_CALL_DEFAULT=Help at the desk\n")
    put(
        local,
        "common/en/messages.txt",
        "GUIDE_FILE_REMOVED=Removed file #${ITEM_ID}\n"
        "GUIDE_FILE_BOARD_SETTINGS=Library ${VAULT_BOARD_PATH} [${VAULT_BOARD_READ}]\n"
        "GUIDE_FILE_BOARD_OPTIONS=Order ${VAULT_BOARD_ORDER}, keep ${VAULT_BOARD_KEEP}\n",
    )
    vaultctl = Path(runtime).with_name("vaultctl")
    for args in (
        ("init", vault),
        ("board-set", vault, "-", "all", "member"),
        ("import", vault, root / "payload", "sample.txt", "fixture"),
    ):
        subprocess.run([vaultctl, *args], check=True, capture_output=True)
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("operator", "caller"):
            with closing(Raw(server.port)) as member:
                auth(member, name, create=True)
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        "rtbbs,mash,ktbbs,erika-k",
    ]
    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                admins=root / "admins",
                vault=vault,
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as operator,
        closing(Client(server.port)) as caller,
    ):
        for client, name in ((operator, "operator"), (caller, "caller")):
            client.until()
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(PASSWORD)
        operator.cmd("FILEBOARDOPTIONS -|BOARD 7 13")
        caller.cmd("UI mash", b"UI preference saved.")
        caller.until(b"MAIN>> ")
        assert b"SYSOP notified" in caller.cmd("$", b"MAIN>> ")
        operator.until(b"Help at the desk")
        operator.cmd("UI ktbbs", b"UI preference saved.")
        operator.until(b"MAIN> ")
        operator.cmd("F", b"File board (? list / 0 back) > ")
        operator.cmd("", b"FILE> ")
        report = operator.cmd("H", b"FILE> ")
        assert b"Library - [all]" in report and b"Order 7, keep 13" in report, report
        caller.cmd("UI erika-k", b"UI preference saved.")
        caller.until(b"MAIN> ")
        caller.cmd("FKILL 1", b"[Y/N]> ")
        refused = caller.cmd("Y", b"FILE> ")
        assert b"Removed file" not in refused, refused
        assert b"sample.txt" in operator.cmd("L", b"FILE> ")
        operator.cmd("0", b"MAIN> ")
        operator.cmd("UI erika-k", b"UI preference saved.")
        operator.until(b"MAIN> ")
        operator.cmd("FKILL 1", b"[Y/N]> ")
        receipt = operator.cmd("Y", b"FILE> ")
        assert b"Removed file #1" in receipt, receipt
        assert b"sample.txt" not in operator.cmd("FX", b"FILE> ")
    print("PASS: customized SYSOP call, vault settings and authorized delete receipt")
