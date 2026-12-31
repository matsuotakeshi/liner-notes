"""Installed help, conference, mail, runtime and Door guides."""

from contextlib import ExitStack, closing
import hashlib
import os
from pathlib import Path
import re
import shutil

from display_resource_fixture import defaults, put, validate
from test_board import Server
from test_mail_resources import MailConnector
from test_members import PASSWORD, auth
from test_runtime import Client as Raw
from test_telnet import Client


def _write_rtbbs_notice_overrides(local, lang):
    directory = f"ui/rtbbs/{lang}"
    put(local, directory + "/menus/login-admin.txt", f"Operator commands {lang}\n")
    put(
        local,
        directory + "/messages.txt",
        f"GUIDE_RT_HELP_CLOSED=Closed {lang}\n"
        f"GUIDE_RT_SIGOP_HELP_LINK=Delegated help {lang}\n"
        f"GUIDE_RT_SYSOP_MAIL_NO_DRAFT=Cannot save {lang}\n"
        f"GUIDE_RT_LOGIN_UNREAD=Boards ${{UNREAD_BOARDS}} articles ${{NOTICE_COUNT}} {lang}\n"
        f"GUIDE_RT_MAIL_NOTICE=Mailbox ${{NOTICE_COUNT}} {lang}\n"
        f"GUIDE_RT_SYSOP_MAIL_EDIT=Writing {lang}\n"
        f"GUIDE_RT_SYSOP_MAIL_SENT=Sent {lang}\n"
        f"GUIDE_RT_SYSOP_MAIL_RATE=Please wait {lang}\n",
    )
    put(local, directory + "/menus/editor-body-prompt.txt", "Body fixture> ")
    put(local, directory + "/menus/article-more.txt", "Continue fixture> ")
    put(local, directory + "/help/read.txt", "Read fixture\n" * 24)


def _check_login_and_delegated_help(client, name, lang):
    marker = f"Operator commands {lang}".encode()
    assert marker not in client.until()
    client.cmd("LOGIN " + name, b"> ")
    login = client.cmd(PASSWORD)
    assert name.encode() in login and ((marker in login) == (name == "operator")), (
        login
    )
    assert f"Boards 0 articles 0 {lang}".encode() in login, login
    assert f"Mailbox 0 {lang}".encode() in login, login
    client.cmd("PAGER OFF")
    help_index = client.cmd("HELP")
    assert (f"Delegated help {lang}".encode() in help_index) == (
        name in ("operator", "delegate")
    ), help_index


def _check_reader_help_and_sysop_mail(client, lang):
    client.cmd("PAGER SIZE 80 7")
    client.cmd("PAGER ON")
    for cancel in ("Q", "/CANCEL"):
        client.cmd("HELP READ", b"Continue fixture> ")
        reply = client.cmd(cancel)
        assert f"Closed {lang}".encode() in reply, (lang, cancel, reply)
    reply = client.cmd("SYSOPMAIL notice", b"Body fixture> ")
    assert f"Writing {lang}".encode() in reply, reply
    reply = client.cmd("/SAVE", b"Body fixture> ")
    assert f"Cannot save {lang}".encode() in reply
    client.cmd("test body", b"Body fixture> ")
    client.cmd(".", f"Sent {lang}".encode())
    client.until()
    reply = client.cmd("SYSOPMAIL second")
    assert f"Please wait {lang}".encode() in reply, reply


def check_rtbbs_three_notices(runtime, root):
    local, admins = root / "local", root / "admins"
    put(root, "admins", "1\n")
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local)]
    for lang in ("ja", "en"):
        # Saved member preferences take precedence over the station default.
        board, members = root / ("board-" + lang), root / ("members-" + lang)
        with closing(Server(runtime, board, members=members, language=lang)) as server:
            for name in ("operator", "reader", "delegate"):
                with closing(Raw(server.port)) as member:
                    auth(member, name, create=True)
        with (
            closing(Server(runtime, board, members=members, admins=admins)) as seed,
            closing(Raw(seed.port)) as admin,
        ):
            auth(admin, "operator")
            admin.send(b"SIGOP 1 3\n")
            admin.expect(b"SIGOP SET 1 3")
        _write_rtbbs_notice_overrides(local, lang)
        with closing(
            Server(
                runtime,
                board,
                members=members,
                admins=admins,
                menu=True,
                telnet=True,
                language=lang,
                options=options,
            )
        ) as server:
            for name in ("operator", "reader", "delegate"):
                with closing(Client(server.port)) as client:
                    _check_login_and_delegated_help(client, name, lang)
                    if name != "reader":
                        continue
                    _check_reader_help_and_sysop_mail(client, lang)
    print(
        "PASS: RTBBS administrator login, HELP dismissal and SYSOPMAIL draft refusal in both languages"
    )


def check_installed_help_and_selector(runtime, root):
    exe = root / "bin" / Path(runtime).name
    exe.parent.mkdir()
    shutil.copy2(runtime, exe)
    stock = root / "share/liner-notes/display"
    shutil.copytree(defaults, stock)
    board, members = root / "board", root / "members"
    with closing(Server(runtime, board, members=members)) as seed:
        for lang in ("ja", "en"):
            with closing(Raw(seed.port)) as raw:
                auth(raw, "reader" + lang, create=True)
    options = ["--ui-policy", "MEMBERS", "--ui-allow", "rtbbs,mmm"]
    # Exercise a stock installation without the optional legacy help directory.
    previous = Path.cwd()
    try:
        os.chdir(root)
        for lang in ("ja", "en"):
            rt = f"ui/rtbbs/{lang}/"
            put(stock, rt + "help/read.txt", f"Installed {lang} reading guide\n")
            put(stock, rt + "help/unknown.txt", f"Installed {lang} topic index hint\n")
            put(stock, rt + "prompts/editor-next-line.txt", "Line ${ROW_NUMBER}: ")
            put(stock, rt + "menus/editor-body-prompt.txt", "Text> ")
            put(stock, f"ui/mmm/{lang}/panels/selector-key.txt", "(${ROW_NUMBER})")
            with (
                closing(
                    Server(
                        str(exe),
                        board,
                        members=members,
                        menu=True,
                        telnet=True,
                        language=lang,
                        options=options,
                    )
                ) as server,
                closing(Client(server.port)) as client,
            ):
                client.until()
                assert f"Installed {lang} reading guide".encode() in client.cmd("HELP READ")
                assert f"Installed {lang} topic index hint".encode() in client.cmd("HELP invalid")
                client.cmd("LOGIN reader" + lang, b"> ")
                client.cmd(PASSWORD)
                client.cmd("POST sample", b"Text> ")
                result = client.cmd("/M", b"Text> ")
                if b"Line 1: " not in result:
                    result = client.cmd("/M", b"Text> ")
                assert b"Line 1: Text> " in result, result
                assert b"Line 2: Text> " in client.cmd("first line", b"Text> ")
                client.cmd("/CANCEL")
                client.cmd("0")  # Return from the board to the RTBBS main menu.
                saved = "UIの希望設定を保存しました。" if lang == "ja" else "UI preference saved."
                client.cmd("UI mmm", saved.encode())
                client.until(b"MAIN>> ")
                choices = client.cmd("UI", b"MAIN>> ")
                assert re.search(rb"\| +\(1\) +rtbbs +\|", choices), choices
                assert re.search(rb"\| +\(2\) +mmm +\|", choices), choices
                client.cmd("UI 1", b"] > ")
        (stock / "ui/rtbbs/en/help/read.txt").unlink()
        with (
            closing(
                Server(str(exe), board, members=members, menu=True, language="en", telnet=True)
            ) as server,
            closing(Client(server.port)) as client,
        ):
            client.until()
            reply = client.cmd("HELP READ")
            assert (
                b"menu file unavailable" in reply and b"RTBBS-style boards and reading" not in reply
            ), reply
    finally:
        os.chdir(previous)


def check_runtime_guides(runtime, root):
    local = root / "local"
    put(local, "common/en/notices/idle-closed.txt", "Local idle limit reached.\n")
    put(local, "common/en/messages.txt", "GUIDE_UI_DENIED=Local UI restriction.\n")
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "FIXED",
        "--ui-default",
        "rtbbs",
        "--ui-allow",
        "rtbbs",
        "--idle-seconds",
        "4",
    ]
    with (
        closing(
            Server(runtime, root / "board", menu=True, telnet=True, language="en", options=options)
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        assert b"Local UI restriction." in client.cmd("UI mmm")
        client.until(b"Local idle limit reached.\r\n")


def check_door_menus(runtime, root):
    game = root / "game"
    put(root, "game", "#!/bin/sh\nexit 0\n")
    game.chmod(0o700)
    title = "Sample @BOLD@ ${DOOR_ID}"
    put(root, "doors.conf", f"7|0|60|{game}|{root}|{title}\n8|5|60|{game}|{root}|Private Door\n")
    doors = ["--doors", str(root / "doors.conf")]
    password = "door-list-test-8721"
    with (
        closing(Server(runtime, root / "board", members=root / "members", options=doors)) as server,
        closing(Raw(server.port)) as client,
    ):
        auth(client, "doorreader", create=True, password=password)
        client.send(b"GAMES\n")
        assert [client.line(), client.line(), client.line()] == [
            b"GAMES",
            f"GAME 7 60 {title}".encode(),
            b"END GAMES",
        ]

    local = root / "local"
    put(local, "ui/rtbbs/en/menus/game-row.txt", "Door ${DOOR_ID:02}  ${DOOR_TITLE}\n")
    put(local, "common/en/menus/game-row.txt", "Application ${DOOR_ID:02}  ${DOOR_TITLE}\n")
    options = [
        *doors,
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--display-ansi",
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        "rtbbs,mmm",
    ]
    with (
        closing(
            Server(
                runtime,
                root / "board",
                members=root / "members",
                telnet=True,
                menu=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        client.cmd("LOGIN doorreader", b"> ")
        client.cmd(password)
        listing = client.cmd("GAMES", b"Games [number:play Enter/L:list 0:main] > ")
        assert f"Door 07  {title}\r\n".encode() in listing, listing
        assert b"Private Door" not in listing and b"\x1b" not in listing, listing
        client.cmd("0")
        client.cmd("UI mmm", b"UI preference saved.")
        client.until(b"MAIN>> ")
        listing = client.cmd("games", b"GAMES>> ")
        assert f"Application 07  {title}\r\n".encode() in listing, listing
        assert b"Private Door" not in listing and b"\x1b" not in listing, listing


def _write_help_and_conference_overrides(standard, legacy, local):
    shutil.copytree(defaults, standard)
    shutil.copytree(defaults.parents[1] / "help", legacy)
    put(standard, "ui/rtbbs/en/help/read.txt", "Standard read reference\n")
    put(standard, "ui/rtbbs/en/help/unread.txt", "Standard unread reference\n")
    put(legacy, "en/read.txt", "Legacy read @UNKNOWN@ ${USER_NAME}\n")
    put(legacy, "en/unread.txt", "Legacy unread @UNKNOWN@ ${USER_NAME}\n")
    put(local, "ui/rtbbs/en/help/read.txt", "Local read for ${USER_NAME}\n")
    put(local, "ui/rtbbs/en/help/chat.txt", "Local chat reference\n")
    put(local, "ui/rtbbs/en/help/editor.txt", "Local editor reference\n")
    put(local, "ui/rtbbs/en/help/admin.txt", "Staff help fixture\n")
    put(local, "common/en/messages.txt", "GUIDE_TOPIC_MISSING=No such visible topic.\n")
    put(
        local,
        "ui/mmm/en/menus/talk.txt",
        "@IF IN_CONFERENCE_ROOM@Inside conference ${CONFERENCE_ROOM}"
        "@ELSE@Choose conference@ENDIF@\n",
    )
    put(local, "common/en/lists/conference-room-row.txt", "Room ${ITEM_ID}: ${ITEM_TITLE}\n")
    put(
        local,
        "common/en/lists/conference-line-row.txt",
        "Room ${CONFERENCE_ROOM} #${ITEM_ID}: ${ITEM_TITLE}\n",
    )
    put(local, "ui/vs/en/menus/direct-write.txt", "Local direct writing\n")
    put(local, "ui/vs/en/help/direct-write.txt", "Local direct writing syntax\n")
    put(local, "ui/net-cock/en/help/command-mode.txt", "Local command reference\n")


def _write_editor_overrides(local):
    editor_views = {
        "notices/editor-mode-line.txt": "Fixture line editor\n",
        "notices/editor-mode-beta.txt": "Fixture beta editor\n",
        "notices/editor-numbering.txt": "Fixture numbers @IF EDITOR_NUMBERS@on@ELSE@off@ENDIF@\n",
        "menus/editor-memo-prompt.txt": "Fixture memo> ",
        "menus/editor-retry-confirm.txt": "Fixture retry> ",
        "menus/editor-prompt.txt": "Local lines> ",
        "menus/editor-clear-buffer.txt": "Keep or replace> ",
        "menus/editor-clear-choice.txt": "Choose Y or N> ",
        "notices/editor-receive-idle.txt": "Receiving fixture lines\n",
        "notices/editor-receive-complete.txt": "Fixture lines received\n",
        "editor/existing-line.txt": "Original ${ROW_NUMBER} | ${ROW_DESCRIPTION}\n",
        "menus/editor-search-prompt.txt": "Find test text> ",
        "notices/editor-search-matches.txt": "Fixture matches ${LIST_ROW_COUNT}\n",
    }
    for path, data in editor_views.items():
        put(local, "ui/rtbbs/en/" + path, data)


def _write_conference_and_adapter_prompts(local):
    put(
        local,
        "common/en/menus/talk-prompt.txt",
        "@IF IN_CONFERENCE_ROOM@Discussion ${CONFERENCE_ROOM}> @ELSE@Rooms> @ENDIF@",
    )
    put(local, "common/en/notices/conference-not-found.txt", "Unknown room fixture\n")
    put(local, "common/en/notices/conference-input-limit.txt", "Line too long fixture\n")
    put(local, "ui/vs/en/menus/direct-board-prompt.txt", "Choose target board> ")
    put(local, "ui/vs/en/menus/direct-reply-prompt.txt", "Choose reply parent> ")
    put(local, "ui/mash/en/notices/runtime-version.txt", "MASH build ${ITEM_TITLE}\n")
    put(local, "ui/mash/en/menus/online.txt", "Local online menu\n")
    put(local, "ui/mash/en/menus/online-prompt.txt", "Local online> ")


def _check_help_precedence_and_access(client):
    assert b"No such visible topic." in client.cmd("TOPIC -D 123456")
    assert b"Local read for reader" in client.cmd("HELP READ")
    unread = client.cmd("HELP UNREAD")
    assert b"Legacy unread @UNKNOWN@ ${USER_NAME}" in unread, unread
    assert b"Local chat reference" in client.cmd("HELP TALK")
    assert b"Local chat reference" in client.cmd("HELP tAlK")
    assert b"Staff help fixture" not in client.cmd("HELP aDmIn")
    hidden = client.cmd("HELP ADMIN")
    assert (
        b"Administrator privileges are required." in hidden
        and b"Staff help fixture" not in hidden
    ), hidden
    client.cmd("CHAT", b"Chat> ")
    assert b"Local chat reference" in client.cmd("/HELP", b"Chat> ")
    client.cmd("//")


def _check_editor_help_and_buffer(client):
    client.cmd("POST editor fixture", b"Body > ")
    assert b"Local editor reference" in client.cmd("/?", b"Body > ")
    editor_prompt = b"Local lines> "
    assert b"Fixture line editor" in client.cmd("/EDITOR LINE", editor_prompt)
    initial = client.cmd("/M", editor_prompt)
    toggled = client.cmd("/M", editor_prompt)
    assert {re.search(rb"Fixture numbers (on|off)", out)[1] for out in (initial, toggled)} == {
        b"on",
        b"off",
    }
    client.cmd("\\", b"Fixture memo> ")
    client.cmd("/CANCEL", editor_prompt)
    client.cmd("0", b"cancel > ")
    client.cmd("wrong", b"Fixture retry> ")
    client.cmd("E", editor_prompt)
    assert b"Fixture beta editor" in client.cmd("/EDITOR BETA", b"Body > ")
    assert b"Fixture line editor" in client.cmd("/EDITOR LINE", editor_prompt)
    client.cmd("A", b"Body > ")
    client.cmd("original fixture ${USER_NAME} @RED@", b"Body > ")
    client.cmd("//", editor_prompt)
    before = client.cmd("E1", b"Body > ")
    assert b"Original 1 | original fixture ${USER_NAME} @RED@" in before, before
    client.cmd("original fixture revised", editor_prompt)
    client.cmd("U", b"Keep or replace> ")
    client.cmd("wrong", b"Choose Y or N> ")
    assert b"Receiving fixture lines" in client.cmd("N", b"Body > ")
    client.cmd("append fixture", b"Body > ")
    assert b"Fixture lines received" in client.until(editor_prompt)
    client.cmd("S", b"Find test text> ")
    matches = client.cmd("append", editor_prompt)
    plain = re.sub(rb"\x1b\[[0-9;]*m", b"", matches)
    assert b"Fixture matches 1" in plain and b"append fixture" in plain, matches
    listing = client.cmd("L", editor_prompt)
    assert b"original fixture revised" in listing and b"append fixture" in listing, listing
    client.cmd("/CANCEL")
    client.cmd("0")  # Leave the board before changing adapters.


def _check_mmm_conference_help(client):
    client.cmd("UI mmm", b"UI preference saved.")
    client.until(b"MAIN>> ")
    assert b"No such visible topic." in client.cmd("TOPIC -D 123456", b"MAIN>> ")
    rooms = client.cmd("talk", b"Rooms> ")
    assert b"Choose conference" in rooms and b"Room 1: General" in rooms, rooms
    assert b"Unknown room fixture" in client.cmd("999", b"Rooms> ")
    discussion = b"Discussion 1> "
    client.cmd("1", discussion)
    assert b"Inside conference 1" in client.cmd("/?", discussion)
    assert b"Line too long fixture" in client.cmd("x" * 513, discussion)
    assert b"Posted #1" in client.cmd("Literal @BOLD@ ${USER_NAME}", discussion)
    history = client.cmd("/r", discussion)
    assert b"Room 1 #1: Literal @BOLD@ ${USER_NAME}" in history, history
    client.cmd("/q", b"MAIN>> ")


def _check_vs_direct_help(client):
    client.cmd("UI vs", b"UI preference saved.")
    client.until(b"VS> ")
    assert b"Local direct writing" in client.cmd("D", b"Direct> ")
    assert b"Local direct writing syntax" in client.cmd("H", b"Direct> ")
    client.cmd("R", b"Choose target board> ")
    client.cmd("#1", b"Choose reply parent> ")
    client.cmd("Q", b"Direct> ")
    client.cmd("Q", b"VS> ")


def _check_mash_online_help(client):
    # MASH can emit a prompt on entry and another after saving the preference.
    client.cmd("UI mash", b"UI preference saved.")
    client.until(b"MAIN>> ")
    for alias in ("v", "version"):
        reply = client.cmd(alias, b"MAIN>> ")
        assert b"MASH build Liner notes " in reply, (alias, reply)
    assert b"Local online menu" in client.cmd("6", b"Local online> ")
    client.cmd("3", b"Rooms> ")
    client.cmd("q", b"MAIN>> ")


def _check_net_cock_command_help(client):
    client.cmd("UI net-cock", b"UI preference saved.")
    client.until(b"Menu> ")
    client.cmd("MODE COMMAND", b"> ")
    assert b"Local command reference" in client.cmd("?", b"> ")


def check_help_and_conference(runtime, root):
    standard, local, legacy = (root / name for name in ("standard", "local", "help"))
    _write_help_and_conference_overrides(standard, legacy, local)
    _write_editor_overrides(local)
    _write_conference_and_adapter_prompts(local)
    assert (
        validate(
            runtime, ["--display-dir", str(standard), "--display-local-dir", str(local)]
        ).returncode
        == 0
    )

    board, members = root / "board", root / "members"
    options = [
        "--database-structured",
        str(root / "liner.sqlite"),
        "--help-dir",
        str(legacy),
        "--display-dir",
        str(standard),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        "rtbbs,mmm,vs,net-cock,mash",
    ]
    with closing(Server(runtime, board, members=members, language="en", options=options)) as server:
        with closing(Raw(server.port)) as raw:
            auth(raw, "reader", True)
            raw.send(b"HELP READ\n")
            raw.expect(b"Legacy read @UNKNOWN@ ${USER_NAME}")
            raw.expect(b"END HELP")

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
        closing(Client(server.port)) as client,
    ):
        client.until()
        client.cmd("LOGIN reader", b"> ")
        client.cmd(PASSWORD)
        _check_help_precedence_and_access(client)
        _check_editor_help_and_buffer(client)

        _check_mmm_conference_help(client)

        _check_vs_direct_help(client)

        _check_mash_online_help(client)

        _check_net_cock_command_help(client)
    print(
        "PASS: HELP and RAW compatibility, editor dialogs, conference, VS, MASH and NET-COCK overrides"
    )


def _seed_mail_attachments(runtime, board, members):
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("operator", "recipient", "viewer"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True)
        payload = b"private draft attachment"
        digest = hashlib.sha256(payload).hexdigest()
        uploads = []
        for user, name in (
            ("operator", "draft-owned.bin"),
            ("operator", "discard.bin"),
            ("viewer", "viewer-owned.bin"),
        ):
            with closing(MailConnector("127.0.0.1", server.port, user, PASSWORD)) as transfer:
                ident = transfer.begin(len(payload), digest, name, "")
                transfer.write(ident, 0, payload)
                transfer.finish(ident)
                uploads.append(ident)
        owned, discard, foreign = uploads
    return owned, discard, foreign


def _register_pending_applicant(runtime, board, members, admins):
    with closing(
        Server(
            runtime, board, members=members, admins=admins, options=["--registration", "approval"]
        )
    ) as server:
        with closing(Raw(server.port)) as pending:
            pending.sock.settimeout(20)
            pending.send(b"REGISTER waiting\n")
            pending.expect(b"PASSWORD")
            pending.send((PASSWORD + "\n").encode())
            pending.expect(b"APPLICATION SAVED")


def _write_mail_admin_overrides(local):
    assets = {
        "menus/mail-prompt.txt": "Local mailbox> ",
        "menus/mail-recipient.txt": "Local recipient> ",
        "menus/mail-subject.txt": "Local subject> ",
        "menus/mail-delete-confirm.txt": "Delete fixture #${ITEM_ID}> ",
        "menus/mail-date.txt": "Local mail date> ",
        "notices/mail-compose.txt": "Compose fixture\n",
        "notices/mail-sent.txt": "Sent fixture #${ITEM_ID}\n",
        "notices/mail-deleted.txt": "Removed mail fixture #${ITEM_ID}\n",
        "notices/mail-unavailable.txt": "Mail unavailable fixture\n",
        "notices/member-rights.txt": "Rights fixture ${ITEM_ID} level ${MEMBER_LEVEL} group ${ROW_GROUP}\n",
        "notices/member-suspended.txt": "Suspended fixture ${ITEM_ID}\n",
        "notices/member-resumed.txt": "Resumed fixture ${ITEM_ID}\n",
        "notices/member-removed.txt": "@IF APPLICATION_REJECTED@Rejected fixture ${ITEM_ID}\n@ENDIF@",
        "lists/applications-heading.txt": "Applications fixture\n",
        "lists/application-row.txt": "Applicant ${ITEM_ID}: ${ITEM_TITLE}\n",
        "reader/mail-draft-detail.txt": "Draft ${ITEM_ID}: ${ROW_RECIPIENT} ${ITEM_TITLE}\n",
        "reader/mail-draft-attachment.txt": "Draft file ${ITEM_ID}: ${ITEM_TITLE}\n",
        "notices/mail-attached.txt": "Attached fixture ${ITEM_ID}\n",
        "notices/mail-detached.txt": "Detached fixture ${ITEM_ID}\n",
        "notices/mail-attachment-dropped.txt": "Dropped fixture ${ITEM_ID}\n",
        "reader/application-heading.txt": "Review ${ITEM_ID}: ${ITEM_TITLE}\n",
        "reader/application-field.txt": "Field ${ROW_ACTION_LABEL}= ${ROW_DESCRIPTION}\n",
        "notices/application-updated.txt": "Updated review ${ITEM_ID}\n",
        "notices/admin-profile-saved.txt": "Updated profile ${ITEM_ID}\n",
        "reader/board-settings.txt": "Catalog ${ITEM_ID}/${ROW_PARENT_ID} ${ITEM_TITLE} ${ROW_BEFORE} ${ROW_AFTER}\n",
        "notices/board-updated.txt": "Updated catalog ${ITEM_ID}\n",
        "notices/sigop-updated.txt": "Updated SIGOP ${ITEM_ID}/${ROW_PARENT_ID}\n",
    }
    for path, data in assets.items():
        put(local, "ui/rtbbs/en/" + path, data)


def _check_application_and_board_permissions(admin, viewer):
    applicants = admin.cmd("APPLICATIONS")
    assert b"Applications fixture" in applicants and b"Applicant 4: waiting" in applicants, (
        applicants
    )
    denied = viewer.cmd("APPLICATIONS")
    assert b"Administrator privileges are required." in denied and b"waiting" not in denied, (
        denied
    )
    denied = viewer.cmd("LEVEL 2 5")
    assert (
        b"Administrator privileges are required." in denied and b"Rights fixture" not in denied
    ), denied
    assert b"Rights fixture 2 level 4 group -" in admin.cmd("LEVEL 2 4")
    assert b"Rights fixture 2 level 4 group 7" in admin.cmd("GROUP 2 7")
    assert b"Suspended fixture 2" in admin.cmd("SUSPEND 2")
    assert b"Resumed fixture 2" in admin.cmd("RESUME 2")
    assert b"Updated review 4" in admin.cmd(
        "APPLICATIONSET 4 SYSOPNOTE Private @BOLD@ ${ITEM_ID}"
    )
    assert b"Updated profile 4" in admin.cmd("APPLICATIONSET 4 MACHINE Fixture")
    detail = admin.cmd("APPLICATION 4")
    assert (
        b"Review 4: waiting" in detail
        and b"Field SYSOPNOTE= Private @BOLD@ ${ITEM_ID}" in detail
    ), detail
    denied = viewer.cmd("APPLICATION 4")
    assert b"Administrator privileges are required." in denied and b"Private" not in denied, (
        denied
    )
    assert b"Updated catalog 2" in admin.cmd("BOARDSET 2|1|all|member|Review board|Fixture")
    assert b"Catalog 2/1 Review board all member" in admin.cmd("BOARDINFO 2")
    assert b"Updated SIGOP 2/2" in admin.cmd("SIGOP 2 2")
    assert b"Updated SIGOP 2/0" in admin.cmd("SIGOP 2 NONE")
    assert b"Rejected fixture 4" not in admin.cmd("REJECT 4")
    assert b"Rejected fixture 4" in admin.cmd("REJECT 4 CONFIRM")


def _check_draft_and_mail_privacy(admin, viewer, owned, discard, foreign):
    mailbox = b"Local mailbox> "
    admin.cmd("MAIL", mailbox)
    admin.cmd("N", b"Local mail date> ")
    admin.cmd("/CANCEL", mailbox)
    admin.cmd("E", b"Local recipient> ")
    admin.cmd("recipient", b"Local subject> ")
    assert b"Compose fixture" in admin.cmd("Private fixture", b"Body > ")
    assert b"Mail unavailable fixture" in admin.cmd(f"/ATTACH {foreign}", b"Body > ")
    assert f"Attached fixture {owned}".encode() in admin.cmd(f"/ATTACH {owned}", b"Body > ")
    assert f"Detached fixture {owned}".encode() in admin.cmd(f"/DETACH {owned}", b"Body > ")
    admin.cmd(f"/ATTACH {owned}", b"Body > ")
    admin.cmd("Message body fixture", b"Body > ")
    preview = admin.cmd("/PREVIEW", b"Body > ")
    assert (
        f"Attached fixture {owned}".encode() in preview and b"Message body fixture" in preview
    ), preview
    assert b"Mail draft saved" in admin.cmd("/SAVE", mailbox)
    draft = admin.cmd("DRAFT", mailbox)
    assert (
        b"recipient Private fixture" in draft
        and f"Draft file {owned}: draft-owned.bin".encode() in draft
    ), draft
    denied = viewer.cmd("MAIL DRAFT", mailbox)
    assert b"Mail unavailable fixture" in denied and b"draft-owned.bin" not in denied, denied
    assert f"Dropped fixture {discard}".encode() in admin.cmd(
        f"DROP {discard} CONFIRM", mailbox
    )
    resume = admin.cmd("RESUME", b"Body > ")
    assert f"Draft file {owned}: draft-owned.bin".encode() in resume, resume
    assert b"Sent fixture #1" in admin.cmd(".", mailbox)
    denied = viewer.cmd("MAIL READ 1", mailbox)
    assert b"Mail unavailable fixture" in denied and b"Message body fixture" not in denied, (
        denied
    )
    admin.cmd("DELETE 1", b"Delete fixture #1> ")
    no = admin.cmd("N", mailbox)
    assert b"Removed mail fixture" not in no, no
    assert b"Message body fixture" in admin.cmd("READ 1", mailbox)
    admin.cmd("DELETE 1", b"Delete fixture #1> ")
    assert b"Removed mail fixture #1" in admin.cmd("Y", mailbox)


def _check_raw_admin_and_mail_state(runtime, board, members, admins, options):
    with closing(Server(runtime, board, members=members, admins=admins, options=options)) as server:
        with closing(Raw(server.port)) as raw:
            auth(raw, "operator")
            raw.send(b"RIGHTS 2\n")
            raw.expect(b"RIGHTS 2 LEVEL 4 GROUPS 7 STATUS active")
            raw.send(b"BOARDINFO 2\n")
            raw.expect(b"BOARDSETTING 2|1|all|member|Review board|Fixture")
            raw.send(b"MAIL READ 1\n")
            raw.expect(b"MAIL ERROR unavailable")


def _stage_stock_installation(runtime, root):
    # Run the executable from an installed-style tree, with the old service
    # options and a sparse site override to test the shipped menu lookup.
    prefix = root / "stage"
    installed = prefix / "sbin" / Path(runtime).name
    installed.parent.mkdir(parents=True)
    shutil.copy2(runtime, installed)
    stock = prefix / "share/liner-notes/display"
    shutil.copytree(defaults, stock)
    return installed, stock


def _check_classic_stock_dialogs(stock, root, installed, board, members):
    # Without --display-dir the classic dialogs must also come from the staged
    # package. Give the two date prompts different labels to catch a mix-up.
    menus = "ui/rtbbs/en/menus"
    for path, label in (
        ("page-rows", "Stock rows> "),
        ("news-date", "Board date> "),
        ("mail-date", "Mail date> "),
        ("exit-confirm", "Stock disconnect> "),
    ):
        put(stock, f"{menus}/{path}.txt", label)
    rt_local = root / "classic-site"
    put(
        rt_local,
        "ui/rtbbs/en/messages.txt",
        "GUIDE_RT_ESC_GUIDE=Fixture terminal guide\nGUIDE_RT_GATEWAY_GUIDE=Fixture gateway guide\n",
    )
    rt_options = ["--display-local-dir", str(rt_local)]
    with (
        closing(
            Server(
                str(installed),
                board,
                members=members,
                menu=True,
                telnet=True,
                language="en",
                options=rt_options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        client.cmd("LOGIN operator", b"> ")
        client.cmd(PASSWORD)
        assert b"Fixture gateway guide" in client.cmd("X")
        client.cmd("I")
        assert b"Fixture terminal guide" in client.cmd("2")
        client.cmd("4", b"Stock rows> ")
        client.cmd("/CANCEL")
        client.cmd("4", b"Stock rows> ")
        client.cmd("24")
        assert b"PAGER ON / SIZE" in client.cmd("D")
        client.cmd("4", b"Stock rows> ")
        client.cmd("0")
        assert b"PAGER OFF / SIZE" in client.cmd("D")
        client.cmd("MENU")
        client.cmd("B")
        client.cmd("N", b"Board date> ")
        client.cmd("/CANCEL")
        client.cmd("MENU")
        client.cmd("M", b"0 exit)> ")
        client.cmd("N", b"Mail date> ")
        client.cmd("/CANCEL", b"0 exit)> ")
        client.cmd("MENU")
        client.cmd("O", b"Stock disconnect> ")
        client.cmd("N")
    (stock / menus / "exit-confirm.txt").unlink()
    with (
        closing(
            Server(str(installed), board, members=members, menu=True, telnet=True, language="en")
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        assert b"menu file unavailable" in client.cmd("O")
        # A missing confirmation must leave the next command at the main menu.
        assert b"Liner notes " in client.cmd("V")


def _check_staged_dialogs_and_menu_recovery(runtime, root, local, board, members):
    installed, stock = _stage_stock_installation(runtime, root)
    online = "ui/mash/en/menus/online.txt"
    put(stock, online, "Installed online menu\n")
    install_options = [
        "--ui-policy",
        "FIXED",
        "--ui-default",
        "mash",
        "--ui-allow",
        "mash",
        "--display-local-dir",
        str(local),
    ]

    def mash_menu():
        server = Server(
            str(installed),
            board,
            members=members,
            menu=True,
            telnet=True,
            language="en",
            options=install_options,
        )
        try:
            with closing(Client(server.port)) as client:
                client.until(b"LOGIN>> ")
                client.cmd("LOGIN operator", b"Password> ")
                client.cmd(PASSWORD, b"MAIN>> ")
                rendered = client.cmd("6", b"OTHERS>> ")
                assert b"MAIN>> " in client.cmd(".", b"MAIN>> ")
                return rendered
        finally:
            server.close()

    _check_classic_stock_dialogs(stock, root, installed, board, members)

    assert b"Installed online menu" in mash_menu()
    (stock / online).unlink()
    assert b"menu file unavailable" in mash_menu()


def check_mail_admin_and_stock(runtime, root):
    board, members, admins, local = (
        root / name for name in ("board", "members", "admins", "local")
    )
    owned, discard, foreign = _seed_mail_attachments(runtime, board, members)
    put(root, "admins", "1\n")
    _register_pending_applicant(runtime, board, members, admins)

    _write_mail_admin_overrides(local)
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local)]
    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                admins=admins,
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        ) as server,
        ExitStack() as clients,
    ):

        def login(name):
            client = clients.enter_context(closing(Client(server.port)))
            client.until()
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(PASSWORD)
            return client

        admin, viewer = login("operator"), login("viewer")
        _check_application_and_board_permissions(admin, viewer)

        _check_draft_and_mail_privacy(admin, viewer, owned, discard, foreign)

    _check_raw_admin_and_mail_state(runtime, board, members, admins, options)

    _check_staged_dialogs_and_menu_recovery(runtime, root, local, board, members)
    print(
        "PASS: RTBBS mail and member dialogs, RAW parity, installed stock menu and missing menu recovery"
    )
