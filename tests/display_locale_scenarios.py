"""Language and encoding, authentication, welcome notices and greetings."""

from contextlib import closing
import os
import sqlite3
import subprocess
import time

from display_resource_fixture import connect, defaults, put, validate
from test_board import Server
from test_members import PASSWORD, auth
from test_runtime import Client as Raw
from test_telnet import Client
from test_terminal_menu_layout import resize


def check_submenu_charset(runtime, root):
    options = ["--display-dir", str(defaults), "--ui-policy", "MEMBERS", "--ui-allow", "rtbbs,mmm"]
    with (
        closing(
            Server(
                runtime,
                root / "board",
                members=root / "members",
                telnet=True,
                menu=True,
                language="ja",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        choices = client.cmd("CHARSET LIST")
        codec = next(
            (name for name in ("CP932", "Shift_JIS", "EUC-JP") if name.encode() in choices), None
        )
        if not codec:
            print("UNAVAILABLE: Japanese legacy charset for external submenu")
            return
        client.cmd(f"CHARSET {codec}")
        client.send(b"REGISTER kanauser\r\ncharset-submenu-8721\r\n")
        client.until()
        client.cmd("UI mmm", "UIの希望設定を保存しました。".encode(codec))
        client.until(b"MAIN>> ")
        client.cmd("term", b"TERM>> ")
        settings = client.cmd("?", b"TERM>> ")
        label = "MMM / 通信環境設定"
        assert label.encode(codec) in settings and label.encode() not in settings, settings
        print(f"PASS external submenu over Telnet with {codec}")


def _write_auth_overrides(local):
    put(
        local,
        "ui/rtbbs/en/prompts/rt-location.txt",
        "Local location ${PROMPT_AREA} [@IF HAS_PROMPT_USER@${PROMPT_USER}@ELSE@guest@ENDIF@] > ",
    )
    put(
        local,
        "ui/rtbbs/en/menus/password-prompt.txt",
        "@CLEAR@@BOLD@Local password ${USER_NAME}/${CONNECTION_NO}> @RESET@",
    )
    put(local, "ui/rtbbs/en/notices/password-enter.txt", "Local password instructions\n")
    put(local, "ui/rtbbs/en/notices/password-current.txt", "Local current-password instructions\n")
    put(local, "ui/rtbbs/en/notices/password-new.txt", "Local new-password instructions\n")
    put(local, "ui/rtbbs/en/notices/input-cancelled.txt", "Local cancellation notice\n")
    put(local, "ui/rtbbs/en/prompts/registration-field.txt", "Apply [${ITEM_TITLE}]> ")
    put(
        local,
        "ui/rtbbs/en/menus/settings-summary.txt",
        "Settings fixture ${LANGUAGE} ${TERM_COLUMNS}x${TERM_ROWS} / ${TRANSFER_PROTOCOL}\n",
    )
    put(local, "ui/mmm/en/menus/password-prompt.txt", "Local MMM password> ")


def _check_rtbbs_password_prompts(client, prompt, password):
    assert b"Local location MAIN [guest] > " in client.until()
    entry = client.cmd("LOGIN member", prompt)
    assert b"Local password instructions" in entry and b"\x1b[" not in entry, entry
    signed_in = client.cmd(password)
    assert (
        b"Local location MAIN [member] > " in signed_in and password.encode() not in signed_in
    ), signed_in
    client.cmd("I")
    resize(client, 60, 24)
    assert b"Settings fixture en 60x24 / " in client.cmd("D")
    client.cmd("MENU")
    time.sleep(1.05)  # The existing credential throttle applies after login.
    current = client.cmd("PASSWD", prompt)
    assert b"Local current-password instructions" in current and b"member/0" not in current, (
        current
    )
    new = client.cmd(password, prompt)
    assert b"Local new-password instructions" in new and b"\x1b[" not in new, new
    assert b"Local cancellation notice" in client.cmd("/CANCEL")
    assert password.encode() not in client.wire


def _check_raw_login_prompt(raw, password):
    raw.until()
    raw.cmd("RAW", b"RAW\r\n")
    entry = raw.cmd("LOGIN member", b"PASSWORD\r\n")
    assert b"Local password" not in entry, entry
    raw.cmd(password, b"LOGGED IN member\r\n")


def _check_mmm_login_prompt(mmm, password):
    mmm.until()
    mmm.cmd("UI mmm", b"LOGIN>> ")
    mmm.cmd("login member", b"Local MMM password> ")
    assert password.encode() not in mmm.cmd(password, b"MAIN>> ")


def _check_registration_cancel(applicant):
    applicant.until()
    applicant.cmd("REGISTER", b"Apply [REALNAME]> ")
    applicant.cmd("", b"Apply [KANA]> ")
    assert b"Apply [" not in applicant.cmd("/CANCEL")


def check_auth_resources(runtime, root):
    board, members = root / "notes", root / "members"
    password = "render-auth-test-only-7218"
    with (
        closing(Server(runtime, board, members=members)) as server,
        closing(Raw(server.port)) as raw,
    ):
        auth(raw, "member", create=True, password=password)

    local = root / "local"
    _write_auth_overrides(local)
    options = [
        "--display-dir",
        str(defaults),
        "--display-local-dir",
        str(local),
        "--display-ansi",
        "--ui-policy",
        "ALL",
        "--ui-allow",
        "rtbbs,mmm",
    ]
    prompt = b"Local password /0> "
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
        closing(Client(server.port)) as raw,
        closing(Client(server.port)) as mmm,
    ):
        _check_rtbbs_password_prompts(client, prompt, password)

        _check_raw_login_prompt(raw, password)

        _check_mmm_login_prompt(mmm, password)

    form = [
        *options,
        "--registration",
        "approval",
        "--id-mode",
        "auto",
        "--registration-form",
        "detailed",
    ]
    with (
        closing(
            Server(
                runtime, board, members=members, menu=True, telnet=True, language="en", options=form
            )
        ) as server,
        closing(Client(server.port)) as applicant,
    ):
        _check_registration_cancel(applicant)


def check_charset_resources(runtime, root):
    local = root / "local"
    put(local, "common/en/menus/charset-help.txt", "Active codec: ${CHARSET_NAME}\n")
    put(local, "common/en/menus/charset-list.txt", "Codecs: ${CHARSET_LIST}\n")
    put(
        local,
        "common/en/messages.txt",
        "GUIDE_CHARSET_INVALID=Codec rejected\nGUIDE_CHARSET_LOGIN=Sign in to save\n"
        "GUIDE_CHARSET_SELECTED=Using ${CHARSET_NAME}\nGUIDE_CHARSET_SAVED=Codec saved\n"
        "GUIDE_CHARSET_RESET=Codec preference cleared\n",
    )
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local)]
    with (
        closing(
            Server(
                runtime,
                root / "board",
                members=root / "members",
                menu=True,
                telnet=True,
                language="en",
                options=options,
            )
        ) as server,
        closing(Client(server.port)) as client,
    ):
        client.until()
        assert b"Active codec: UTF-8" in client.cmd("CHARSET")
        assert b"Codecs: UTF-8" in client.cmd("CHARSET LIST")
        assert b"Codec rejected" in client.cmd("CHARSET UTF-16")
        # A rejected selection keeps the active codec. Only the command word
        # is folded and spaces before the value are skipped.
        assert b"Active codec: UTF-8" in client.cmd("charset")
        assert b"Using UTF-8" in client.cmd("cHaRsEt   utf-8")
        assert b"Codecs: UTF-8" in client.cmd("charset    list")
        assert b"Codecs:" not in client.cmd("CHARSETS LIST")
        assert b"Sign in to save" in client.cmd("CHARSET SAVE")
        client.cmd("REGISTER reader", b"> ")
        client.cmd("charset-test-only-8721")
        assert b"Using UTF-8" in client.cmd("CHARSET UTF-8")
        assert b"Codec saved" in client.cmd("CHARSET SAVE")
        assert b"Codec preference cleared" in client.cmd("CHARSET RESET")


def _check_restored_codec_and_retry(restored, password, codec):
    restored.until()
    restored.cmd("LOGIN reader", b"> ")
    login = restored.cmd(password)
    marker = f"復元 {codec}||\r\n".encode(codec)
    assert login.index(marker) < login.index(b"Logged in as reader"), login
    assert b"\x1b[1m" not in login.split(marker)[0][-4:]
    bad_lead = b"\xa4" if codec == "EUC-JP" else b"\x82"
    retry = f"再入力 {codec}||\r\n".encode(codec)
    invalid = restored.cmd(b"PING" + bad_lead)
    assert retry in invalid and b"PONG" not in invalid, invalid
    assert b"PONG" in restored.cmd("PING")
    assert "復元 UTF-8||\r\n".encode() in restored.cmd("LOGOUT")
    return bad_lead, retry


def _check_invalid_password_bytes(server, codec, bad_lead, retry, password):
    # Start a separate login attempt on a fresh connection so the earlier
    # session's authentication throttle cannot stand in for a password prompt.
    with closing(Client(server.port)) as guest:
        guest.until()
        guest.cmd("CHARSET " + codec)
        password_prompt = b"Password (8-128 bytes)> "
        guest.cmd("LOGIN reader", password_prompt)
        secret = guest.cmd(b"discarded-secret" + bad_lead, password_prompt)
        assert retry in secret and b"discarded-secret" not in guest.wire, secret
        assert b"Logged in as reader" in guest.cmd(password)


def _check_unavailable_saved_codec(root, encodings, unavailable, start, password):
    # Model a saved preference imported from a station with a different iconv.
    with closing(sqlite3.connect(root / "board.features.sqlite")) as db, db:
        assert (
            db.execute(
                "UPDATE terminal_charsets SET encoding=? WHERE user=1",
                (encodings.index(unavailable) + 1,),
            ).rowcount
            == 1
        )
    with closing(start()) as server, closing(Client(server.port)) as client:
        client.until()
        client.cmd("LOGIN reader", b"> ")
        login = client.cmd(password)
        assert f"復元失敗 {unavailable}\r\n".encode() in login, login
        assert b"CHARSET UTF-8" in client.cmd("CHARSET")
    print("PASS unavailable saved codec:", unavailable)


def check_charset_transport_notices(runtime, root):
    local = root / "local"
    put(
        local,
        "common/en/messages.txt",
        "GUIDE_CHARSET_RESTORED=@BOLD@復元 ${CHARSET_NAME}@RESET@|${USER_NAME}|\n"
        "GUIDE_CHARSET_RESTORE_FAILED=復元失敗 ${CHARSET_NAME}\n"
        "GUIDE_CHARSET_RETRY=再入力 ${CHARSET_NAME}|${USER_NAME}|\n",
    )

    def start():
        return Server(
            runtime,
            root / "board",
            members=root / "members",
            menu=True,
            telnet=True,
            language="en",
            options=[
                "--display-dir",
                str(defaults),
                "--display-local-dir",
                str(local),
                "--display-ansi",
            ],
        )

    password = "codec-restore-test-8721"
    encodings = ("CP932", "Shift_JIS", "EUC-JP")
    with closing(start()) as server, closing(Client(server.port)) as first:
        first.until()
        choices = first.cmd("CHARSET LIST")
        codec = next((name for name in encodings if name.encode() in choices), None)
        if not codec:
            assert not os.environ.get("LINER_NOTES_REQUIRE_CHARSETS")
            print("SKIP custom charset notices: no legacy codec available")
            return
        first.cmd("CHARSET " + codec)
        first.cmd("REGISTER reader", b"> ")
        first.cmd(password)
        assert b"CHARSET SAVED" in first.cmd("CHARSET SAVE")

    with closing(start()) as server, closing(Client(server.port)) as restored:
        bad_lead, retry = _check_restored_codec_and_retry(restored, password, codec)
        _check_invalid_password_bytes(server, codec, bad_lead, retry, password)

    unavailable = next((name for name in encodings if name.encode() not in choices), None)
    if unavailable:
        _check_unavailable_saved_codec(root, encodings, unavailable, start, password)


def _seed_birthday_profiles(runtime, board, members):
    with closing(Server(runtime, board, members=members)) as server:
        for user in ("readeren", "readerja"):
            with closing(Raw(server.port)) as client:
                auth(client, user, create=True)
                client.send(
                    (
                        "PROFILESET BIRTHDAY 2000-" + time.strftime("%m-%d", time.gmtime()) + "\n"
                    ).encode()
                )
                client.expect(b"PROFILE SAVED")


def check_station_text(runtime, root):
    names = ("banner", "welcome", "systemnews", "birthday", "sysinfo", "goodbye")
    board, members, legacy = (root / name for name in ("board", "members", "legacy"))
    legacy.mkdir()
    options = [
        "--banner",
        str(legacy / "banner.txt"),
        "--login-text-dir",
        str(legacy),
        "--sysinfo",
        str(legacy / "sysinfo.txt"),
        "--goodbye",
        str(legacy / "goodbye.txt"),
    ]
    _seed_birthday_profiles(runtime, board, members)

    def stock(lang):
        return {
            name: (defaults / "common" / lang / (name + ".txt"))
            .read_text(encoding="utf-8")
            .strip()
            .replace("${BBS_NAME}", "Liner Notes BBS")
            .encode()
            for name in names
        }

    def visit(lang, expected, extra=()):
        with (
            closing(
                Server(
                    runtime,
                    board,
                    members=members,
                    menu=True,
                    telnet=True,
                    language=lang,
                    options=[*options, *extra],
                )
            ) as server,
            closing(Client(server.port)) as client,
        ):
            first = client.until()
            client.cmd("LOGIN reader" + lang, b"> ")
            logged_in = client.cmd(PASSWORD)
            info = client.cmd("S")
            client.send(b"QUIT\r\n")
            bye = client.buf + b"".join(iter(lambda: client.sock.recv(8192), b""))
            for name, packet in zip(names, (first, first, first, logged_in, info, bye)):
                if expected[name]:
                    assert expected[name] + b"\r\n" in packet, (lang, name, packet)
                else:
                    assert stock(lang)[name] not in packet, (lang, name, packet)
            assert expected["birthday"] not in first, first

    for lang in ("en", "ja"):
        visit(lang, stock(lang))
    literal = {name: (name + " @UNKNOWN@ ${BBS_NAME}").encode() for name in names}
    for name, value in literal.items():
        put(legacy, name + ".txt", value + b"\n")
    visit("en", literal)
    local = root / "local"
    for name in names:
        put(local, "common/en/" + name + ".txt", "custom " + name + " ${BBS_NAME}\n")
    visit(
        "en",
        {name: ("custom " + name + " Liner Notes BBS").encode() for name in names},
        ["--display-local-dir", str(local)],
    )
    for name in names:
        put(legacy, name + ".txt", b"")
    visit(
        "en",
        {name: stock("en")[name] if name in ("birthday", "sysinfo") else b"" for name in names},
    )


def check_hourly_greetings(runtime, root):
    board, members, legacy, local = (
        root / name for name in ("board", "members", "legacy", "local")
    )
    with (
        closing(Server(runtime, board, members=members)) as server,
        closing(Raw(server.port)) as client,
    ):
        auth(client, "morning", create=True)

    def visit(language, *extra):
        options = ["--login-text-dir", str(legacy), "--timezone", "UTC", *extra]
        with (
            closing(
                Server(
                    runtime,
                    board,
                    members=members,
                    menu=True,
                    telnet=True,
                    language=language,
                    options=options,
                )
            ) as server,
            closing(Client(server.port)) as client,
        ):
            before = client.until() + client.cmd("LOGIN morning", b"> ")
            assert b"Hour fixture" not in before and b"Legacy hour" not in before, before
            return client.cmd(PASSWORD)

    put(legacy, "greeting-23.txt", "Legacy hour @RED@ ${USER_NAME}\n")
    literal = b"Legacy hour @RED@ ${USER_NAME}\r\n"
    assert literal in visit("en")
    # A single late-night definition covers the whole day, including the next morning.
    put(local, "common/en/greeting-23.txt", "Hour fixture @IF IS_MEMBER@${USER_NAME}@ENDIF@\n")
    put(local, "common/en/greeting-00.txt", b"\xef\xbb\xbf")
    put(local, "common/en/greeting-12.txt", b"")
    options = ["--display-dir", str(defaults), "--display-local-dir", str(local)]
    packet = visit("en", *options)
    assert packet.count(b"Hour fixture morning\r\n") == 1 and literal not in packet, packet
    put(local, "ui/rtbbs/en/greeting-01.txt", "Hour fixture UI ${USER_NAME}\n")
    packet = visit("en", *options)
    assert b"Hour fixture UI morning\r\n" in packet and b"Hour fixture morning" not in packet, (
        packet
    )

    def expected(language, hour):
        start = 6 if 6 <= hour < 12 else 12 if 12 <= hour < 18 else 18
        path = defaults / "common" / language / f"greeting-{start:02}.txt"
        return path.read_text(encoding="utf-8").strip().encode() + b"\r\n"

    for language in ("ja", "en"):
        before = time.gmtime().tm_hour
        packet = visit(language, "--display-dir", str(defaults))
        after = time.gmtime().tm_hour
        assert expected(language, before) in packet or expected(language, after) in packet, packet
        assert literal not in packet, packet
    put(legacy, "greeting-23.txt", b"")
    quiet = visit("en")
    assert b"Legacy hour" not in quiet and b"Good morning." not in quiet, quiet
    assert b"Good afternoon." not in quiet and b"Good evening." not in quiet, quiet
    put(local, "common/en/greeting-17.txt", "Hour fixture\n@UNKNOWN@\n")
    result = validate(runtime, ["--display-local-dir", str(local)])
    assert result.returncode == 2 and b"greeting-17.txt:2" in result.stderr, result.stderr


def check_locale_change(runtime, root, local, options, interactive, switch):
    put(local, "languages.txt", "de-AT\n")
    put(local, "common/de/banner.txt", "Parent language banner\n")
    put(
        local,
        "common/de/messages.txt",
        "LANGUAGE_CHANGED=Selected ${LANGUAGE}\nLANGUAGE_ERROR=Unavailable language\n",
    )
    put(local, "ui/rtbbs/de-AT/menus/main.txt", "Austrian main ${LANGUAGE}\n")
    put(local, "ui/rtbbs/de-AT/menus/settings.txt", "Austrian settings\n")
    put(local, "ui/rtbbs/de/help/index.txt", "Parent help\n")
    put(local, "ui/mmm/de/menus/main.txt", "MMM parent locale ${LANGUAGE}\n")
    put(local, "ui/mmm/de/menus/settings.txt", "MMM settings parent locale\n")
    at = connect(runtime, [*options, *interactive, "--lang", "DE-at"])
    assert b"Parent language banner\r\n" in at and b"Austrian main de-AT\r\n" in at, at
    invalid = subprocess.run(
        [runtime, *options, "--lang", "../de", "0"], capture_output=True, timeout=5
    )
    assert invalid.returncode == 2 and b"invalid --lang" in invalid.stderr, invalid

    server = Server(
        runtime,
        root / "locale-board",
        members=root / "locale-members",
        telnet=True,
        menu=True,
        language="en",
        options=[*options, *switch],
    )
    client = Client(server.port)
    try:
        client.until()
        assert b"LANG LIST ja en de-AT\r\n" in client.cmd("LANG LIST")
        assert b"ERR login required\r\n" in client.cmd("LANG SAVE")
        client.send(b"REGISTER localeuser\r\nexample-locale-test-1933\r\n")
        client.until()
        assert b"Selected de-AT\r\n" in client.cmd("LANG DE-at")
        assert b"LANG SAVED de-AT\r\n" in client.cmd("LANG SAVE")
        assert b"Unavailable language\r\n" in client.cmd("LANG ../en")
        assert b"Austrian settings\r\n" in client.cmd("I")
        assert b"Parent help\r\n" in client.cmd("HELP")
        client.cmd("MENU")
        changed = client.cmd("UI mmm", b"UI preference saved.") + client.until(b"MAIN>> ")
        assert b"MMM parent locale de-AT\r\n" in changed, changed
        settings = client.cmd("term", b"TERM>> ")
        assert b"MMM settings parent locale\r\n" in settings, settings
        assert b"LANG LIST ja en de-AT\r\n" in client.cmd("lang list", b"TERM>> ")
    finally:
        client.close()
        server.close()


def check_saved_locale(runtime, root, options, switch):
    server = Server(
        runtime,
        root / "locale-board",
        members=root / "locale-members",
        telnet=True,
        menu=True,
        language="en",
        options=[*options, *switch],
    )
    client = Client(server.port)
    try:
        client.until()
        client.cmd("LOGIN localeuser", b"> ")
        client.cmd("example-locale-test-1933", b"MAIN>> ")
        assert b"MMM parent locale de-AT\r\n" in client.cmd("?", b"MAIN>> ")
    finally:
        client.close()
        server.close()
