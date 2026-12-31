#!/usr/bin/env python3
"""Check external resources over real Telnet sessions and the RAW boundary."""

import os
from pathlib import Path
import sys
import tempfile

from display_resource_fixture import PROFILES, PROMPTS, connect, defaults, put, validate
from display_menu_inventory import guide_names
from test_board import Server
from test_telnet import Client
from display_menu_scenarios import (
    check_custom_panels,
    check_menu_recovery,
    check_saved_theme,
    check_standard_menus,
    check_themes_and_submenus,
)
from display_reading_scenarios import (
    check_activity_and_reading,
    check_board_and_reader_overrides,
    check_classic_reading_guides,
    check_rtbbs_audit_and_scan,
    check_rtbbs_reply_resources,
    check_special_lists,
)
from display_service_scenarios import (
    check_call_and_vault_notices,
    check_connection_lists,
    check_incoming_telegram,
    check_service_lists,
    check_transfer_notices,
)
from display_admin_scenarios import (
    check_admin_broadcasts,
    check_admin_display,
    check_legacy_admin_reports,
    check_numbered_categories_and_reports,
    check_stock_settings_and_role_guides,
)
from display_help_scenarios import (
    check_door_menus,
    check_help_and_conference,
    check_installed_help_and_selector,
    check_mail_admin_and_stock,
    check_rtbbs_three_notices,
    check_runtime_guides,
)
from display_locale_scenarios import (
    check_auth_resources,
    check_charset_resources,
    check_charset_transport_notices,
    check_hourly_greetings,
    check_locale_change,
    check_saved_locale,
    check_station_text,
    check_submenu_charset,
)


def check_validation_mode(runtime, options):
    """Strict checking never starts a listener or recovers from a missing locale."""
    # Invalid policy is reported before language syntax, both before usage.
    for args, expected, absent in (
        (["--ui-policy", "invalid", "--lang", "../en"], b"invalid UI policy", b"invalid --lang"),
        (["--lang", "../en"], b"malformed", b"usage: runtime"),
        ([*options, "--lang", "fr-CA", "0"], b"usage: runtime", b"not registered"),
    ):
        result = validate(runtime, args)
        assert result.returncode == 2 and expected in result.stderr, result
        assert absent not in result.stderr and b"LISTEN" not in result.stdout, result
    for args in ([], [*options, "0"]):
        result = validate(runtime, args)
        assert result.returncode == 2 and b"usage: runtime" in result.stderr, result
        assert b"display resources: OK" not in result.stdout, result
    for tag, reason in (("../en", b"malformed"), ("fr-CA", b"not registered")):
        result = validate(runtime, [*options, "--lang", tag])
        assert result.returncode == 2 and reason in result.stderr, result
        assert b"display resources: OK" not in result.stdout, result
    result = validate(runtime, [*options, "--lang", "EN"])
    assert result.returncode == 0 and result.stdout.strip() == b"display resources: OK", result


# Check the shipped notice translations at each scope, including dialogs
# reached only by particular UI modes.
def notice_keys(path):
    return {
        line.partition("=")[0]
        for line in path.read_text(encoding="utf-8").splitlines()
        if line.startswith("GUIDE_")
    }


def check_notice_translations():
    guide_ids = guide_names()
    seen = set()
    for filename in ("messages.txt", "errors.txt"):
        for catalog in defaults.glob("**/en/" + filename):
            en_ids = notice_keys(catalog)
            assert en_ids == notice_keys(catalog.parent.parent / "ja" / filename), catalog
            seen.update(en_ids)
    assert guide_ids == seen, sorted(guide_ids ^ seen)


def check_resource_precedence(runtime, root, local, options, interactive):
    missing = validate(runtime, ["--display-local-dir", str(root / "missing")])
    assert missing.returncode == 2 and b"directory is missing or unsafe" in missing.stderr, missing
    check_validation_mode(runtime, options)
    checked = validate(runtime, options)
    assert checked.returncode == 0, checked.stderr
    ja = connect(runtime, [*options, *interactive])
    assert b"standard UI Japanese\r\n" in ja and b"local common Japanese" not in ja, ja
    assert b"RTBBS Liner Notes BBS 001\r\npublic\r\n" in ja, ja
    assert b"admin" not in ja and b"different UI" not in ja and b"\x1b" not in ja, ja
    color = connect(runtime, [*options, *interactive, "--display-ansi"])
    assert b"\x1b[96mRTBBS Liner Notes BBS 001\x1b[0m" in color, color
    en = connect(runtime, [*options, *interactive, "--lang", "en"])
    assert b"common English\r\n" in en and b"English fallback menu\r\n" in en, en
    raw = connect(runtime, [*options, "--display-ansi"], interactive=False)
    assert raw == b"RTBBS-PROBE 1\r\nPONG\r\n", raw

    put(local, "ui/rtbbs/ja/banner.txt", "local UI Japanese\n")
    ja = connect(runtime, [*options, *interactive])
    assert b"local UI Japanese\r\n" in ja and b"standard UI Japanese" not in ja, ja
    (local / "ui/rtbbs/ja/menus/main.txt").unlink()
    ja = connect(runtime, [*options, *interactive])
    assert b"English fallback menu" in ja and b"different UI" not in ja, ja


def check_member_news(runtime, root, local, options):
    put(
        local,
        "ui/rtbbs/en/systemnews.txt",
        "@IF IS_MEMBER@Signed in as ${USER_NAME}@ELSE@Guest news@ENDIF@\n",
    )
    server = Server(
        runtime,
        root / "board",
        members=root / "members",
        telnet=True,
        menu=True,
        language="en",
        options=options,
    )
    client = Client(server.port)
    try:
        assert b"Guest news" in client.until()
        client.send(b"REGISTER alice\r\nexample-test-only-4812\r\n")
        member = client.until()
        assert b"Signed in as alice" in member and b"Guest news" not in member, member
        assert b"example-test-only-4812" not in client.wire
    finally:
        client.close()
        server.close()


def check_custom_ui_selection(runtime, root, local, options):
    profiles, prompts = PROFILES, PROMPTS
    for name in profiles:
        put(
            local,
            f"ui/{name}/en/menus/main.txt",
            f"Custom menu [{name}] @IF HAS_MAIL@mail-enabled@ELSE@mail-disabled@ENDIF@\n",
        )
    put(
        local,
        "common/en/menus/ui-selection.txt",
        "Chooser: ${UI_NAME} / ${UI_POLICY} / ${DEFAULT_UI}\n",
    )
    switch = ["--ui-policy", "MEMBERS", "--ui-allow", ",".join(profiles)]
    server = Server(
        runtime,
        root / "board",
        members=root / "members",
        telnet=True,
        menu=True,
        language="en",
        options=[*options, *switch, "--disable", "mail"],
    )
    client = Client(server.port)
    try:
        client.until()
        client.cmd("LOGIN alice", b"> ")
        client.cmd("example-test-only-4812", prompts[0])
        assert b"Custom menu [rtbbs] mail-disabled\r\n" in client.cmd("MENU")
        for index, (name, prompt) in enumerate(zip(profiles[1:], prompts[1:]), 2):
            response = client.cmd(f"UI {index}", b"UI preference saved.") + client.until(prompt)
            assert f"Custom menu [{name}] mail-disabled\r\n".encode() in response, response
            assert b"mail-enabled" not in response
            chooser = client.cmd("UI", prompt)
            assert f"Chooser: {name} / MEMBERS / rtbbs".encode() in chooser, chooser
            assert b"erika-k" in chooser, chooser
            client.cmd("UI CANCEL", prompt)
    finally:
        client.close()
        server.close()
    return switch


def check_bad_translations(runtime, local, options):
    put(local, "languages.txt", "de-AT\nde-at\n")
    rejected = validate(runtime, options)
    assert rejected.returncode == 2 and b"languages.txt:2: duplicate" in rejected.stderr, rejected
    put(local, "languages.txt", "de-AT\n")
    put(local, "common/de/messages.txt", "LANGUAGE_CHANGED=value\nLANGUAGE_CHANGED=duplicate\n")
    rejected = validate(runtime, options)
    assert rejected.returncode == 2 and b"messages.txt:2: duplicate" in rejected.stderr, rejected
    for key, template in (
        ("ACTIVE", "no ID"),
        ("RESERVED", "$${ISSUED_ID}"),
        ("PENDING", "${ISSUED_ID:L3}"),
        ("ACTIVE", "@IF AUTO_ID@${ISSUED_ID}@ENDIF@"),
    ):
        put(local, "common/de/messages.txt", f"GUIDE_REG_{key}={template}\n")
        rejected = validate(runtime, options)
        assert rejected.returncode == 2 and b"messages.txt:1:" in rejected.stderr, rejected
    put(local, "common/de/messages.txt", "GUIDE_REG_PENDING=${ISSUED_ID} pending\n")
    assert validate(runtime, options).returncode == 0
    put(local, "common/de/messages.txt", "LANGUAGE_CHANGED=Selected ${LANGUAGE}\n")


def check_invalid_resource_fallbacks(runtime, standard, local, options, interactive):
    put(local, "common/en/banner.txt", b"line\n\x1b]52;test\a")
    rejected = validate(runtime, options)
    assert rejected.returncode == 2 and b"banner.txt:2:" in rejected.stderr, rejected
    fallback = connect(runtime, [*options, *interactive])
    assert b"standard UI Japanese\r\n" in fallback, fallback
    assert b"local UI Japanese" not in fallback and b"English fallback menu" not in fallback, (
        fallback
    )
    optional = connect(runtime, [*options, *interactive, "--lang", "de-AT"])
    assert b"common English\r\n" in optional and b"Austrian main" not in optional, optional
    put(standard, "common/en/banner.txt", "@UNKNOWN@")
    legacy = connect(runtime, [*options, *interactive])
    assert b"legacy @IF DO_NOT_PARSE@ ${LITERAL}\r\n" in legacy, legacy
    assert b"standard UI Japanese" not in legacy, legacy
    put(standard, "common/en/banner.txt", "common English\n")


def check_unsafe_resource_files(runtime, root, local, options):
    (local / "common/en/banner.txt").unlink()
    (local / "common/en/banner.txt").symlink_to(root / "legacy.txt")
    rejected = validate(runtime, options)
    assert rejected.returncode == 2 and b"unsafe file" in rejected.stderr, rejected
    (local / "common/en/banner.txt").unlink()
    os.mkfifo(local / "common/en/banner.txt")
    rejected = validate(runtime, options)
    assert rejected.returncode == 2 and b"unsafe file" in rejected.stderr, rejected


def run(runtime):
    check_notice_translations()
    with tempfile.TemporaryDirectory(prefix="ln-classic-reading-guides-") as folder:
        check_classic_reading_guides(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-hourly-greetings-") as folder:
        check_hourly_greetings(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-station-text-") as folder:
        check_station_text(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-panel-override-") as folder:
        check_custom_panels(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-panel-syntax-") as folder:
        site = Path(folder)
        panel = "ui/mmm/en/panels/mail.txt"
        for body in ("Mail\n${USER_NAME}~Member\n", "Mail\nInvalid row\n"):
            put(site, panel, body)
            result = validate(runtime, ["--display-local-dir", str(site)])
            assert result.returncode == 2 and b"panels/mail.txt:2" in result.stderr, result.stderr
    checked = validate(runtime, ["--display-dir", str(defaults)])
    assert checked.returncode == 0, checked.stderr
    with tempfile.TemporaryDirectory(prefix="ln-display-activity-reading-") as folder:
        check_activity_and_reading(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-categories-reports-") as folder:
        check_numbered_categories_and_reports(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-mail-admin-stock-") as folder:
        check_mail_admin_and_stock(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-help-conference-") as folder:
        check_help_and_conference(runtime, Path(folder))

    for language, title in (("ja", "RTBBS 主メニュー"), ("en", "RTBBS-style menu")):
        initial = connect(
            runtime, ["--display-dir", str(defaults), "--menu", "--telnet", "--lang", language]
        )
        assert title.encode() in initial and b"LANG LIST" in initial, initial
        assert b"[ADMIN_MENU]" not in initial and b"DELETEUSER" not in initial, initial

    with tempfile.TemporaryDirectory(prefix="ln-admin-broadcast-") as folder:
        check_admin_broadcasts(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-call-vault-") as folder:
        check_call_and_vault_notices(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-legacy-admin-") as folder:
        check_legacy_admin_reports(runtime, Path(folder))
    with tempfile.TemporaryDirectory() as folder:
        check_installed_help_and_selector(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-stock-settings-") as folder:
        check_stock_settings_and_role_guides(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-rtbbs-replies-") as folder:
        check_rtbbs_reply_resources(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-rtbbs-three-") as folder:
        check_rtbbs_three_notices(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-charset-") as folder:
        check_submenu_charset(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-board-reader-") as folder:
        check_board_and_reader_overrides(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-special-lists-") as folder:
        check_special_lists(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-service-lists-") as folder:
        check_service_lists(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-rtbbs-audit-scan-") as folder:
        check_rtbbs_audit_and_scan(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-admin-") as folder:
        check_admin_display(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-themes-") as folder:
        check_themes_and_submenus(runtime, Path(folder))
    with tempfile.TemporaryDirectory() as folder:
        check_saved_theme(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-transfer-notices-") as folder:
        check_transfer_notices(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-incoming-telegram-") as folder:
        check_incoming_telegram(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-display-connections-") as folder:
        check_connection_lists(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-display-menu-recovery-") as folder:
        check_menu_recovery(runtime, Path(folder))
    with tempfile.TemporaryDirectory(prefix="ln-display-auth-") as folder:
        check_auth_resources(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-charset-dialog-") as folder:
        check_charset_resources(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-charset-transport-") as folder:
        check_charset_transport_notices(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-runtime-notices-") as folder:
        check_runtime_guides(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-doors-") as folder:
        check_door_menus(runtime, Path(folder))

    with tempfile.TemporaryDirectory(prefix="ln-display-standard-") as folder:
        root = Path(folder)
        for language in ("en", "ja"):
            for width in (40, 60, 80, 120):
                check_standard_menus(
                    runtime,
                    root / f"{language}-{width}",
                    language,
                    width,
                    submenus=width in (40, 80),
                )
            check_standard_menus(
                runtime, root / f"{language}-admin", language, 80, admin=True, submenus=True
            )
            check_standard_menus(
                runtime, root / f"{language}-disabled", language, 40, disabled=True
            )

    with tempfile.TemporaryDirectory(prefix="ln-display-") as folder:
        root = Path(folder)
        standard, local = root / "standard", root / "local"
        put(standard, "common/en/banner.txt", "common English\n")
        put(standard, "ui/rtbbs/ja/banner.txt", "standard UI Japanese\n")
        put(local, "common/ja/banner.txt", "local common Japanese\n")
        put(local, "ui/ktbbs/ja/banner.txt", "different UI\n")
        put(local, "ui/rtbbs/en/menus/main.txt", "English fallback menu\n")
        put(
            local,
            "ui/rtbbs/ja/menus/main.txt",
            "@FG:+CYAN@RTBBS ${BBS_NAME} ${CONNECTION_NO:03}@RESET@\n"
            "@IF IS_ADMIN@admin@ELSE@public@ENDIF@\n",
        )
        put(root, "legacy.txt", "legacy @IF DO_NOT_PARSE@ ${LITERAL}\n")
        options = ["--display-dir", str(standard), "--display-local-dir", str(local)]
        interactive = ["--menu", "--telnet", "--banner", str(root / "legacy.txt")]
        check_resource_precedence(runtime, root, local, options, interactive)

        check_member_news(runtime, root, local, options)

        switch = check_custom_ui_selection(runtime, root, local, options)

        check_locale_change(runtime, root, local, options, interactive, switch)

        check_saved_locale(runtime, root, options, switch)

        check_bad_translations(runtime, local, options)

        check_invalid_resource_fallbacks(runtime, standard, local, options, interactive)

        if os.name == "posix":
            check_unsafe_resource_files(runtime, root, local, options)


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
