"""Telnet dimensions, display cells and expected menu text for terminal scenarios."""

import re
import struct
import unicodedata

PROFILES = {
    "rtbbs": b"] > ",
    "mmm": b"MAIN>> ",
    "mash": b"MAIN>> ",
    "ktbbs": b"MAIN> ",
    "big-model": b"BIG> ",
    "wani-bbs": b"/> ",
    "net-cock": b"Menu> ",
    "vs": b"VS> ",
}
TITLES = {
    "mmm": ("Liner Notes / MMM", "Liner Notes / MMM"),
    "mash": ("MASH | Main", "MASH | 主メニュー"),
    "big-model": ("BIG-Model | Main", "BIG-Model | 主メニュー"),
    "wani-bbs": ("WANI-BBS | /", "WANI-BBS | /"),
    "net-cock": ("NET-COCK | Menu mode", "NET-COCK | メニュー方式"),
    "vs": ("VS | Main", "VS | 主メニュー"),
    "ktbbs": ("KTBBS | Main", "KTBBS | 主メニュー"),
    "ktbbs-read": ("KTBBS | Read", "KTBBS | 読書"),
    "ktbbs-files": ("KTBBS | Files", "KTBBS | ファイル"),
    "ktbbs-chat": ("KTBBS | Chat", "KTBBS | チャット"),
}
HEADINGS = {
    **TITLES,
    "rtbbs": ("Liner notes — RTBBS-style menu", "Liner notes — RTBBS 主メニュー"),
    "wwiv": ("WWIV / Liner Notes  [BBS]",) * 2,
    "erika-k": ("Liner Notes | ERIKA-K style", "Liner Notes | 絵理香K版風"),
}
PREFERENCE_SAVED = ("UI preference saved.", "UIの希望設定を保存しました。")
SGR = re.compile(r"\x1b\[[0-9:;]*m")


def cell_count(text):
    return sum(
        2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
        for ch in SGR.sub("", text)
        if not unicodedata.combining(ch)
    )


def resize(client, width, height):
    client.send(b"\xff\xfa\x1f" + struct.pack(">HH", width, height) + b"\xff\xf0")
