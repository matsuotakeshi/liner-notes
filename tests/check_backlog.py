"""Validate the v0.78 survey and derive the public development summary."""

import argparse
from collections import Counter
import csv
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
TABLE = ROOT / "docs/development/core/BACKLOG_V078.csv"
STATES = {
    "OPEN": "未解消",
    "IN_PROGRESS": "開発中",
    "PARTIAL": "部分対応",
    "TEST_PENDING": "試験待ち",
    "UNKNOWN": "証跡不足",
    "DEFERRED": "延期",
    "RESOLVED": "解消済み",
    "OBSOLETE": "対応不要",
}
CLOSED = {"RESOLVED", "OBSOLETE"}
PRIORITIES = ("P0", "P1", "P2", "P3")
FIELDS = "調査ID 対象機能 課題名 優先度 調査時 現在 確認内容 次の確認 関連PR 関連Issue 追加コミット 照合先".split()


def validate_entry(number, row):
    def require(ok, reason):
        if not ok:
            raise ValueError(f"{TABLE.name}:{number + 1}: {reason}")

    require(None not in row and None not in row.values(), "invalid column count")
    require(row["調査ID"] == f"LN-SV-{number:03}", "missing, duplicated or reordered ID")
    require(
        all(row[k] for k in ("対象機能", "課題名", "確認内容", "照合先")), "missing evidence"
    )
    require(row["現在"] in STATES and row["調査時"] in STATES, "unknown status")
    require(row["優先度"] in PRIORITIES, "unknown priority")
    require(bool(row["次の確認"].strip()) == (row["現在"] not in CLOSED), "check next action")
    for key in ("関連PR", "関連Issue", "追加コミット"):
        parts = row[key].split()
        pattern = r"[0-9a-f]{7,40}" if key == "追加コミット" else r"#[1-9][0-9]*"
        require(
            len(parts) == len(set(parts)) and all(re.fullmatch(pattern, s) for s in parts), key
        )
    if row["現在"] != row["調査時"]:
        require(row["追加コミット"], "status change requires evidence")
    ref = Path(row["照合先"])
    require(
        not ref.is_absolute() and ".." not in ref.parts and (ROOT / ref).exists(),
        "invalid reference",
    )


def load():
    with TABLE.open(encoding="utf-8-sig", newline="") as source:
        reader = csv.DictReader(source, strict=True)
        if reader.fieldnames != FIELDS:
            raise ValueError("unexpected survey columns")
        rows = list(reader)
    if len(rows) < 86:
        raise ValueError("missing original survey entries")
    for number, row in enumerate(rows, 1):
        validate_entry(number, row)
    return rows


def status_table(rows):
    baseline = Counter(r["調査時"] for r in rows)
    counts = Counter((r["現在"], r["優先度"]) for r in rows)
    lines = [
        "| 判定 | 調査時 | 現在 | P0 | P1 | P2 | P3 |",
        "|---|---:|---:|---:|---:|---:|---:|",
    ]
    for status, name in STATES.items():
        by_priority = [counts[status, p] for p in PRIORITIES]
        lines.append(
            f"| {name} | {baseline[status]} | {sum(by_priority)} | "
            + " | ".join(map(str, by_priority))
            + " |"
        )
    lines.append(
        f"| 合計 | {len(rows)} | {len(rows)} | "
        + " | ".join(str(sum(r["優先度"] == p for r in rows)) for p in PRIORITIES)
        + " |"
    )
    return lines


def section(title, group):
    lines = ["", "## " + title, ""]
    if not group:
        lines.append("該当なし。")
        return lines
    lines.extend(
        ["| ID | 優先度 | 状態 | 照合先 | 判定理由・次の確認 |", "|---|---|---|---|---|"]
    )
    for r in sorted(group, key=lambda r: r["優先度"]):
        reason = r["確認内容"] if r["現在"] in CLOSED else r["次の確認"]
        lines.append(
            f'| {r["調査ID"]} | {r["優先度"]} | {STATES[r["現在"]]} | '
            f'[{r["課題名"]}](../../../{r["照合先"]}) | {reason} |'
        )
    return lines


def summary(rows):
    lines = [
        "# v0.78 開発積み残し台帳",
        "",
        "[全件CSV](BACKLOG_V078.csv) の調査IDは固定。2026年12月11日の "
        "[main](https://github.com/matsuotakeshi/liner-notes/commit/b5726018b1d3c25df2cc4f8a7ae9d626584a3ec8) "
        "を基準にした85件と、翌日の追加要件086を含む。調査時の判定を残し、"
        "[#303](https://github.com/matsuotakeshi/liner-notes/pull/303) の統合後の判定を併記する。"
        "優先度は調査時の提案を維持した。",
        "",
        "解消済みは行の要件に限る。リリースや本番反映は含まない。"
        "部分対応は実装・提供範囲が残る項目。試験待ちは実装済みで候補版の試験・独立レビュー・実画面照合などが残る項目。"
        "どちらも未完了として追跡する。"
        "証跡不足は未実装と断定できない項目。延期は今回の正式対応から外した項目で、解消済みには含めない。"
        "証跡の集め方と判定の詳細は[受入範囲](PARTIAL_ACCEPTANCE.md)と[画面棚卸し](DISPLAY_MENU_INVENTORY.md)を参照。",
        "",
    ]
    lines.extend(status_table(rows))
    for title, group in [
        (
            "実装・提供範囲が残る項目",
            [r for r in rows if r["現在"] in {"OPEN", "PARTIAL", "IN_PROGRESS"}],
        ),
        ("試験・レビュー待ちの項目", [r for r in rows if r["現在"] == "TEST_PENDING"]),
        ("証跡の追加が必要な項目", [r for r in rows if r["現在"] == "UNKNOWN"]),
        ("延期した項目と再開条件", [r for r in rows if r["現在"] == "DEFERRED"]),
        (
            "今回の調査後に解消した項目",
            [r for r in rows if r["現在"] == "RESOLVED" and r["調査時"] not in CLOSED],
        ),
    ]:
        lines.extend(section(title, group))
    lines.extend(
        [
            "",
            "## 更新方法",
            "",
            "CSVはヘッダー付きUTF-8（BOMあり）。調査時の列と既存IDを保持し、判定変更時は根拠のコミットを追記する。"
            "解消済み・対応不要の次の確認欄は空にする。"
            "リポジトリのルートで `python3 tests/check_backlog.py --write` を実行してこのページを再生成し、"
            "引数なしで整合性を検査する。",
            "",
        ]
    )
    return "\n".join(lines)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true")
    args = parser.parse_args()
    page = TABLE.with_suffix(".md")
    rows = load()
    expected = summary(rows)
    if args.write:
        page.write_bytes(expected.encode())
    if page.read_text(encoding="utf-8") != expected:
        raise SystemExit("Stale backlog summary. Run python3 tests/check_backlog.py --write")
    print(f"Validated {len(rows)} backlog entries")
