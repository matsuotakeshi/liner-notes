"""Board and article navigation, reading guides and activity."""

from contextlib import closing
from pathlib import Path
import re
import subprocess
import time

from display_resource_fixture import defaults, put, validate
from test_board import Server, post
from test_mail import send as send_mail
from test_members import PASSWORD, auth
from test_runtime import Client as Raw, test_wait_timeout
from test_telnet import Client
from terminal_screen_fixture import resize


def _write_board_and_reader_overrides(local):
    put(local, "ui/mmm/ja/menus/board-enter-heading.txt", "移動先: ${ITEM_TITLE}\n")
    put(local, "ui/mmm/ja/lists/board-row.txt", "選択 ${ROW_NUMBER} / #${ITEM_ID} ${ITEM_TITLE}\n")
    put(local, "ui/wwiv/ja/lists/article-row.txt", "題名 ${ITEM_ID:04}  ${ITEM_TITLE}\n")
    put(
        local,
        "ui/wwiv/ja/reader/article-header.txt",
        "記事 ${ITEM_ID} / 掲示板 ${READ_SCOPE_BOARD} / ${ROW_AUTHOR}\n${ITEM_TITLE}\n",
    )
    put(local, "ui/wwiv/ja/menus/reader.txt", "登録済みの読書画面\n")


def _check_mmm_visible_children(client, saved):
    client.cmd("UI mmm", saved)
    client.until(b"MAIN>> ")
    root_boards = client.cmd("notes", b"NOTES>> ")
    assert "選択 1 / #1 General".encode() in root_boards, root_boards
    parent = client.cmd("1", b"NOTES>> ")
    assert "移動先: General".encode() in parent and "子ボード".encode() in parent, parent
    children = client.cmd("3", b"NOTES>> ")
    assert (
        "選択 1 / #2 Public child".encode() in children and b"Hidden child" not in children
    ), children
    client.cmd("/", b"MAIN>> ")


def _check_wwiv_article_overrides(client, saved, article, title):
    client.cmd("UI wwiv", saved)
    client.until(b"][General]: ")
    titles = client.cmd("ST", b"Read: ")
    assert f"題名 {article:04}  {title}\r\n".encode() in titles and b"\x1b" not in titles, (
        titles
    )
    assert "登録済みの読書画面".encode() in client.cmd("?", b"Read: ")
    opened = client.cmd(str(article), b"Read: ")
    expected = f"記事 {article} / 掲示板 1 / reader\r\n{title}\r\n".encode()
    assert expected in opened and b"Visible article body" in opened and b"\x1b" not in opened, (
        opened
    )


def check_board_and_reader_overrides(runtime, root):
    catalog = root / "catalog"
    put(
        root,
        "catalog",
        "1|0|all|member|General\n2|1|all|member|Public child\n3|1|g7|g7|Hidden child\n",
    )
    title = "Fixture @BOLD@ ${ITEM_ID}"
    password = "reader-test-only-8721"
    with (
        closing(
            Server(runtime, root / "board", members=root / "members", catalog=catalog)
        ) as server,
        closing(Raw(server.port)) as client,
    ):
        auth(client, "reader", create=True, password=password)
        article = post(client, title, "Visible article body")
    local = root / "local"
    _write_board_and_reader_overrides(local)
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--display-ansi",
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        "rtbbs,mmm,wwiv",
    ]
    with (
        closing(
            Server(
                runtime,
                root / "board",
                members=root / "members",
                catalog=catalog,
                telnet=True,
                menu=True,
                language="ja",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        resize(client, 40, 24)
        client.cmd("LOGIN reader", b"> ")
        client.cmd(password)
        saved = "UIの希望設定を保存しました。".encode()
        _check_mmm_visible_children(client, saved)
        _check_wwiv_article_overrides(client, saved, article, title)


def _check_raw_board_and_tree(client, article, reply):
    client.send(b"BOARDS\r\n")
    client.expect(b"BOARDS")
    general, child = client.line(), client.line()
    assert general.startswith(b"#1 parent=0 depth=0 ") and general.endswith(b" General"), general
    assert child.startswith(b"  #2 parent=1 depth=1 ") and child.endswith(b" Public child"), child
    client.expect(b"END NEXT 0")
    client.send(f"TREE {article}\r\n".encode())
    client.expect(f"TREE {article}".encode())
    client.expect(f"#{article} parent=0 depth=0 List fixture".encode())
    client.expect(f"  #{reply} parent={article} depth=1 Reply fixture".encode())
    client.expect(b"END NEXT 0")


def _write_special_list_overrides(local):
    put(local, "ui/rtbbs/en/lists/board-row.txt", "Slot ${ITEM_ID}: ${ITEM_TITLE}\n")
    put(
        local,
        "ui/rtbbs/en/lists/tree-row.txt",
        "Branch ${ITEM_ID} at ${ROW_DEPTH}: ${ITEM_TITLE}\n",
    )
    put(
        local,
        "ui/big-model/en/lists/article-row.txt",
        "Entry ${ROW_NUMBER_TEXT} ${ROW_CLOCK} ${ITEM_TITLE}\n",
    )
    put(
        local,
        "ui/erika-k/en/reader/append-heading.txt",
        "@IF ROW_IS_APPEND@Appendix@ELSE@Base@ENDIF@ ${ITEM_ID} ${ITEM_TITLE}\n",
    )
    put(local, "ui/erika-k/en/reader/append-end.txt", "Appendix listing finished\n")
    put(
        local,
        "common/en/lists/scan-row.txt",
        "Scan ${ROW_NUMBER} on ${ITEM_BOARD}: ${ITEM_TITLE}\n",
    )
    put(local, "ui/ktbbs/en/menus/enter.txt", "Local write menu: M, W, R, 0\n")
    put(local, "ui/ktbbs/en/menus/enter-prompt.txt", "Local write> ")
    put(local, "ui/ktbbs/en/menus/article-board.txt", "Select local board> ")
    put(local, "ui/big-model/en/menus/news-date.txt", "Local baseline date> ")
    put(
        local,
        "ui/big-model/en/lists/subscription-row.txt",
        "Scan target #${ITEM_ID}: ${ITEM_TITLE}\n",
    )


def _check_rtbbs_tree_rows(client, main, article, reply):
    page = client.cmd("B", main)
    assert b"Slot 2: Public child" in page and b"Hidden child" not in page, page
    tree = client.cmd(f"TREE {article}", main)
    assert f"Branch {reply} at 1: Reply fixture".encode() in tree, tree


def _check_ktbbs_write_and_extensions(client, main):
    assert b"Local write menu" in client.cmd("E", b"Local write> ")
    client.cmd("W", b"Select local board> ")
    boards = client.cmd("?", b"Select local board> ")
    assert b"General" in boards and b"Hidden child" not in boards, boards
    client.cmd("0", main)
    extensions = client.cmd("!", b"LINER> ")
    assert b"draft" in extensions and b"manage" not in extensions, extensions
    client.cmd("0", main)


def _check_big_model_news_targets(client, main, article):
    client.cmd("B", b"SIG> ")
    client.cmd("1", b"BOARD> ")
    page = client.cmd("R", b"LIST> ")
    assert re.search(rb"Entry %05d \d{2}:\d{2}:\d{2} List fixture" % article, page), page
    assert b"Visible article body" in client.cmd(f"R {article}", b"ARTICLE> ")
    client.cmd("/", main)
    client.cmd("U", b"SETUP> ")
    client.cmd("6 #2 #1", b"SETUP> ")
    targets = client.cmd("7", b"SETUP> ")
    assert targets.index(b"Scan target #2: Public child") < targets.index(
        b"Scan target #1: General"
    )
    assert b"Hidden child" not in targets
    client.cmd("6 RESET", b"SETUP> ")
    client.cmd("5", b"Local baseline date> ")
    client.cmd("1970-01-02", b"SETUP> ")
    client.cmd("0", main)
    scan = client.cmd("O", b"NEWS> ")
    assert b"BIG-Model | New headlines" in scan and b"Entry " in scan, scan


def _check_erika_append_order(client, article, reply):
    page = client.cmd(f"BR {article}", b"APPEND> ")
    assert page.index(f"Base {article} List fixture".encode()) < page.index(
        b"Visible article body"
    ), page
    assert page.index(f"Appendix {reply} Reply fixture".encode()) < page.index(
        b"Visible reply body"
    ), page
    assert b"Appendix listing finished" in page, page


def _check_mmm_new_article(client):
    page = client.cmd("new", b"NEW>> ")
    assert b"Scan 1 on 1: List fixture" in page, page
    assert b"Visible article body" in client.cmd("1", b"NEW>> ")


def check_special_lists(runtime, root):
    catalog = root / "catalog"
    put(
        root,
        "catalog",
        "1|0|all|member|General\n2|1|all|member|Public child\n3|1|g7|g7|Hidden child\n",
    )
    password = "reader-test-only-8721"
    with (
        closing(
            Server(runtime, root / "board", members=root / "members", catalog=catalog)
        ) as server,
        closing(Raw(server.port)) as client,
    ):
        auth(client, "reader", create=True, password=password)
        article = post(client, "List fixture", "Visible article body")
        reply = post(client, "Reply fixture", "Visible reply body", article)
        _check_raw_board_and_tree(client, article, reply)

    local = root / "local"
    _write_special_list_overrides(local)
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
        ("big-model", b"ID > ", b"BIG> "),
        ("ktbbs", b"User ID > ", b"MAIN> "),
        ("erika-k", b"ID> ", b"MAIN> "),
        ("mmm", b"LOGIN>> ", b"MAIN>> "),
    ):
        with (
            closing(
                Server(
                    runtime,
                    root / "board",
                    members=root / "members",
                    catalog=catalog,
                    telnet=True,
                    menu=True,
                    language="en",
                    options=[*options, "--ui-default", profile, "--ui-allow", profile],
                )
            ) as server,
            closing(Client(server.port)) as client,
        ):
            client.until(gate)
            client.cmd("LOGIN reader", b"> ")
            client.cmd(password, main)
            if profile == "rtbbs":
                _check_rtbbs_tree_rows(client, main, article, reply)
            elif profile == "ktbbs":
                _check_ktbbs_write_and_extensions(client, main)
            elif profile == "big-model":
                _check_big_model_news_targets(client, main, article)
            elif profile == "erika-k":
                _check_erika_append_order(client, article, reply)
            else:
                _check_mmm_new_article(client)


def _seed_audit_vault(runtime, vault, source):
    source.write_bytes(b"catalog fixture\n")
    vaultctl = Path(runtime).with_name("vaultctl")
    subprocess.run([vaultctl, "init", vault], check=True, capture_output=True)
    subprocess.run(
        [vaultctl, "board-set", vault, "-", "all", "member"], check=True, capture_output=True
    )
    for i in range(11):
        path = f"BOX{i}"
        access = "g7" if i == 10 else "all"
        subprocess.run(
            [vaultctl, "board-set", vault, path, access, "member"], check=True, capture_output=True
        )
        subprocess.run(
            [vaultctl, "import-in", vault, path, source, f"box-{i}.txt", "fixture"],
            check=True,
            capture_output=True,
        )


def _write_audit_and_scan_overrides(local):
    directory = "ui/rtbbs/en"
    put(local, f"{directory}/lists/file-boards-row.txt", "Board ${ITEM_TITLE}\n")
    put(
        local,
        f"{directory}/lists/file-categories-row.txt",
        "Category ${ITEM_TITLE}: ${ROW_FILE_COUNT}\n",
    )
    put(
        local,
        f"{directory}/lists/file-audit-row.txt",
        "Audit event ${ROW_NUMBER} ${ROW_ACTION_LABEL} [${ROW_BEFORE} -> ${ROW_AFTER}]\n",
    )
    put(local, f"{directory}/reader/mail-heading.txt", "Scan mail ${ITEM_ID} ${ITEM_TITLE}\n")
    put(
        local,
        f"{directory}/messages.txt",
        "GUIDE_RT_SCAN_STOP=Custom scan stop\nGUIDE_RT_NO_PAGE=Custom final page\n"
        "GUIDE_RT_HISTORY_VCATEGORY=Moved\nGUIDE_RT_HISTORY_VEDIT=Edited\nGUIDE_RT_HISTORY_EMPTY=unset\n",
    )
    put(local, f"{directory}/reader/mail-scan-end.txt", "Scan finished by template\n")


def _login_audit_peers(reader, admin, password):
    # Finish negotiation on both peers before starting a secret dialogue.
    for client in (reader, admin):
        client.until()
    for client, user in ((reader, "reader"), (admin, "owner")):
        client.cmd("LOGIN " + user, b"Password (8-128 bytes)> ")
        previous = client.sock.gettimeout()
        try:
            client.sock.settimeout(test_wait_timeout("LINER_TEST_AUTH_TIMEOUT", 10))
            result = client.cmd(password)
        except TimeoutError:
            raise AssertionError(
                f"audit login timeout, received={len(client.buf)}, state={client.state}"
            ) from None
        finally:
            client.sock.settimeout(previous)
        assert b"[" + user.encode() + b" | " in result and password.encode() not in client.wire


def _check_private_mail_scan(reader, first_id, last_id):
    mail = b"Mail (L list/N date/T newest/E send/R reply/K delete/number/+/0 exit)> "
    first = reader.cmd("MAIL SCAN ASC", mail)
    assert f"Scan mail {first_id} first visible".encode() in first and b"scan body one" in first, (
        first
    )
    assert b"Custom scan stop" in reader.cmd("STOP", mail)
    reader.cmd("MAIL SCAN ASC", mail)
    repeat = reader.cmd("L", mail)
    assert f"Scan mail {first_id} first visible".encode() in repeat, repeat
    second = reader.cmd("CONTINUE", mail)
    assert (
        f"Scan mail {last_id} second visible".encode() in second and b"scan body two" in second
    ), second
    end = reader.cmd("CONTINUE", mail)
    assert (
        b"Scan finished by template" in end and b"private body" not in first + repeat + second + end
    ), end
    reader.cmd("MAIL SCAN DESC", mail)
    automatic = reader.cmd("F", mail)
    assert f"Scan mail {first_id} first visible".encode() in automatic, automatic
    assert b"Scan finished by template" in automatic and b"private body" not in automatic, automatic
    reader.cmd("0")


def _check_reader_vault_visibility(reader):
    boards = reader.cmd("FILEBOARDS") + reader.cmd("+")
    assert b"Board BOX0" in boards and b"Board BOX9" in boards and b"Board BOX10" not in boards, (
        boards
    )
    assert b"Custom final page" in reader.cmd("+")
    categories = reader.cmd("FILECATEGORIES") + reader.cmd("+")
    assert b"Category BOX1: 2" in categories and b"Category BOX9: 1" in categories, categories
    assert b"Category BOX10:" not in categories, categories
    denied = reader.cmd("FILEAUDIT")
    assert (
        b"Audit event" not in denied
        and b"You do not have permission for this vault operation." in denied
    ), denied


def _check_owner_audit_pages(admin):
    report = admin.cmd("FILEAUDIT")
    ids = re.findall(rb"(?m)^Audit event (\d+) ", report)
    assert ids, report
    following = admin.cmd("+")
    next_ids = re.findall(rb"(?m)^Audit event (\d+) ", following)
    assert next_ids and not set(ids).intersection(next_ids), (report, following)
    report += following
    for _ in range(6):
        if b"Moved [BOX0 -> BOX1]" in report and b"Edited [unset -> unset]" in report:
            break
        report += admin.cmd("+")
    assert b"Moved [BOX0 -> BOX1]" in report and b"Edited [unset -> unset]" in report, report
    assert b"confidential description" not in report, report


def check_rtbbs_audit_and_scan(runtime, root):
    board, members, admins = (root / name for name in ("board", "members", "admins"))
    vault, source = root / "vault", root / "payload"
    _seed_audit_vault(runtime, vault, source)
    password = "rtbbs-lists-only-7742"
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("owner", "reader"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True, password=password)
    put(root, "admins", "1\n")
    with (
        closing(Server(runtime, board, members=members, admins=admins, vault=vault)) as server,
        closing(Raw(server.port)) as admin,
        closing(Raw(server.port)) as reader,
    ):
        auth(admin, "owner", password=password)
        auth(reader, "reader", password=password)
        send_mail(admin, "owner", "hidden before", "first private body")
        first_id = send_mail(admin, "reader", "first visible", "scan body one")
        send_mail(admin, "owner", "hidden between", "second private body")
        last_id = send_mail(admin, "reader", "second visible", "scan body two")
        send_mail(admin, "owner", "hidden after", "third private body")
        admin.send(b"FILEDESC 1 Audit fixture confidential description\r\n")
        admin.expect(b"FILE EDITED 1")
        admin.send(b"FILECATEGORY 1 BOX1\r\n")
        admin.expect(b"FILE CATEGORY 1")
        reader.send(b"FILEAUDIT\r\n")
        reader.expect(b"ERR vault denied")
        admin.send(b"FILEAUDIT\r\n")
        admin.expect(b"FILEAUDIT")
        row = admin.line()
        assert row.startswith(b"VEVENT ") and b"Audit event" not in row, row

    local = root / "local"
    _write_audit_and_scan_overrides(local)
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local)]
    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                admins=admins,
                vault=vault,
                telnet=True,
                menu=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as reader,
        closing(Client(server.port)) as admin,
    ):
        _login_audit_peers(reader, admin, password)
        _check_private_mail_scan(reader, first_id, last_id)
        _check_reader_vault_visibility(reader)
        _check_owner_audit_pages(admin)


def check_rtbbs_reply_resources(runtime, root):
    for lang in ("ja", "en"):
        site, board, members = (root / lang / name for name in ("site", "board", "members"))
        prefix = f"ui/rtbbs/{lang}"
        put(site, prefix + "/errors.txt", f"GUIDE_RT_ERR_WAIT=Wait range {lang}\n")
        put(
            site,
            prefix + "/messages.txt",
            f"ERROR_ADMIN=Operator required {lang}\n"
            f"GUIDE_RT_RESULT_PAGER_SIZE=Resized {lang}\n"
            f"GUIDE_RT_RESULT_AUTHOR_CHANGED=New owner ${{ROW_PARENT_ID}} / article ${{ITEM_ID}} {lang}\n",
        )
        with closing(Server(runtime, board, members=members)) as seed:
            for name in ("operator", "reader"):
                with closing(Raw(seed.port)) as raw:
                    auth(raw, name, create=True)
                    if name == "operator":
                        article = post(raw, "Authorship", "Original text.")
        put(root / lang, "admins", "1\n")
        options = ["--display-local-dir", str(site)]
        with closing(
            Server(
                runtime,
                board,
                members=members,
                admins=root / lang / "admins",
                language=lang,
                menu=True,
                telnet=True,
                options=options,
            )
        ) as server:
            for name in ("operator", "reader"):
                with closing(Client(server.port)) as client:
                    client.until()
                    assert f"Wait range {lang}".encode() in client.cmd("WAIT 0")
                    assert f"Resized {lang}".encode() in client.cmd("PAGER SIZE 80 24")
                    client.cmd("LOGIN " + name, b"> ")
                    client.cmd(PASSWORD)
                    result = client.cmd(f"AUTHOR {article} 2 CONFIRM")
                    marker = f"New owner 2 / article {article} {lang}".encode()
                    if name == "operator":
                        assert marker in result, result
                    else:
                        assert (
                            f"Operator required {lang}".encode() in result and marker not in result
                        ), result
            with closing(Client(server.port)) as raw:
                raw.until()
                raw.cmd("RAW", b"RAW\r\n")
                assert b"ERR WAIT 1..5000" in raw.cmd("WAIT 0", b"ERR WAIT 1..5000\r\n")
                assert b"PAGER SIZE SET" in raw.cmd("PAGER SIZE 80 24", b"PAGER SIZE SET\r\n")
        put(site, prefix + "/errors.txt", "UNKNOWN_REPLY=bad\n")
        rejected = validate(runtime, ["--display-dir", str(defaults), *options])
        assert rejected.returncode == 2 and b"errors.txt:1:" in rejected.stderr, rejected


def _seed_activity_history(runtime, root, board, members, catalog, admins):
    put(root, "catalog", "1|0|all|member|Workshop\n")
    with closing(Server(runtime, board, members=members, catalog=catalog)) as server:
        for name in ("operator", "viewer", "delegate"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True)
                if name == "operator":
                    post(client, "Workshop article", "A line to save.")
        for _ in range(8):
            with closing(Raw(server.port)) as client:
                auth(client, "operator")
    put(root, "admins", "1\n")
    with closing(Server(runtime, board, members=members, catalog=catalog, admins=admins)) as seed:
        with closing(Raw(seed.port)) as client:
            auth(client, "operator")
            client.send(b"SIGOP 1 3\n")
            assert client.line() == b"SIGOP SET 1 3"
            client.send(b"BOARDOPTIONS 1 BOARD 1 0 0 12\n")
            assert client.line() == b"BOARD OPTIONS SAVED"
            from test_board import read

            for _ in range(9):
                read(client, 1)


def _write_activity_overrides(local):
    assets = {
        "erika-k/en/notices/board-selected.txt": "Selected ${ITEM_TITLE} (#${ITEM_ID})\n",
        "erika-k/en/lists/scan-order-row.txt": "Tour ${ITEM_TITLE} (#${ITEM_ID})\n",
        "mmm/en/notices/signed-in.txt": "Welcome fixture ${USER_NAME}\n",
        "ktbbs/en/notices/visible-articles.txt": "Available articles ${LIST_ROW_COUNT}\n",
        "ktbbs/en/notices/runtime-version.txt": "Station version ${ITEM_TITLE}\n",
        "ktbbs/en/menus/terminal-summary.txt": "Terminal ${LANGUAGE} ${TERM_COLUMNS}x${TERM_ROWS}\n",
        "wwiv/en/notices/runtime-version.txt": "WWIV build ${ITEM_TITLE}\n",
        "wwiv/en/menus/terminal-summary.txt": "WWIV terminal ${LANGUAGE} ${TERM_COLUMNS}x${TERM_ROWS}\n",
        "wwiv/en/reports/usertable-row.txt": "Today member ${REPORT_MEMBER} at ${REPORT_DATE} via ${REPORT_TRANSPORT} for ${REPORT_SECONDS}s\n",
        "erika-k/en/notices/previous-access.txt": "Last visit ${PREVIOUS_LOGIN}\n",
        "erika-k/en/systemnews.txt": "Station bulletin fixture\n",
        "erika-k/en/reports/usertable-row.txt": "Visit #${REPORT_CONNECTION} from ${REPORT_DATE} to ${REPORT_LOGOUT} via ${REPORT_TRANSPORT}\n",
        "net-cock/en/notices/runtime-version.txt": "NET version fixture ${ITEM_TITLE}\n",
        "vs/en/lists/news-target.txt": "VS target ${ITEM_ID}: ${ITEM_TITLE}\n",
        "vs/en/notices/runtime-version.txt": "VS info fixture ${ITEM_TITLE}\n",
        "mmm/en/notices/personal-file-usage.txt": "Used ${ITEM_SIZE} of ${LIST_SIZE_LIMIT} bytes\n",
        "rtbbs/en/reports/board-access-heading.txt": "Board access fixture ${LIST_PARENT}\n",
        "rtbbs/en/reports/board-access-row.txt": "Access ${ITEM_ID} by ${ROW_PARENT_ID}\n",
        "net-cock/en/notices/net-mode-saved.txt": "Mode saved fixture\n",
        "net-cock/en/notices/net-mode-usage.txt": "Mode usage fixture\n",
        "net-cock/en/lists/topic-row.txt": "Message ${ITEM_ID} by ${ROW_AUTHOR}: ${ROW_DESCRIPTION}\n",
        "wani-bbs/en/notices/password-current.txt": "Current fixture [${USER_NAME}]> @IF IS_MEMBER@@ENDIF@",
        "wani-bbs/en/notices/password-change-failed.txt": "Change rejected fixture\n",
        "wani-bbs/en/notices/signature-auto.txt": "Automatic signature fixture\n",
        "rtbbs/en/reports/userlog-heading.txt": "Event report fixture\n",
        "rtbbs/en/reports/userlog-row.txt": "Event ${REPORT_EVENT}, member ${REPORT_MEMBER}\n",
        "rtbbs/en/reports/usertable-heading.txt": "Session report ${REPORT_TIMEZONE}\n",
        "rtbbs/en/reports/usertable-row.txt": "Session ${REPORT_CONNECTION}, member ${REPORT_MEMBER} "
        "@IF REPORT_ONLINE@live@ELSE@${REPORT_LOGOUT}@ENDIF@\n",
        "rtbbs/en/reports/connection-footer.txt": "@IF LIST_HAS_MORE@More fixture ${LIST_NEXT}"
        "@ELSE@End fixture@ENDIF@\n",
        "rtbbs/en/reports/userstats.txt": "Usage for ${REPORT_MEMBER}: ${REPORT_COUNT} logins\n",
        "net-cock/en/reader/article-heading.txt": "Header ${ITEM_ID}: ${ITEM_TITLE} by ${ROW_AUTHOR} (${ITEM_SIZE} bytes)\n",
        "net-cock/en/lists/subscriptions-heading.txt": "NET subscriptions fixture\n",
        "net-cock/en/lists/subscription-row.txt": "Target ${ITEM_ID}: ${ITEM_TITLE}\n",
        "net-cock/en/reader/news-board.txt": "Scanning ${SCAN_POSITION}/${SCAN_TOTAL} #${ITEM_ID}\n",
        "wani-bbs/en/menus/directory-prompt.txt": "Location ${DIRECTORY_PATH}@IF IS_READING@ read@ENDIF@@IF IS_PAGES@ pages@ENDIF@"
        "@IF IS_DIRECTORY_INDEX@ index@ENDIF@> @IF IS_MEMBER@@ENDIF@",
        "wani-bbs/en/notices/management-failed.txt": "Management command unavailable fixture\n",
        "wani-bbs/en/notices/management-denied.txt": "Management restricted fixture\n",
        "wani-bbs/en/reports/management-line.txt": "Report ${MANAGEMENT_LINE}@IF MANAGEMENT_LINE_END@\n@ENDIF@",
        "wani-bbs/en/menus/sign-in.txt": "Public welcome fixture\n",
        "wani-bbs/en/menus/boards.txt": "Board directory fixture\n",
        "wani-bbs/en/reader/sequence-position.txt": "Window fixture ${SEQUENCE_AT}\n",
        "wani-bbs/en/lists/subscription-row.txt": "Subscribed fixture ${ITEM_ID} ${ITEM_TITLE}\n",
        "wani-bbs/en/notices/personal-file-replaced.txt": "Saved excerpt fixture\n",
        "wani-bbs/en/notices/personal-file-size.txt": "Excerpt bytes ${ITEM_SIZE}"
        "@IF LIST_DETAIL@ of ${LIST_SIZE_LIMIT}@ENDIF@\n",
    }
    for path, content in assets.items():
        put(local, "ui/" + path, content)

    put(
        local,
        "common/en/reports/userstats.txt",
        "Account ${REPORT_MEMBER} has ${REPORT_COUNT} logins\n",
    )


def _check_rtbbs_activity_scopes(terminal):
    with closing(terminal("rtbbs")) as server:
        for name, member in (("operator", 1), ("viewer", 2)):
            with closing(Client(server.port)) as client:
                client.until()
                client.cmd("LOGIN " + name, b"> ")
                client.cmd(PASSWORD)
                access = client.cmd("BOARDACCESS 1")
                if member == 1:
                    assert b"Board access fixture 1" in access and b"Access 1 by 1" in access, (
                        access
                    )
                    assert b"Access 1 by 1" in client.cmd("+")
                else:
                    assert (
                        b"Administrator privileges are required." in access
                        and b"fixture" not in access
                    ), access
                log = client.cmd("USERLOG")
                assert b"Event report fixture" in log and f", member {member}".encode() in log, log
                sessions = client.cmd("USERTABLE")
                assert (
                    b"Session report" in sessions and f", member {member} live".encode() in sessions
                ), sessions
                usage = client.cmd("USERSTATS")
                assert f"Usage for {member}: ".encode() in usage and b" logins" in usage, usage
                if member == 1:
                    for command, marker in (
                        ("USERLOG ALL", b"Event "),
                        ("USERTABLE ALL", b"Session "),
                    ):
                        first = client.cmd(command)
                        assert re.search(rb"More fixture [1-9]\d*", first), first
                        next_page = client.cmd("+")
                        entries = rb"(?m)^" + marker + rb"(\d+), member"
                        assert re.search(entries, next_page), next_page
                        assert not (
                            set(re.findall(entries, first)) & set(re.findall(entries, next_page))
                        )
                    assert b"Usage for 0:" in client.cmd("USERSTATS ALL")
                else:
                    for command in ("USERLOG", "USERTABLE", "USERSTATS"):
                        for scope in ("ALL", "1"):
                            denied = client.cmd(f"{command} {scope}")
                            assert b"Administrator privileges are required." in denied, denied
                            assert b"fixture" not in denied and b"Usage for" not in denied, denied


def _check_wwiv_session_pages(terminal):
    # WWIV's L uses today's session page. Ordinary members see their own rows,
    # and SYSOP's L + continues the all-member page.
    from test_wwiv_ui import login as wwiv_login

    wwiv_prompt = b"][Workshop]: "
    with closing(terminal("wwiv")) as server:
        for name in ("viewer", "operator"):
            with closing(Client(server.port)) as client:
                wwiv_login(client, name, wwiv_prompt)
                info = client.cmd("I", wwiv_prompt)
                assert info.index(b"WWIV build Liner notes ") < info.index(b"WWIV terminal ")
                page = client.cmd("L", wwiv_prompt)
                rows = re.findall(
                    rb"(?m)^Today member (\d+) at \d\d:\d\d:\d\d via \w+ for \d+s", page
                )
                if name == "viewer":
                    assert set(rows) == {b"2"}, page
                else:
                    assert len(rows) == 8 and b"2" in rows, page
                    assert b"Today member " in client.cmd("L +", wwiv_prompt)


def _check_erika_visits_and_tour(terminal):
    from test_erika_k_ui import login as erika_login

    with closing(terminal("erika-k")) as server, closing(Client(server.port)) as client:
        _, welcome = erika_login(client, "operator")
        assert re.search(rb"Last visit \d{4}/\d\d/\d\d \d\d:\d\d", welcome), welcome
        assert b"Station bulletin fixture" in welcome, welcome
        page = client.cmd("V", b"MAIN> ")
        assert len(re.findall(rb"(?m)^Visit #\d+ from ", page)) == 8, page
        assert re.search(rb" to - via TELNET", page), page
        assert b"Visit #" in client.cmd("V +", b"MAIN> ")

        client.cmd("ASET 1", b"MAIN> ")
        assert b"Tour Workshop (#1)" in client.cmd("ASET", b"MAIN> ")
        client.cmd("BM", b"BOARD> ")
        assert b"Selected Workshop (#1)" in client.cmd("1", b"BOARD> ")


def _check_ktbbs_terminal_and_counts(terminal):
    with closing(terminal("ktbbs")) as server, closing(Client(server.port)) as client:
        client.until(b"User ID > ")
        client.cmd("viewer", b"Password> ")
        client.cmd(PASSWORD, b"MAIN> ")
        assert b"Station version Liner notes " in client.cmd("Y", b"MAIN> ")
        assert re.search(rb"Terminal en [0-9]+x[0-9]+", client.cmd("#", b"MAIN> "))
        client.cmd("R 1", b"READ> ")
        assert b"Available articles 1" in client.cmd("#", b"READ> ")


def _check_mmm_and_vs_status(terminal):
    for profile, gate, prompt, command, marker in (
        ("mmm", b"LOGIN>> ", b"MAIN>> ", "pfile", b"Used 0 of 10240 bytes"),
        ("vs", b"VS ID> ", b"VS> ", "I", b"VS info fixture Liner notes "),
    ):
        with closing(terminal(profile)) as server, closing(Client(server.port)) as client:
            client.until(gate)
            client.cmd("LOGIN viewer", b"Password> ")
            welcome = client.cmd(PASSWORD, prompt)
            if profile == "mmm":
                assert b"Welcome fixture viewer" in welcome, welcome
            assert marker in client.cmd(command, prompt)
            if profile == "vs":
                assert marker in client.cmd("_", prompt)
                client.cmd("B", b"Tree> ")
                targets = client.cmd("*", b"Tree> ")
                assert targets.count(b"VS target 1: Workshop") == 1, targets


def _check_net_cock_header_and_scan(terminal):
    with closing(terminal("net-cock")) as server, closing(Client(server.port)) as client:
        client.until(b"ID> ")
        client.cmd("LOGIN viewer", b"Password> ")
        client.cmd(PASSWORD, b"Menu> ")
        client.cmd("2", b"Menu> ")
        client.cmd("1", b"Board> ")
        client.cmd("1", b"Read> ")
        header = client.cmd("1", b"Read> ")
        assert (
            b"Header 1: Workshop article by operator" in header and b"A line to save." not in header
        ), header
        client.cmd("Q", b"Menu> ")
        assert b"Mode saved fixture" in client.cmd("MODE COMMAND", b"> ")
        assert b"Mode usage fixture" in client.cmd("MODE", b"> ")
        usage = client.cmd("USTAT", b"> ")
        assert re.search(rb"Account 2 has [1-9]\d* logins", usage), usage
        assert b"NET version fixture Liner notes " in client.cmd("VERSION", b"> ")
        client.cmd("TOPIC -W Literal ${USER_NAME}", b"> ")
        topic = client.cmd("TOPIC ALL", b"> ")
        assert b"Message 1 by viewer: Literal ${USER_NAME}" in topic, topic
        client.cmd("BSET 1 Y", b"> ")
        subscriptions = client.cmd("BSET LIST", b"> ")
        assert subscriptions.index(b"NET subscriptions fixture") < subscriptions.index(
            b"Target 1: Workshop"
        )
        scan = client.cmd("RNALL N", b"> ")
        assert b"Scanning 1/1 #1" in scan and b"A line to save." in scan, scan


def _check_wani_member_session(terminal):
    with closing(terminal("wani-bbs")) as server, closing(Client(server.port)) as client:
        client.until(b"Login> ")
        assert b"Public welcome fixture" in client.cmd("?", b"Login> ")
        client.cmd("login viewer", b"Password> ")
        assert b"Location /> " in client.cmd(PASSWORD, b"/> ")
        client.cmd("signature -e", b"Editor> ")
        client.cmd("U", b"Text> ")
        client.cmd("Signature ${USER_NAME}", b"Text> ")
        client.cmd(".", b"Editor> ")
        saved = client.cmd("W", b"/> ")
        assert b"Signature saved." in saved, saved
        enabled = client.cmd("signature -a", b"/> ")
        assert b"Automatic signature fixture" in enabled and b"Signature ${USER_NAME}" in enabled, (
            enabled
        )
        secret = client.cmd("passwd", b"[]> ")
        assert b"Current fixture []> " in secret and b"viewer" not in secret, secret
        client.cmd(PASSWORD, b"New password> ")
        client.cmd("temporary-value-123", b"Confirm password> ")
        rejected = client.cmd("different-value-456", b"/> ")
        assert b"Change rejected fixture" in rejected and b"different-value-456" not in rejected, (
            rejected
        )
        for old, new in ((PASSWORD, "temporary-value-123"), ("temporary-value-123", PASSWORD)):
            # SessionCore throttles credential changes for one second after login or a change.
            time.sleep(1.1)
            client.cmd("passwd", b"Current fixture []> ")
            client.cmd(old, b"New password> ")
            client.cmd(new, b"Confirm password> ")
            changed = client.cmd(new, b"/> ")
            assert b"Password changed." in changed and new.encode() not in changed, changed
        assert b"Management restricted fixture" in client.cmd("manage", b"/> ")
        client.cmd("b", b"/board> ")
        assert b"Board directory fixture" in client.cmd("?", b"/board> ")
        client.cmd("cd /", b"/> ")
        assert b"Window fixture" in client.cmd("seqset", b"/> ")
        client.cmd("b #1", b"/board/1> ")
        client.cmd("S", b"/board/1> ")
        assert b"Subscribed fixture 1 Workshop" in client.cmd("subscriptions", b"/board/1> ")
        client.cmd("1", b"/board/1 read> ")
        assert b"Saved excerpt fixture" in client.cmd("S", b"/board/1 read> ")
        assert b"Excerpt bytes" in client.cmd("files", b"/board/1 read> ")
        assert b"A line to save." in client.cmd("type", b"/board/1 read> ")


def _check_wani_management_roles(terminal):
    with closing(terminal("wani-bbs")) as server, closing(Client(server.port)) as admin:
        admin.until(b"Login> ")
        admin.cmd("login operator", b"Password> ")
        admin.cmd(PASSWORD, b"/> ")
        management = admin.cmd("manage", b"/system/manage> ")
        assert b"approve USER" in management and b"Location /system/manage> " in management, (
            management
        )
        info = admin.cmd("info 1", b"/system/manage> ")
        assert b"Report " in info and b"Workshop" in info, info

    with closing(terminal("wani-bbs")) as server, closing(Client(server.port)) as delegate:
        delegate.until(b"Login> ")
        delegate.cmd("login delegate", b"Password> ")
        delegate.cmd(PASSWORD, b"/> ")
        delegate.cmd("b #1", b"/board/1> ")
        menu = delegate.cmd("manage", b"/system/manage> ")
        assert b"inspect NOTE" in menu and b"approve USER" not in menu, menu
        denied = delegate.cmd("member 1", b"/system/manage> ")
        assert b"Management command unavailable fixture" in denied and b"Report " not in denied, (
            denied
        )


def check_activity_and_reading(runtime, root):
    board, members, catalog, admins, local = (
        root / name for name in ("board", "members", "catalog", "admins", "local")
    )
    _seed_activity_history(runtime, root, board, members, catalog, admins)
    _write_activity_overrides(local)
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "FIXED",
    ]

    def terminal(ui):
        return Server(
            runtime,
            board,
            members=members,
            catalog=catalog,
            admins=admins,
            menu=True,
            telnet=True,
            language="en",
            options=[*options, "--ui-default", ui, "--ui-allow", ui],
        )

    _check_rtbbs_activity_scopes(terminal)
    _check_wwiv_session_pages(terminal)
    _check_erika_visits_and_tour(terminal)
    _check_ktbbs_terminal_and_counts(terminal)
    _check_mmm_and_vs_status(terminal)
    _check_net_cock_header_and_scan(terminal)
    _check_wani_member_session(terminal)
    _check_wani_management_roles(terminal)


def check_classic_reading_guides(runtime, root):
    board, members, local = (root / name for name in ("notes", "members", "local"))
    assets = {
        "notices/signed-in": "Signed in as ${ITEM_TITLE}",
        "lists/base-note-row": "Note ${ITEM_ID}: ${ITEM_TITLE} (${ROW_REPLIES} replies)",
        "lists/actions-read-article": "Read by number@IF LIST_HAS_MORE@ or next page@ENDIF@",
        "reader/article-heading": "Article ${ITEM_ID} by ${ROW_AUTHOR}: ${ITEM_TITLE}",
        "reader/article-actions": "End of article ${ITEM_ID}",
        "editor/draft-guide": "Draft editing commands",
        "reader/preview-heading": "Preview: ${ITEM_TITLE}",
        "reader/preview-actions": "Back to draft",
    }
    for name, text in assets.items():
        put(local, "ui/rtbbs/en/" + name + ".txt", text + "\n")
    put(
        local,
        "ui/rtbbs/en/messages.txt",
        "GUIDE_RT_RESULT_LIST=Article count: ${LIST_QUERY}\n"
        "GUIDE_RT_RESULT_LIST_ROW=Number ${ITEM_ID}: ${ITEM_TITLE}\n"
        "GUIDE_RT_RESULT_BYE=Signed off\n",
    )
    with (
        closing(Server(runtime, board, members=members)) as server,
        closing(Raw(server.port)) as client,
    ):
        auth(client, "reader", create=True)
        number = post(client, "Title ${ITEM_ID}", "Literal @RESET@ ${ROW_AUTHOR}")
    with (
        closing(
            Server(
                runtime,
                board,
                members=members,
                menu=True,
                telnet=True,
                language="en",
                options=["--display-local-dir", str(local)],
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        client.cmd("LOGIN reader", b"> ")
        assert b"Signed in as reader" in client.cmd(PASSWORD)
        client.cmd("PAGER OFF")
        listing = client.cmd("LIST")
        assert b"Article count: 1" in listing and b"Number 1: Title ${ITEM_ID}" in listing, listing
        assert b"Read by number\r\n" in listing and b"or next page" not in listing, listing
        notes = client.cmd("NOTES")
        assert b"Note 1: Title ${ITEM_ID} (0 replies)" in notes, notes
        article = client.cmd(f"READ {number}")
        assert b"Article 1 by reader: Title ${ITEM_ID}" in article, article
        assert b"Literal @RESET@ ${ROW_AUTHOR}" in article and b"End of article 1" in article, (
            article
        )
        client.cmd("POST Draft title", b"Body > ")
        client.cmd("Unpublished ${ITEM_ID}", b"Body > ")
        preview = client.cmd("/PREVIEW", b"Body > ")
        assert (
            b"Preview: Draft title" in preview
            and b"Unpublished ${ITEM_ID}" in preview
            and b"Back to draft" in preview
        ), preview
        lines = client.cmd("/LINES", b"Body > ")
        assert b"Draft editing commands" in lines, lines
        client.cmd("/CANCEL")
        client.cmd("QUIT", b"Signed off\r\n")
