"""Standard menus, submenus, themes, panels and missing files."""

from contextlib import closing
import os
from pathlib import Path
import re
import subprocess
import time

from display_resource_fixture import PROFILES, PROMPTS, connect, defaults, put, validate
from test_board import Server, post
from test_mail import send as send_mail
from test_members import PASSWORD, auth
from test_runtime import Client as Raw
from test_telnet import Client
from terminal_screen_fixture import HEADINGS, PREFERENCE_SAVED, cell_count, resize


# Commands and markers are clients' existing routes, including NET-COCK's numbered
# member menu and profiles that render their service menu only on a help request.
SUBMENUS = {
    "mmm": (
        ("mail", b"MAIL>> ", ".", "MMM / Mail", "MMM / メール", "killmail ID confirm"),
        ("filer", b"FILER>> ", ".", "MMM / File library", "MMM / ファイル保管庫", "putbatch"),
        (
            "term",
            b"TERM>> ",
            ".",
            "MMM / Terminal settings",
            "MMM / 通信環境設定",
            "privacy FIELD MODE",
        ),
    ),
    "mash": (
        ("1", b"MAIL>> ", ".", "MASH | Mail", "MASH | メール", "killmail ID confirm"),
        (
            "5",
            b"FILER>> ",
            ".",
            "MASH | File library",
            "MASH | ファイル保管庫",
            "put [description]",
        ),
        ("3", b"TERM>> ", ".", "MASH | Personal settings", "MASH | 個人設定", "ingroup GROUP"),
    ),
    "ktbbs": (
        ("M", b"MAIL> ", "0", "KTBBS | Mail", "KTBBS | メール", "I #"),
        ("F -", b"FILE> ", "0", "KTBBS | Files", "KTBBS | ファイル", "XMODEM"),
        ("I", b"INSTALL> ", "0", "KTBBS | Terminal", "KTBBS | 端末設定", "pager on|off"),
    ),
    "big-model": (
        ("M", b"MAIL> ", "0", "BIG-Model | Mailbox", "BIG-Model | メールボックス", "K NUM confirm"),
        (
            "P",
            b"FILES> ",
            "0",
            "BIG-Model | Program library",
            "BIG-Model | ファイル保管庫",
            "U [DESC]",
        ),
        (
            "U",
            b"SETUP> ",
            "0",
            "BIG-Model | Terminal settings",
            "BIG-Model | 端末環境設定",
            "10 PROTOCOL",
        ),
    ),
    "wani-bbs": (
        (
            "mail",
            b"/system/mail> ",
            "cd /",
            "WANI-BBS | /system/mail",
            "WANI-BBS | /system/mail",
            "D ID confirm",
        ),
        (
            "cd /pool/UTILITY",
            b"/pool/UTILITY> ",
            "cd /",
            "WANI-BBS | /pool",
            "WANI-BBS | /pool",
            "w DESC",
        ),
        ("s", b"/system> ", "cd /", "WANI-BBS | /system", "WANI-BBS | /system", "subscriptions"),
    ),
    "net-cock": (
        ("MREAD", b"Mail> ", "Q", "NET-COCK | Mail board", "NET-COCK | メールボード", "P / F"),
        ("PDS", b"PDS> ", "Q", "NET-COCK | Program board", "NET-COCK | プログラムボード", "Z [ID]"),
        ("1", b"Menu> ", "0", "Member", "会員", "6.  PASS"),
    ),
    "vs": (
        ("M", b"Mail> ", "Q", "VS | Mailbox", "VS | メールボックス", "R [ID]"),
        ("F", b"Files> ", "Q", "VS | File board", "VS | ファイルボード", "CD path"),
        ("U", b"User> ", "Q", "VS | User settings", "VS | ユーザー設定", "T ON|OFF"),
    ),
    "wwiv": (
        ("M", b"Mail: ", "Q", "WWIV | Incoming mail", "WWIV | 受信メール", "A"),
        ("T", b"(0)-(/): ", "Q", "WWIV / Liner Notes  [PDS]", "WWIV / Liner Notes  [PDS]", "X"),
        (
            "D",
            b"TERM>> ",
            "Q",
            "WWIV | Terminal and environment",
            "WWIV | 端末・利用環境",
            "SCANSET RESET",
        ),
    ),
    "erika-k": (
        ("MAIL", b"MAIL> ", "/", "Electronic mail", "電子メール", "MX / UNREAD"),
        ("FJ UTILITY", b"FILE> ", "/", "File library", "ファイル保管庫", "FJ PATH"),
        ("MODE", b"MODE> ", "/", "Terminal / account settings", "端末／会員設定", "PAGER ON|OFF"),
    ),
}


def _check_vs_selected_mail(client, prompt, body, language, mail_id):
    withdrawal = "Confirm withdrawal" if language == "en" else "取り消し確認"
    assert withdrawal not in body, body
    selected = client.cmd(f"R {mail_id}", prompt)
    assert b"Body from fixture" in selected, selected
    reader = client.cmd("?", prompt).decode("utf-8")
    assert withdrawal in reader, reader


def _check_wwiv_batch_menu(client, prompt, body, language, admin, binary):
    assert ("U [description]" in body) == binary and ("R ID " in body) == admin, body
    batch = client.cmd("X", b"Batch: ").decode("utf-8")
    assert ("WWIV | Batch transfer" if language == "en" else "WWIV | バッチ転送") in batch, batch
    assert ("PROTOCOL name" in batch) == binary and "Q " in batch, batch
    client.cmd("Q", prompt)


def _read_submenu(client, name, screen, command, prompt):
    try:
        client.cmd(command, prompt)
        return client.cmd("?", prompt).decode("utf-8")
    except TimeoutError as error:
        raise AssertionError(
            f"{name} {screen} menu did not reach {prompt!r} after {command!r}"
        ) from error


def _check_file_submenu(client, name, prompt, body, language, *, admin, binary):
    if name in ("wani-bbs", "erika-k"):
        assert ("Path  " if language == "en" else "現在地  ") + "UTILITY" in body, body
    elif name == "vs":
        assert ("ZD " in body) == binary, body
    elif name == "wwiv":
        _check_wwiv_batch_menu(client, prompt, body, language, admin, binary)


def _check_wwiv_sent_mail(client, main):
    client.cmd("K", b"Sent mail: ")
    sent = client.cmd("?", b"Sent mail: ").decode("utf-8")
    assert "K ID " in sent and "E [ID]" not in sent, sent
    client.cmd("Q", main)


def check_submenus(client, name, main, language, width, admin, binary, mail_id):
    for screen, (command, prompt, back, en, ja, key) in zip(
        ("mail", "files", "settings"), SUBMENUS[name]
    ):
        body = _read_submenu(client, name, screen, command, prompt)
        assert (en if language == "en" else ja) in body and key in body, (name, screen, body)
        assert "@IF" not in body and "@COL" not in body, (name, screen, body)
        assert all(cell_count(line) <= width for line in body.splitlines()), (name, width, body)
        if screen == "files":
            _check_file_submenu(client, name, prompt, body, language, admin=admin, binary=binary)
        elif name == "wani-bbs" and screen == "settings":
            assert ("  manage " in body) == admin, body
        elif name == "vs" and screen == "mail":
            _check_vs_selected_mail(client, prompt, body, language, mail_id)
        client.cmd(back, main)
    if name == "wwiv":
        _check_wwiv_sent_mail(client, main)


def _write_theme_overrides(local):
    put(local, "themes/default/palette.txt", "TITLE=35\n")
    put(local, "themes/contrast/palette.txt", "TITLE=92\n")
    put(local, "languages.txt", "de-AT\n")
    put(
        local,
        "common/de/messages.txt",
        "LANGUAGE_CHANGED=Locale ${LANGUAGE}\nLANGUAGE_SAVED=Saved locale ${SAVED_LANGUAGE}\n"
        "ERROR_ADMIN=Administrator access denied by Core\nTHEME_SELECTED=Palette ${THEME}\n",
    )
    put(
        local,
        "ui/rtbbs/en/menus/main.txt",
        "@STYLE TITLE@Styled main@RESET@ @FG:RED@Literal red@RESET@\n",
    )
    put(
        local,
        "ui/rtbbs/de/menus/main.txt",
        "@STYLE TITLE@Deutsches Menue@RESET@ @FG:RED@Literal red@RESET@\n",
    )
    for topic in ("members", "boards", "storage"):
        put(local, f"ui/rtbbs/en/help/admin-{topic}.txt", f"Operator help {topic}\n")


def _write_submenu_overrides(local):
    put(local, "ui/wani-bbs/en/help/traversal.txt", "Local traversal instructions\n")
    put(local, "ui/wani-bbs/en/help/topic.txt", "Local topic help\n")
    put(local, "ui/wani-bbs/en/menus/topic-text.txt", "Local topic text> ")
    put(local, "ui/wani-bbs/en/lists/topic-row.txt", "Notice ${ITEM_ID}: ${ROW_AUTHOR}\n")
    put(
        local,
        "ui/vs/en/reader/article-header.txt",
        "Article fixture #${ITEM_ID} by ${ROW_AUTHOR}\n",
    )
    put(local, "ui/vs/en/notices/news-pointer.txt", "Pointer fixture ${SEQUENCE_AT}\n")
    put(
        local,
        "ui/vs/en/menus/news-reader.txt",
        "Local news @IF NEWS_SELECT_BOARD@board@ELSE@reader@ENDIF@\n"
        "@IF NEWS_CAN_RESPOND@Local response options\n@ENDIF@",
    )
    put(
        local,
        "ui/vs/en/notices/scan-start.txt",
        "@IF SCAN_AUTOMATIC@Continuous@ELSE@Manual@ENDIF@ fixture: ${CURRENT_BOARD}\n",
    )
    put(
        local,
        "ui/vs/en/menus/news-order.txt",
        "@IF IS_RELATED@Related news@ELSE@Numbered news@ENDIF@\n",
    )
    put(
        local,
        "ui/mmm/en/menus/management.txt",
        "Local management\n@IF IS_ADMIN@Local member administration\n@ENDIF@",
    )
    put(
        local,
        "ui/vs/en/menus/news-pointer.txt",
        "Local pointer @IF READ_HAS_SCOPE@#${READ_SCOPE_BOARD}@ELSE@all boards@ENDIF@\n",
    )
    for resource, prompt in (
        ("read-start-prompt", "Local read ID> "),
        ("reader-prompt", "Local article> "),
        ("editor-prompt", "Local editor> "),
        ("editor-confirm-prompt", "Local submit> "),
    ):
        put(local, f"ui/vs/en/menus/{resource}.txt", prompt)
    put(local, "ui/vs/en/menus/editor.txt", "Local editor commands\n")
    put(local, "ui/vs/en/menus/editor-confirm.txt", "Local edit confirmation\n")


def _check_independent_palettes(admin, reader):
    menu = admin.cmd("MENU")
    assert b"\x1b[92mStyled main\x1b[0m" in menu and b"\x1b[31mLiteral red\x1b[0m" in menu, menu
    assert b"THEME LIST default contrast monochrome" in admin.cmd("THEME LIST")
    assert b"THEME LIST default contrast monochrome" in admin.cmd("ThEmE   LIST")
    assert b"UTF-8" in admin.cmd("ChArSeT   LIST")
    assert b"THEME LIST default contrast monochrome" not in admin.cmd("THEMES LIST")
    for topic in ("members", "boards", "storage"):
        assert f"Operator help {topic}\r\n".encode() in admin.cmd("HELP ADMIN" + topic.upper())
    assert b"Operator help" not in reader.cmd("HELP ADMINMEMBERS")
    assert b"Locale de-AT" in reader.cmd("LANG de-AT")
    assert b"Administrator access denied by Core" in reader.cmd("HELP ADMINMEMBERS")
    assert b"Saved locale de-AT" in reader.cmd("LANG SAVE")
    assert b"Palette monochrome" in reader.cmd("THEME monochrome")
    menu = reader.cmd("MENU")
    assert b"Deutsches Menue" in menu and b"Literal red" in menu and b"\x1b[" not in menu, menu
    assert b"UTF-8" in reader.cmd("CHARSET")
    assert b"Unsupported theme" in reader.cmd("THEME ../contrast")
    assert b"Palette monochrome" in reader.cmd("THEME")
    assert b"Palette default" in reader.cmd("THEME default")
    assert b"Palette monochrome" in reader.cmd("tHeMe   monochrome")
    assert b"Palette default" in reader.cmd("theme default")
    menu = reader.cmd("MENU")
    assert b"\x1b[35mDeutsches Menue\x1b[0m" in menu, menu
    assert b"\x1b[92mStyled main\x1b[0m" in admin.cmd("MENU")


def _check_mmm_management_access(admin, reader):
    admin.cmd("UI mmm", b"UI preference saved.")
    admin.until(b"MAIN>> ")
    rejected = admin.cmd("LN MANAGE extra", b"MAIN>> ")
    assert b"Local management" not in rejected and b"Local member administration" not in rejected
    admin_view = admin.cmd("LN MANAGE", b"MANAGE>> ")
    assert b"Local management" in admin_view and b"Local member administration" in admin_view, (
        admin_view
    )
    admin.cmd(".", b"MAIN>> ")
    assert b"Local management" in admin.cmd("lN   MaNaGe", b"MANAGE>> ")
    admin.cmd(".", b"MAIN>> ")
    reader.cmd("UI mmm", b"UI preference saved.")
    reader.until(b"MAIN>> ")
    denied = reader.cmd("LN MANAGE", b"MAIN>> ")
    assert b"Local management" not in denied and b"Local member administration" not in denied, (
        denied
    )


def _check_wani_topic_input(admin):
    admin.cmd("UI wani-bbs", b"UI preference saved.")
    wani = b"/> "
    moved = admin.until(wani)
    assert b"\x1b[92m" in moved or b"\x1b[92m" in admin.cmd("?", wani)
    assert b"Local traversal instructions" in admin.cmd("help read", wani)
    assert b"Local topic help" in admin.cmd("help topic", wani)
    admin.cmd("topic -w", b"Local topic text> ")
    admin.cmd("THEME monochrome", wani)
    display = admin.cmd("topic all", wani)
    assert b"Notice " in display and b"operator" in display and b"THEME monochrome" in display, (
        display
    )
    assert b"THEME contrast" in admin.cmd("THEME", wani)


def _check_vs_news_and_editor(admin):
    admin.cmd("UI vs", b"UI preference saved.")
    main = b"VS> "
    admin.until(main)
    # VS keeps the active timestamp second outside the news snapshot.
    time.sleep(1)
    start = admin.cmd("N", b"News board> ")
    assert b"Manual fixture: " in start, start
    assert (
        b"Local news board" in start
        and b"Numbered news" in start
        and b"Local response options" not in start
    ), start
    opened = admin.cmd("", b"News> ")
    assert b"Article fixture #1 by " in opened and b"News body" in opened, opened
    help_screen = admin.cmd("H", b"News> ")
    assert b"Local news reader" in help_screen and b"Local response options" in help_screen, (
        help_screen
    )
    admin.cmd("Q", main)
    assert b"Local pointer all boards" in admin.cmd("P", b"Pointer> ")
    assert b"Pointer fixture " in admin.cmd("#", b"Pointer> ")
    admin.cmd("Q", main)
    admin.cmd("B #1", b"Message> ")
    assert b"Local pointer #1" in admin.cmd("P", b"Pointer> ")
    admin.cmd("Q", b"Message> ")
    admin.cmd("R", b"Local read ID> ")
    assert b"News body" in admin.cmd("1", b"Local article> ")
    admin.cmd("Q", b"Message> ")
    admin.cmd("D;W;#1;Discarded editor fixture;Y", b"Text> ")
    assert b"Local editor commands" in admin.cmd("/H", b"Text> ")
    assert b"Local edit confirmation" in admin.cmd("//", b"Local submit> ")
    admin.cmd("N", b"Message> ")
    assert b"Discarded editor fixture" not in admin.cmd("L", b"Message> ")


def _check_plain_and_invalid_themes(runtime, base, local):
    # With ANSI disabled the same station theme must leave the title readable and plain.
    start = connect(
        runtime, [*base, "--display-theme", "contrast", "--menu", "--telnet", "--lang", "en"]
    )
    assert b"Styled main" in start and b"\x1b[" not in start, start
    invalid = validate(runtime, [*base, "--display-theme", "../default"])
    assert invalid.returncode == 2 and b"invalid --display-theme" in invalid.stderr, invalid
    put(local, "themes/contrast/palette.txt", "TITLE=92\nTITLE=36\n")
    invalid = validate(runtime, base)
    assert invalid.returncode == 2 and b"palette.txt:2: duplicate" in invalid.stderr, invalid
    put(local, "themes/contrast/palette.txt", "TITLE=52\n")
    invalid = validate(runtime, base)
    assert invalid.returncode == 2 and b"palette.txt:1: expected foreground" in invalid.stderr, (
        invalid
    )


def check_themes_and_submenus(runtime, root):
    notes, members, admins = (root / name for name in ("notes", "members", "admins"))
    password = "display-theme-fixture-4169"
    with closing(Server(runtime, notes, members=members)) as server:
        for name in ("operator", "reader"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True, password=password)
                if name == "operator":
                    post(client, "News fixture", "News body")
    put(root, admins.name, "1\n")

    local = root / "local"
    _write_theme_overrides(local)
    _write_submenu_overrides(local)
    base = ["--display-dir", str(defaults), "--display-local-dir", str(local)]
    options = [
        *base,
        "--display-ansi",
        "--display-theme",
        "contrast",
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        "rtbbs,mmm,wani-bbs,vs",
    ]
    with (
        closing(
            Server(
                runtime,
                notes,
                members=members,
                admins=admins,
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as admin,
        closing(Client(server.port)) as reader,
    ):
        for client, name in ((admin, "operator"), (reader, "reader")):
            client.until()
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(password)
        _check_independent_palettes(admin, reader)

        _check_mmm_management_access(admin, reader)

        _check_wani_topic_input(admin)

        _check_vs_news_and_editor(admin)

    _check_plain_and_invalid_themes(runtime, base, local)


def check_saved_theme(runtime, root):
    notes, members = root / "notes", root / "members"
    password = "display-theme-fixture-9682"
    with closing(Server(runtime, notes, members=members)) as server:
        for name in ("palette", "other"):
            with closing(Raw(server.port)) as client:
                auth(client, name, create=True, password=password)

    options = ["--display-dir", str(defaults), "--display-ansi", "--display-theme", "contrast"]

    def connect_member(server, name):
        client = Client(server.port)
        try:
            client.until()
            client.cmd("LOGIN " + name, b"> ")
            client.cmd(password)
            return client
        except BaseException:
            client.close()
            raise

    def start():
        return closing(
            Server(
                runtime,
                notes,
                members=members,
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        )

    with start() as server:
        with closing(Client(server.port)) as guest:
            guest.until()
            assert b"THEME contrast" in guest.cmd("THEME")
            assert b"Please log in" in guest.cmd("THEME SAVE")
        with closing(connect_member(server, "palette")) as member:
            assert b"THEME monochrome" in member.cmd("THEME monochrome")
            assert b"THEME SAVED monochrome" in member.cmd("THEME SAVE")
            assert b"THEME default" in member.cmd("THEME default")
        with closing(connect_member(server, "other")) as other:
            assert b"THEME contrast" in other.cmd("THEME")

    with start() as server, closing(connect_member(server, "palette")) as member:
        assert b"THEME monochrome" in member.cmd("THEME")
        assert b"\x1b[" not in member.cmd("MENU")
        assert b"THEME RESET contrast" in member.cmd("THEME RESET")
        assert b"\x1b[" in member.cmd("MENU")

    with start() as server, closing(connect_member(server, "palette")) as member:
        assert b"THEME contrast" in member.cmd("THEME")


def check_menu_recovery(runtime, root):
    standard, local, old_menus = (root / name for name in ("standard", "local", "menus"))
    put(standard, "ui/rtbbs/en/menus/main.txt", "Verified standard menu\n")
    put(standard, "languages.txt", "de\n")
    put(standard, "ui/rtbbs/de/menus/main.txt", "Verified parent language menu\n")
    put(local, "ui/rtbbs/en/menus/main.txt", "Unverified local menu\n")
    put(local, "common/ja/banner.txt", "@UNKNOWN@\n")
    options = ["--display-dir", str(standard), "--display-local-dir", str(local), "--lang", "en"]
    assert validate(runtime, options).returncode == 2
    start = connect(runtime, [*options, "--menu", "--telnet"])
    assert b"Verified standard menu" in start and b"Unverified local menu" not in start, start
    parent = connect(runtime, [*options, "--lang", "de-AT", "--menu", "--telnet"])
    assert b"Verified parent language menu" in parent, parent

    put(old_menus, "en.txt", "Site main menu\n")
    put(old_menus, "ja.txt", "Site main menu\n")
    with (
        closing(
            Server(
                runtime, root / "notes", menu=True, telnet=True, language="en", menu_dir=old_menus
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        assert b"Site main menu" in client.until()
        assert b"INSTALL Settings" in client.cmd("I")

    work = root / "without-standard-menus"
    work.mkdir()
    previous = Path.cwd()
    try:
        os.chdir(work)
        with (
            closing(
                Server(
                    runtime,
                    root / "notes",
                    menu=True,
                    telnet=True,
                    language="en",
                    menu_dir=old_menus,
                )
            ) as server,
            closing(Client(server.port)) as client,
        ):
            assert b"Site main menu" in client.until()
            settings = client.cmd("I")
            assert b"Language, paging and preferences" in settings, settings
    finally:
        os.chdir(previous)


def _seed_menu_vault(runtime, root):
    vault = root / "vault"
    vaultctl = Path(runtime).with_name("vaultctl")
    subprocess.run([vaultctl, "init", vault], check=True, capture_output=True)
    for path in ("-", "UTILITY"):
        subprocess.run(
            [vaultctl, "board-set", vault, path, "all", "member"],
            check=True,
            capture_output=True,
        )
    return vault


def _standard_menu_options(disabled):
    flags = ["--disable", "mail", "--disable", "chat", "--disable", "vault"] if disabled else []
    options = [
        "--display-dir",
        str(defaults),
        "--ui-policy",
        "MEMBERS",
        "--ui-allow",
        ",".join(PROFILES),
        *flags,
    ]
    for level in range(6):
        options.extend(("--level-seconds", f"{level}:1200"))
    return options


def _standard_menu_labels(language):
    titles = tuple(HEADINGS[name] for name in PROFILES[1:])
    index = int(language == "ja")
    saved = PREFERENCE_SAVED[index].encode()
    return titles, index, saved


def _check_menu_layout(title, screen, name, width):
    assert title in screen, (name, screen)
    body = screen[screen.index(title) :]
    lines = body.splitlines()
    assert all(cell_count(line) <= width for line in lines), (name, width, body)
    if width >= 80:
        assert len(lines) <= 24, (name, width, body)
    assert "@COL" not in body and "@IF" not in body and "\x1b" not in body, body
    return body, lines


def _check_ktbbs_columns(index, lines, width, body):
    item = ("N  News", "N  新着")[index]
    row = next(line for line in lines if item in line)
    mail = ("M  Mail", "M  メール")[index]
    if width >= 80:
        assert cell_count(row[: row.index(mail)]) == 54, body
    else:
        assert mail not in row and any(mail in line for line in lines), body


def _check_net_cock_commands(index, body, admin, lines, disabled):
    admin_row = ("5.  Board management", "5.  ボード管理")[index]
    exit_row = ("Disconnect", "切断")[index]
    assert (admin_row in body) == admin, body
    assert f"{9 if admin else 6}.  {exit_row}" in lines, body
    assert (("3.  Mail", "3.  メール")[index] in lines) != disabled, body


def _check_wwiv_commands(index, body, admin, disabled):
    time_label = ("Time Left", "残り時間")[index]
    assert bool(re.search(rf"{time_label}  \d\d:\d\d:\d\d", body)) != admin, body
    for item in (
        ("Enter PDS", "PDSシステムへ移動"),
        ("Incoming mail", "着信メール"),
        ("Call SYSOP", "SYSOP呼び出し"),
    ):
        assert (item[index] in body) != disabled, body


def _seed_menu_users(runtime, root, password, *, submenus):
    """Register the login account and, for submenu checks, send it one message."""
    mail_id = None
    with closing(Server(runtime, root / "board", members=root / "members")) as server:
        with closing(Raw(server.port)) as client:
            auth(client, "menuuser", create=True, password=password)
        if submenus:
            with closing(Raw(server.port)) as client:
                auth(client, "fixture", create=True)
                mail_id = send_mail(client, "menuuser", "Submenu acceptance", "Body from fixture")
    return mail_id


def _check_standard_profile(name, screen, title, index, width, *, admin, disabled):
    body, lines = _check_menu_layout(title, screen, name, width)
    if name == "ktbbs" and not disabled:
        _check_ktbbs_columns(index, lines, width, body)
    if name == "net-cock":
        _check_net_cock_commands(index, body, admin, lines, disabled)
    if name == "vs":
        assert ("[News: number order]", "[ニュース：番号連続]")[index] in body, body
    if name == "wwiv":
        _check_wwiv_commands(index, body, admin, disabled)
    if name == "erika-k":
        for code in ("2  FM", "3  MAIL", "4  C"):
            assert (code in body) != disabled, body


def check_standard_menus(
    runtime, root, language, width, admin=False, disabled=False, submenus=False
):
    root.mkdir()
    admins = root / "admins" if admin else None
    password = "menu-test-only-8721"
    mail_id, vault, zhelper = None, None, None
    if admin or submenus:
        mail_id = _seed_menu_users(runtime, root, password, submenus=submenus)
    if admins:
        put(root, "admins", "1\n")
    if submenus:
        vault = _seed_menu_vault(runtime, root)
        if admin:
            # Offer transfer commands without starting the helper or a transfer.
            zhelper = root / "zhelper"
            put(root, "zhelper", "#!/bin/sh\nexit 1\n")
            zhelper.chmod(0o700)
    options = _standard_menu_options(disabled)
    titles, index, saved = _standard_menu_labels(language)
    with (
        closing(
            Server(
                runtime,
                root / "board",
                members=root / "members",
                admins=admins,
                vault=vault,
                zhelper=zhelper,
                telnet=True,
                menu=True,
                language=language,
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        resize(client, width, 24)
        action = "LOGIN" if (admin or submenus) else "REGISTER"
        client.send(f"{action} menuuser\r\n{password}\r\n".encode())
        client.until()
        for name, prompt, heading in zip(PROFILES[1:], PROMPTS[1:], titles):
            response = client.cmd(f"UI {name}", saved) + client.until(prompt)
            screen = response.decode("utf-8")
            title = heading[index]
            _check_standard_profile(
                name, screen, title, index, width, admin=admin, disabled=disabled
            )
            if submenus:
                check_submenus(client, name, prompt, language, width, admin, bool(zhelper), mail_id)
        assert password.encode() not in client.wire


def check_custom_panels(runtime, root):
    board, members, site = root / "board", root / "members", root / "site"
    with (
        closing(Server(runtime, board, members=members)) as server,
        closing(Raw(server.port)) as raw,
    ):
        auth(raw, "visitor", True)
    profiles = (
        ("mmm", "main", b"MAIN>> "),
        ("ktbbs", "kt-main", b"MAIN> "),
        ("big-model", "big-main", b"BIG> "),
    )
    for profile, panel, _ in profiles:
        items = "-~Actions\n" if profile == "ktbbs" else ""
        put(site, f"ui/{profile}/en/panels/{panel}.txt", f"Local {profile}\n{items}H~Commands\n")
    put(
        site,
        "ui/mmm/en/lists/topic-entry.txt",
        "Local topic #${ITEM_ID} from ${ROW_AUTHOR}: ${ROW_DESCRIPTION}\n",
    )
    put(site, "ui/mmm/en/panels/mail.txt", "Site mailbox\nL~Messages\n")
    for use_standard in (False, True):
        options = [
            "--display-local-dir",
            str(site),
            "--ui-policy",
            "MEMBERS",
            "--ui-default",
            "rtbbs",
            "--ui-allow",
            "rtbbs,mmm,ktbbs,big-model",
        ]
        if use_standard:
            options.extend(["--display-dir", str(defaults)])
        with (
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
            ) as server,
            closing(Client(server.port)) as client,
        ):
            client.until()
            resize(client, 80, 24)
            client.cmd("LOGIN visitor", b"> ")
            client.cmd(PASSWORD)
            for profile, _, prompt in profiles:
                reply = client.cmd(f"UI {profile}", prompt)
                if f"Local {profile}".encode() not in reply:
                    reply = client.cmd("?", prompt)
                assert f"Local {profile}".encode() in reply and b"Commands" in reply, reply
                if profile == "mmm":
                    client.cmd("TOPIC -W Keep ${ITEM_ID} literal", b"Topic posted.\r\n")
                    client.until(prompt)
                    topic = client.cmd("TOPIC ALL", b"from visitor: Keep ${ITEM_ID} literal")
                    assert b"Local topic #" in topic, topic
                    client.until(prompt)
                    reply = client.cmd("mail", b"MAIL>> ")
                    if b"Site mailbox" not in reply:
                        reply = client.cmd("?", b"MAIL>> ")
                    assert b"Site mailbox" in reply and b"Messages" in reply, reply
                    client.cmd("/", prompt)
            client.cmd("UI rtbbs", b"] > ")
