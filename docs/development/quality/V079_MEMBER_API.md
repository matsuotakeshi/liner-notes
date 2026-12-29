# 会員履歴のAPI文書と呼び出し図（v0.79、2026-12-29）

## 対象と読み方

[会員履歴の整理](V079_MEMBER_JOURNAL.md)に合わせて、79-14 の最初の対象を以下の3ファイルに限定した。
他の公開ヘッダーと実装内部の全関数を検査したことにはならない。

| ファイル | 対象 | 確認箇所 |
|---|---|---|
| `src/members.h` | 公開40関数、MemberAccess と MemberDraft のフィールド | ロックの寿命、参照の有効期間、予約済みID、承認と退会、読み書きの前提、失敗時の出力 |
| `src/member_journal.h` | 内部4関数 | レコード構築と書き込みの境界、記述子の所有者、失敗後の扱い |
| `src/member_snapshot.c` | 静的9関数と公開関数の定義1件 | 整理先へのアカウント先行出力、個別状態、同期と破棄 |

`members_compact` の宣言と定義を合わせると関数名は53件。呼び出し図で
`snapshot_account`、`snapshot_member_state`、`member_journal_write_row` への
直接の呼び出しを追える。図は対象ファイルに限定された静的な解析結果で、実行順や成功を示さない。
手元の Doxygen 1.18.0 では関数定義自身への参照も自己ループとして現れる。
実際の `members_compact` は再帰せず、2回のループを使ってID順に処理する。

## 生成と検査

Python 3.11 以上の開発環境に `scripts/quality/requirements.txt` の依存を用意し、
Doxygen と Graphviz の `dot` を PATH に置く。リポジトリのルートで以下を実行する。

```sh
make api-docs PYTHON=python3
```

- `Doxyfile` で `EXTRACT_ALL=NO`、`EXTRACT_STATIC=YES` とし、文書の欠落、引数、記載誤りの警告を失敗扱いにする。
- 毎回空の作業ディレクトリで生成する。C構文木から取り出した宣言・定義名とXMLを照合し、
  文書を削った結果としてXMLから関数ごと消えた場合も検出する。公開宣言がある `members_compact` の定義だけは
  Doxygenによる統合を認める。名前付き引数の重複、説明と戻り値の不足、参照先不明も検出する。
- ファイル別HTMLと、単一のSVG上の呼び出し元と3つの宛先を検査する。成功時に
  `build/quality/member-api.zip` を更新する。展開後は `html/index.html` から参照できる。
  手元で再実行して失敗した場合、既存のZIPは前回の結果のままなので終了値を確認する。
- Linux compatibility の GitHub-hosted `quality-baseline` で既存の動作比較に続いて実行し、
  同じ開発用成果物に含める。通常のビルド、パッケージ、局の運用、利用者向けマニュアルには生成ツールを要求しない。

## 変更前後の検査

- 基準 `b7078a1c`。宣言6件に実装と同じ引数名を補った。フィールドごとの説明に合わせて
  MemberDraft の連名宣言を分けた。この2点を正規化し、コメントを除いたCトークンと前処理指示が一致した。
- Windows UCRT64、GCC 16.2 で MemberDraft のサイズ262240、整列4、各オフセット0/4/8/12/93、
  MemberAccess のサイズ20、整列4、各オフセット0/4が前後で一致。通常ファイルの会員履歴17件も成功した。
  他のABIで同じ数値を要求しない。
- Doxygen 1.18.0、Graphviz 16.1.0 で公開ヘッダーの追記前の警告51件を確認し、追記後は0件。
  `make api-docs` の正常・異常系6件、実際のHTML・XML・SVGの生成と照合、ZIP整合性検査が成功した。
  表示要素だけで呼び出し線のない図、分割された図、存在しないリンク先も拒否する。
- CI対象判定の既存試験はWindowsで31件成功、3件スキップ。整形ツールの既存試験5件と、
  追加したPython 2本のRuff検査は成功した。GitHub上の結果とは区別する。
