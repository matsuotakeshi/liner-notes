"""Operator actions, announcements, legacy reports and role visibility."""

from contextlib import closing
from pathlib import Path
import re
import shutil
import subprocess

from display_resource_fixture import PROFILES, PROMPTS, defaults, put
from test_board import Server, post
from test_members import PASSWORD, auth
from test_runtime import Client as Raw
from test_telnet import Client


def _seed_admin_vault(runtime, source, vault):
    source.write_bytes(b"vault menu fixture\n")
    vaultctl = Path(runtime).with_name("vaultctl")
    for args in (
        ("init", vault),
        ("board-set", vault, "-", "all", "member"),
        ("import-in", vault, "-", source, "vault-menu.txt", "old description"),
    ):
        subprocess.run([vaultctl, *args], check=True, capture_output=True)


def _write_admin_overrides(local, prefix):
    put(local, f"{prefix}/lists/admin-connections-heading.txt", "Active circuits\n")
    put(
        local,
        f"{prefix}/lists/admin-connection-row.txt",
        "Circuit ${ADMIN_CONNECTION_ID} ${ADMIN_CONNECTION_LOGIN} ${ADMIN_CONNECTION_TRANSPORT}\n",
    )
    put(local, f"{prefix}/lists/admin-connections-footer.txt", "End circuits\n")
    put(local, f"{prefix}/menus/file-board-guide-edit.txt", "Local board guide editor\n")
    put(local, f"{prefix}/help/admin-connections.txt", "Local connection help\n")
    put(local, f"{prefix}/help/admin-files.txt", "Local vault administrator help\n")
    put(local, f"{prefix}/menus/admin-disconnect-confirm.txt", "Confirm circuit ${ADMIN_TARGET}\n")
    put(
        local,
        f"{prefix}/menus/admin-shutdown-confirm.txt",
        "Confirm shutdown with SHUTDOWN NOW CONFIRM\n",
    )
    put(local, f"{prefix}/menus/article-edit.txt", "Edit article #${ITEM_ID}> ")
    put(local, f"{prefix}/menus/article-title.txt", "Title for #${ITEM_ID}> ")
    put(local, f"{prefix}/menus/article-owner.txt", "Author for #${ITEM_ID}> ")
    put(local, f"{prefix}/menus/article-withdraw.txt", "Withdraw #${ITEM_ID}> ")
    put(
        local,
        f"{prefix}/menus/admin-control-result.txt",
        "@IF ADMIN_DISCONNECTED@Circuit ${ADMIN_TARGET} disconnected\n@ENDIF@"
        "@IF ADMIN_SHUTDOWN_SCHEDULED@Shutdown armed ${ADMIN_TARGET}\n@ENDIF@"
        "@IF ADMIN_SHUTDOWN_CANCELLED@Shutdown cleared\n@ENDIF@",
    )
    put(
        local,
        f"{prefix}/menus/vault-board-settings.txt",
        "Local board ${VAULT_BOARD_PATH}: ${VAULT_BOARD_READ} ${VAULT_BOARD_UPLOAD}\nName ${VAULT_BOARD_NAME}\n",
    )
    put(
        local,
        f"{prefix}/menus/vault-board-options.txt",
        "Local board order ${VAULT_BOARD_ORDER}, keep ${VAULT_BOARD_KEEP}\n",
    )
    put(
        local,
        f"{prefix}/messages.txt",
        "GUIDE_RT_GATHER_EDIT=Fixture Gather edit\nGUIDE_RT_GATHER_INVALID=Fixture invalid line\n"
        "GUIDE_RT_FILE_TEXT_HEADING=Preview ${ITEM_ID} from ${ROW_NUMBER}\n"
        "GUIDE_RT_FILE_DESCRIPTION=Edited fixture ${ITEM_ID}\n"
        "GUIDE_RT_SIGOP_ROW=Assignment ${ITEM_ID}/${ROW_PARENT_ID}\n"
        "GUIDE_RT_ERR_VAULT_SYNTAX=Fixture vault syntax\n",
    )
    put(local, f"{prefix}/reports/member-row.txt", "Member fixture ${ITEM_ID}/${ROW_AUTHOR}\n")
    put(local, f"{prefix}/reports/audit-row.txt", "Audit fixture ${ROW_NUMBER}/${ROW_AUTHOR}\n")
    put(local, f"{prefix}/menus/vault-board-updated.txt", "Local board saved\n")
    put(local, f"{prefix}/menus/vault-new-password.txt", "@CLEAR@Choose a vault password\n")
    put(local, f"{prefix}/menus/vault-password.txt", "Enter the vault password\n")
    put(local, f"{prefix}/menus/transfer-zmodem-ready.txt", "@CLEAR@Local transfer ready\n")


def _write_vault_prompts(local, prefix):
    put(local, f"{prefix}/lists/batch-status.txt", "Queue size ${LIST_ROW_COUNT} (${LIST_QUERY})\n")
    put(
        local,
        f"{prefix}/lists/batch-status-row.txt",
        "${ITEM_ID}@IF ROW_TRANSFER_DONE@ confirmed@ELSE@ pending@ENDIF@\n",
    )
    prompts = {
        "file-action": b"File actions > ",
        "file-description": b"Edit description > ",
        "file-delete": b"Confirm file removal > ",
        "file-batch": b"Batch actions > ",
        "batch-file-id": b"Choose file ID > ",
        "batch-match": b"Choose pattern > ",
        "batch-clear": b"Confirm batch clear > ",
        "batch-copy": b"Copy board > ",
        "vault-prompt": b"Local vault > ",
        "vault-date": b"Choose local date > ",
        "vault-download": b"Choose download > ",
        "vault-upload": b"Describe upload > ",
        "transfer-protocol": b"Choose protocol > ",
        "transfer-filename": b"Upload name > ",
        "transfer-size": b"Upload size > ",
    }
    for name, prompt in prompts.items():
        put(local, f"{prefix}/menus/{name}.txt", prompt)
    return prompts


def _check_destructive_confirmations(admin, member):
    confirmations = (
        ("BOARDDELETE 1", "BOARDDELETE 1 CONFIRM"),
        ("BOARDDELETEALL 1", "BOARDDELETEALL 1 CASCADE CONFIRM"),
        ("DELETEUSER 2", "DELETEUSER 2 CONFIRM"),
        ("REJECT 2", "REJECT 2 CONFIRM"),
        ("DELETEAPPLICATION 2", "DELETEAPPLICATION 2 CONFIRM"),
    )
    for command, expected in confirmations:
        assert expected.encode() in admin.cmd(command)
        assert expected.encode() not in member.cmd(command)
    assert b"RETIRE CONFIRM" in member.cmd("RETIRE")
    assert b"PONG" in member.cmd("PING")
    return confirmations


def _check_cancelled_moderation(admin, article):
    assert b"Moderation fixture" in admin.cmd(f"READ {article}")
    admin.cmd("E", f"Edit article #{article}> ".encode())
    admin.cmd("1", f"Author for #{article}> ".encode())
    admin.cmd("/CANCEL")
    admin.cmd("E", f"Edit article #{article}> ".encode())
    admin.cmd("2", f"Title for #{article}> ".encode())
    admin.cmd("/CANCEL")
    admin.cmd("K", f"Withdraw #{article}> ".encode())
    admin.cmd("N")
    assert b"Moderation fixture" in admin.cmd(f"READ {article}")
    admin.cmd("MENU")


def _check_gather_and_admin_reports(admin, member, article):
    assert b"Fixture Gather edit" in admin.cmd("GATHER", b"Gather > ")
    assert b"Fixture invalid line" in admin.cmd("a" * 71, b"Gather > ")
    admin.cmd("/CANCEL")
    assert b"Fixture vault syntax" in admin.cmd("FILEDELETE x")
    assert b"Member fixture 2/viewer" in admin.cmd("MEMBER 2")
    assert b"Member fixture 2/viewer" in admin.cmd("MEMBERS")
    assert b"Assignment 1/0" in admin.cmd("SIGOPS")
    assert b"Assignment " not in member.cmd("SIGOPS")
    admin.cmd(f"HIDE {article}")
    assert b"/sysmenu" in admin.cmd("AUDIT")
    assert b"Audit fixture" not in member.cmd("AUDIT")
    admin.cmd(f"RESTORE {article}")
    admin.cmd("MENU")


def _check_connection_controls(admin, member):
    report = admin.cmd("CONNECTIONS")
    assert b"Active circuits\r\n" in report and b"End circuits\r\n" in report, report
    assert b" viewer TELNET\r\n" in report and b" sysmenu TELNET\r\n" in report, report
    target = int(re.search(rb"Circuit (\d+) viewer TELNET\r\n", report)[1])
    assert b"Local connection help" in admin.cmd("HELP ADMINCONNECTIONS")
    assert b"Local vault administrator help" in admin.cmd("HELP ADMINFILES")
    assert f"Confirm circuit {target}\r\n".encode() in admin.cmd(f"DISCONNECT {target}")
    assert b"Confirm shutdown with SHUTDOWN NOW CONFIRM" in admin.cmd("SHUTDOWN NOW")
    assert b"PONG" in member.cmd("PING")
    assert b"Confirm circuit" not in member.cmd(f"DISCONNECT {target}")
    assert b"Confirm shutdown" not in member.cmd("SHUTDOWN NOW")
    assert b"Local connection help" not in member.cmd("HELP ADMINCONNECTIONS")
    admin.cmd("SHUTDOWN 90 display-test", b"Shutdown armed 90\r\n")
    admin.until()
    admin.cmd("SHUTDOWN CANCEL", b"Shutdown cleared\r\n")
    admin.until()
    denied = member.cmd("CONNECTIONS")
    assert b"Administrator privileges are required." in denied and b"Circuit " not in denied, (
        denied
    )
    return target


def _check_raw_control_rejections(raw, password, target, confirmations):
    raw.until()
    raw.cmd("RAW", b"RAW\r\n")
    raw.cmd("LOGIN sysmenu", b"PASSWORD\r\n")
    raw.cmd(password, b"LOGGED IN sysmenu\r\n")
    report = raw.cmd("CONNECTIONS", b"END CONNECTIONS\r\n")
    assert b"CONNECTIONS\r\nCONNECTION " in report and b"Active circuits" not in report, report

    assert b"ERR command" in raw.cmd(f"DISCONNECT {target}", b"ERR command\r\n")
    assert b"ERR command" in raw.cmd("SHUTDOWN NOW", b"ERR command\r\n")
    for command, _ in confirmations:
        assert b"ERR command" in raw.cmd(command, b"ERR command\r\n")
    assert b"ERR command" in raw.cmd("RETIRE", b"ERR command\r\n")


def _check_vault_board_settings(admin, raw):
    assert b"Local board saved" in admin.cmd("FILEBOARDOPTIONS -|BOARD 7 13")
    assert b"Local board saved" in admin.cmd("FILEBOARDNAME -|Literal ${USER_NAME}")
    settings = admin.cmd("FILEBOARDINFO -")
    assert b"Local board -: all member\r\n" in settings, settings
    assert (
        b"Name Literal ${USER_NAME}\r\n" in settings
        and b"Local board order 7, keep 13" in settings
    ), settings
    setting = raw.cmd("FILEBOARDINFO -", b"END FILEBOARD\r\n")
    assert b"FILEBOARDSETTING -|all|member\r\n" in setting
    assert b"OPTIONS BOARD 7 13 PASSWORD OFF" in setting and b"Local board " not in setting, (
        setting
    )
    password_screen = admin.cmd("FILEBOARDPASS -", b"Choose a vault password\r\n")
    assert b"\x1b[2J" not in password_screen
    admin.cmd("/CANCEL")
    admin.cmd("FILEUNLOCK -", b"Enter the vault password\r\n")
    admin.cmd("/CANCEL")

    guide = admin.cmd("FILEINFOEDIT -", b"Body > ")
    assert b"Local board guide editor\r\n" in guide, guide
    admin.cmd("/CANCEL")


def _check_vault_actions_and_batch(admin, raw, prompts):
    vault_prompt = prompts["vault-prompt"]
    batch = prompts["file-batch"]
    action = prompts["file-action"]
    admin.cmd("VAULT", vault_prompt)
    assert b"Local board order 7, keep 13" in admin.cmd("I", vault_prompt)
    admin.cmd("N", prompts["vault-date"])
    admin.cmd("/CANCEL", vault_prompt)
    admin.cmd("D", prompts["vault-download"])
    admin.cmd("/CANCEL", vault_prompt)
    admin.cmd("U", prompts["transfer-protocol"])
    admin.cmd("junk", prompts["transfer-protocol"])
    admin.cmd("2", prompts["vault-upload"])
    admin.cmd("description", prompts["transfer-filename"])
    admin.cmd("fixture.txt", prompts["transfer-size"])
    admin.cmd("/CANCEL", vault_prompt)
    admin.cmd("1", action)
    admin.cmd("K", prompts["file-delete"])
    admin.cmd("n", action)
    admin.cmd("E", prompts["file-description"])
    assert b"Edited fixture 1" in admin.cmd("replacement description", action)
    admin.cmd("0", vault_prompt)
    admin.cmd("B", batch)
    admin.cmd("1", prompts["batch-file-id"])
    status = admin.cmd("1", batch)
    assert b"Queue size 1 (1)\r\n" in status and b"1 pending\r\n" in status, status
    admin.cmd("C", prompts["batch-clear"])
    admin.cmd("n", batch)
    admin.cmd("2", prompts["batch-file-id"])
    admin.cmd("1", batch)
    admin.cmd("3", prompts["batch-match"])
    admin.cmd("*.txt", batch)
    admin.cmd("M", prompts["batch-copy"])
    admin.cmd("/CANCEL", vault_prompt)
    detail = raw.cmd("FILE 1", b"replacement description")
    assert b"vault-menu.txt" in detail, detail
    admin.cmd("0")
    admin.cmd("FILEASCII 1 ON")
    preview = admin.cmd("FILETYPE 1 6")
    assert b"Preview 1 from 6\r\nmenu fixture" in preview, preview


def _disconnect_member_and_start_transfer(admin, member, target):
    confirmed = admin.cmd(f"DISCONNECT {target} CONFIRM")
    assert f"Circuit {target} disconnected\r\n".encode() in confirmed, confirmed
    while member.sock.recv(4096):
        pass
    transfer = admin.cmd("ZUPLOAD", b"Local transfer ready\r\n")
    assert b"\x1b[2J" not in transfer, transfer


def check_admin_display(runtime, root):
    board, members, admins = (root / name for name in ("board", "members", "admins"))
    vault, source = root / "vault", root / "payload"
    _seed_admin_vault(runtime, source, vault)
    password = "rtbbs-admin-display-7401"
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("sysmenu", "viewer"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True, password=password)
                if name == "sysmenu":
                    article = post(
                        client, "Moderation fixture", "This article must survive cancellation."
                    )
    put(root, "admins", "1\n")

    local = root / "local"
    prefix = "ui/rtbbs/en"
    _write_admin_overrides(local, prefix)
    helper = root / "transfer-helper"
    put(root, helper.name, "#!/bin/sh\nexec sleep 30\n")
    helper.chmod(0o700)
    prompts = _write_vault_prompts(local, prefix)
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local), "--display-ansi"]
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
                zhelper=helper,
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as admin,
        closing(Client(server.port)) as member,
        closing(Client(server.port)) as raw,
    ):
        for client, name in ((admin, "sysmenu"), (member, "viewer")):
            client.until()
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(password)
        confirmations = _check_destructive_confirmations(admin, member)
        _check_cancelled_moderation(admin, article)
        _check_gather_and_admin_reports(admin, member, article)
        target = _check_connection_controls(admin, member)
        _check_raw_control_rejections(raw, password, target, confirmations)
        _check_vault_board_settings(admin, raw)
        _check_vault_actions_and_batch(admin, raw, prompts)
        _disconnect_member_and_start_transfer(admin, member, target)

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
                language="ja",
                options=["--display-dir", str(defaults)],
            )
        ) as server,
        closing(Client(server.port)) as admin,
    ):
        admin.until()
        admin.cmd("LOGIN sysmenu", b"> ")
        admin.cmd(password)
        admin.cmd("LANG ja")
        vault_menu = admin.cmd("VAULT", b" > ")
        assert "保管庫".encode() in vault_menu, vault_menu
        menu = admin.cmd("B", b" > ")
        assert "BATCH 1:追加".encode() in menu, menu


def check_admin_broadcasts(runtime, root):
    local, board, members, admins = (
        root / name for name in ("local", "board", "members", "admins")
    )
    put(root, "admins", "1\n")
    put(
        local,
        "common/en/messages.txt",
        "GUIDE_ADMIN_NOTICE=Bulletin ${UI_NAME}: ${NOTICE_TEXT}\n"
        "GUIDE_SHUTDOWN_NOTICE=${NOTICE_TEXT} in ${NOTICE_SECONDS} seconds\n"
        "GUIDE_SHUTDOWN_CANCELLED=Schedule cleared ${UI_NAME}\n",
    )
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("operator", "reader"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True)
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        ",".join(PROFILES),
    ]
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
        closing(Client(server.port)) as operator,
        closing(Client(server.port)) as reader,
    ):
        for client, name in ((operator, "operator"), (reader, "reader")):
            client.until()
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(PASSWORD)
        for name, prompt in zip(PROFILES, PROMPTS):
            if name != "rtbbs":
                reader.cmd("UI " + name, b"UI preference saved.")
                reader.until(prompt)
            operator.cmd("ANNOUNCE literal-${NOTICE_SECONDS}")
            reader.until(f"Bulletin {name}: literal-${{NOTICE_SECONDS}}\r\n".encode())
            operator.cmd("SHUTDOWN 90 maintenance")
            reader.until(b"maintenance in 90 seconds\r\n")
            operator.cmd("SHUTDOWN CANCEL")
            reader.until(f"Schedule cleared {name}\r\n".encode())
    print(
        "PASS: authorized broadcasts, scheduled shutdown and cancellation across ten terminal UIs"
    )


def _customize_stock_settings(stock, lang):
    catalog = stock / f"common/{lang}/messages.txt"
    text = catalog.read_text(encoding="utf-8")
    for key, value in (
        ("THEME_LIST", "Color choices"),
        ("THEME_ERROR", "Unknown color"),
        ("LANGUAGE_LIST", "Locales ${LANGUAGE_LIST}"),
    ):
        text, changes = re.subn(rf"^{key}=.*$", f"{key}={value} {lang}", text, flags=re.M)
        assert changes == 1, (key, lang)
    catalog.write_text(text, encoding="utf-8")


def _check_installed_settings_across_profiles(client, lang):
    client.until()
    client.send(f"REGISTER visitor\r\n{PASSWORD}\r\n".encode())
    client.until()
    assert f"Locales ja en {lang}".encode() in client.cmd("LANG LIST")
    for name, prompt in zip(PROFILES, PROMPTS):
        if name != "rtbbs":
            client.cmd(
                f"UI {name}",
                (
                    "UIの希望設定を保存しました。"
                    if lang == "ja"
                    else "UI preference saved."
                ).encode(),
            )
            client.until(prompt)
        assert f"Color choices {lang}".encode() in client.cmd("THEME LIST", prompt), name
        assert f"Unknown color {lang}".encode() in client.cmd("THEME unknown", prompt), name
        if name == "mmm":
            client.cmd("term", b"TERM>> ")
            assert f"Locales ja en {lang}".encode() in client.cmd("lang list", b"TERM>> ")
            client.cmd(".", prompt)


def _check_legacy_role_guides(server):
    for name in ("operator", "delegate", "reader"):
        with closing(Client(server.port)) as client:
            guest = client.until()
            assert b"Operator guide" not in guest and b"Moderator guide" not in guest
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(PASSWORD)
            menu = client.cmd("?")
            start = menu.index(b"Start ${USER_NAME}")
            end = menu.index(b"Finish", start)
            assert menu.count(b"Operator guide") == (name == "operator"), (name, menu)
            assert menu.count(b"Moderator guide") == (name == "delegate"), (name, menu)
            if name != "reader":
                assert b"guide" in menu[start:end], menu


def check_stock_settings_and_role_guides(runtime, root):
    # Relocate the executable beside an installed stock tree. Exercise the path
    # without --display-dir, which previously ignored the settings catalog.
    installed = root / "bin" / Path(runtime).name
    installed.parent.mkdir()
    shutil.copy2(runtime, installed)
    stock = root / "share/liner-notes/display"
    shutil.copytree(defaults, stock)
    for lang in ("ja", "en"):
        _customize_stock_settings(stock, lang)
        board, members = root / ("board-" + lang), root / ("members-" + lang)
        options = ["--ui-policy", "ALL", "--ui-allow", ",".join(PROFILES)]
        with (
            closing(
                Server(
                    str(installed),
                    board,
                    members=members,
                    telnet=True,
                    menu=True,
                    language=lang,
                    options=options,
                )
            ) as server,
            closing(Client(server.port)) as client,
        ):
            _check_installed_settings_across_profiles(client, lang)

    board, members, admins = root / "roles", root / "accounts", root / "admins"
    put(root, "admins", "1\n")
    with closing(Server(runtime, board, members=members, language="en")) as seed:
        for name in ("operator", "delegate", "reader"):
            with closing(Raw(seed.port)) as client:
                auth(client, name, create=True)
    with closing(Server(runtime, board, members=members, admins=admins, language="en")) as seed:
        with closing(Raw(seed.port)) as client:
            auth(client, "operator")
            client.send(b"SIGOP 1 2\n")
            client.expect(b"SIGOP SET 1 2")
    legacy = root / "legacy"
    for lang in ("en", "ja"):
        put(legacy, lang + ".txt", "Start ${USER_NAME}\n[ADMIN_MENU]\nFinish\n[ADMIN_MENU]\n")
    put(stock, "ui/rtbbs/en/menus/login-admin.txt", "Operator guide\n")
    put(stock, "ui/rtbbs/en/menus/sigop-hint.txt", "Moderator guide\n")
    with closing(
        Server(
            str(installed),
            board,
            members=members,
            admins=admins,
            menu_dir=legacy,
            telnet=True,
            menu=True,
            language="en",
        )
    ) as server:
        _check_legacy_role_guides(server)


def _configure_legacy_report_files(stock, directory, missing):
    if missing:
        # Remove every fallback for the row, leaving a valid heading/footer.
        for row in stock.glob("**/lists/admin-connection-row.txt"):
            row.unlink()
        for file in (
            "reader/board-options.txt",
            "reader/board-settings.txt",
            "notices/member-rights.txt",
        ):
            (stock / directory / file).unlink()
    else:
        put(
            stock,
            "common/en/lists/admin-connection-row.txt",
            "Circuit ${ADMIN_CONNECTION_ID} ${ADMIN_CONNECTION_LOGIN}\n",
        )
        put(
            stock,
            directory + "/reader/board-options.txt",
            "Policy ${ITEM_ID}: ${BOARD_ORDER} ${BOARD_MAX_ARTICLES} ${BOARD_MAX_BYTES} ${BOARD_LOG_KEEP} "
            "@IF BOARD_MENU@menu@ELSE@board@ENDIF@ @IF BOARD_PASSWORD_SET@locked@ELSE@open@ENDIF@\n",
        )


def _check_legacy_report_visibility(admin, reader, missing, notice):
    report = admin.cmd("CONNECTIONS")
    policy = admin.cmd("BOARDOPTIONS 1")
    info = admin.cmd("BOARDINFO 1")
    rights = admin.cmd("RIGHTS 2")
    if missing:
        assert all(notice in page for page in (report, policy, info, rights)), (
            report,
            policy,
            info,
            rights,
        )
        assert b"All connections" not in report and b"CONNECTION " not in report, report
        assert b"Board options:" not in policy and b"Member 2: level" not in rights
    else:
        assert (
            b"All connections" in report and b"Circuit " in report and b" reader" in report
        ), report
        assert re.search(rb"Policy 1: [0-9]+ [0-9]+ [0-9]+ [0-9]+ board open", policy), (
            policy
        )
        assert (
            b"ID|parent|read|write|title|description" in info
            and b"1|0|" in info
            and b"Member 2:" in rights
        ), (info, rights)
    assert b"Circuit " not in reader.cmd("CONNECTIONS")
    assert b"Policy 1:" not in reader.cmd("BOARDOPTIONS 1")


def check_legacy_admin_reports(runtime, root):
    exe = root / "bin" / Path(runtime).name
    exe.parent.mkdir()
    shutil.copy2(runtime, exe)
    stock = root / "share/liner-notes/display"
    shutil.copytree(defaults, stock)
    board, members, admins = root / "board", root / "members", root / "admins"
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("operator", "reader"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True)
    put(root, "admins", "1\n")
    notice = b"Liner notes BBS: menu file unavailable"
    directory = "ui/rtbbs/en"
    for missing in (False, True):
        _configure_legacy_report_files(stock, directory, missing)
        with (
            closing(
                Server(
                    str(exe),
                    board,
                    members=members,
                    admins=admins,
                    menu=True,
                    telnet=True,
                    language="en",
                )
            ) as server,
            closing(Client(server.port)) as admin,
            closing(Client(server.port)) as reader,
        ):
            for client, name in ((admin, "operator"), (reader, "reader")):
                client.until()
                client.cmd("LOGIN " + name, b"> ")
                client.cmd(PASSWORD)
            _check_legacy_report_visibility(admin, reader, missing, notice)
        with (
            closing(Server(str(exe), board, members=members, admins=admins)) as server,
            closing(Raw(server.port)) as raw,
        ):
            auth(raw, "operator")
            raw.send(b"BOARDOPTIONS 1\n")
            assert raw.line().startswith(b"BOARDOPTIONS 1 BOARD ORDER ")


def _write_category_and_history_overrides(local):
    put(
        local,
        "ui/net-cock/en/menus/main.txt",
        "Chat ${NET_CHAT}; Join ${NET_JOIN}; Off ${NET_OFF}\n",
    )
    put(
        local,
        "ui/net-cock/en/menus/category-boards.txt",
        "${NET_RNALL}. Continuous mode\n${NET_BREAD}. Choose board\n0. Back\n",
    )
    put(local, "ui/rtbbs/en/reports/board-history-heading.txt", "Settings journal fixture\n")
    put(
        local,
        "ui/rtbbs/en/reports/board-history-row.txt",
        "#${ITEM_ID} by ${ROW_PARENT_ID} ${ROW_DATE} ${ROW_DESCRIPTION}\n",
    )
    put(
        local,
        "ui/rtbbs/en/reports/board-history-footer.txt",
        "@IF LIST_HAS_MORE@Continue ${LIST_NEXT}@ELSE@Journal end@ENDIF@\n",
    )


def _check_numbered_categories(server):
    for name, chat, join, off in (("operator", 6, 7, 9), ("viewer", 4, 5, 6)):
        with closing(Client(server.port)) as client:
            client.until(b"ID> ")
            assert b"NET-COCK | Sign in" in client.cmd("?", b"ID> ")
            client.cmd("LOGIN " + name, b"Password> ")
            client.cmd(PASSWORD, b"Menu> ")
            assert f"Chat {chat}; Join {join}; Off {off}".encode() in client.cmd("?", b"Menu> ")
            for number, entry in (
                (1, b"3.  IDLIST"),
                (2, b"6. Continuous mode"),
                (3, b"4.  MBSET"),
                (chat, b"2.  LLIST"),
                (join, b"2.  NEWMEM"),
            ):
                category = client.cmd(str(number), b"Menu> ")
                assert entry in category, (name, number, category)
                if number == 2:
                    assert category.index(b"6. Continuous mode") < category.index(
                        b"1. Choose board"
                    )
                    client.cmd("1", b"Board> ")
                    client.cmd("Q", b"Menu> ")
                    client.cmd("2", b"Menu> ")
                client.cmd("0", b"Menu> ")


def _seed_board_changes_and_check_raw(raw):
    auth(raw, "operator")
    for change in range(1, 10):
        raw.send(f"BOARDSET 2|1|all|member|Review {change}|Fixture\n".encode())
        raw.expect(b"BOARD UPDATED 2")
    raw.send(b"BOARDLOG\n")
    raw.expect(b"BOARDLOG")
    rows = [raw.line() for _ in range(8)]
    assert rows[0].startswith(b"BOARDCHANGE 9 1 ") and rows[0].endswith(b"Review 9|Fixture"), (
        rows
    )
    raw.expect(b"END NEXT 2")


def _check_board_history_roles(server):
    for name in ("operator", "viewer"):
        with closing(Client(server.port)) as client:
            client.until()
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(PASSWORD)
            journal = client.cmd("BOARDLOG")
            if name == "operator":
                assert (
                    b"Settings journal fixture" in journal and b"Review 9|Fixture" in journal
                ), journal
                assert b"Continue 2" in journal and b"Review 1|Fixture" not in journal, journal
                rest = client.cmd("+")
                assert b"Review 1|Fixture" in rest and b"Journal end" in rest, rest
            else:
                assert b"Administrator privileges are required." in journal, journal
                assert (
                    b"Settings journal fixture" not in journal and b"Review" not in journal
                ), journal


def check_numbered_categories_and_reports(runtime, root):
    board, members, admins, local = (
        root / name for name in ("board", "members", "admins", "local")
    )
    with closing(Server(runtime, board, members=members)) as server:
        for name in ("operator", "viewer"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True)
    put(root, "admins", "1\n")
    _write_category_and_history_overrides(local)
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--ui-policy",
        "FIXED",
        "--ui-default",
    ]
    with closing(
        Server(
            runtime,
            board,
            members=members,
            admins=admins,
            menu=True,
            telnet=True,
            language="en",
            options=[*options, "net-cock", "--ui-allow", "net-cock"],
        )
    ) as server:
        _check_numbered_categories(server)

    with (
        closing(Server(runtime, board, members=members, admins=admins)) as server,
        closing(Raw(server.port)) as raw,
    ):
        _seed_board_changes_and_check_raw(raw)

    with closing(
        Server(
            runtime,
            board,
            members=members,
            admins=admins,
            menu=True,
            telnet=True,
            language="en",
            options=[*options, "rtbbs", "--ui-allow", "rtbbs"],
        )
    ) as server:
        _check_board_history_roles(server)
