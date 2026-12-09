# 外部表示リソースの設計

この文書は開発ブランチのRTBBS先行適用と全10端末UIの主メニュー差し替えを対象とする。原典の根拠は [端末表示リソースの原典調査](DISPLAY_REFERENCE.md) を参照。

## ファイルの解決

`runtime --display-dir DIR --display-local-dir DIR --menu --telnet PORT` で、同じ構造の標準と局固有のリソースを起動時に読む。個別に指定できる。各ディレクトリは信頼できるSYSOPが管理し、局固有分は配布先と分ける。明示指定したディレクトリが存在しない場合、検証は失敗する。

```text
common/ja/banner.txt
common/en/banner.txt
ui/rtbbs/ja/welcome.txt
ui/rtbbs/ja/systemnews.txt
ui/rtbbs/ja/birthday.txt
ui/rtbbs/ja/goodbye.txt
ui/rtbbs/ja/sysinfo.txt
ui/rtbbs/ja/menus/main.txt
```

検索順は、同じ言語の局固有UI・標準UI・局固有共通・標準共通。その言語に定義がない場合は英語を同じ順で探し、どこにもなければ既存の表示を使用する。読み込みや検証に失敗したときは、従来ファイルと組み込み表示で起動する。既存の `--menu-dir`、`--help-dir`、`--banner`、`--login-text-dir`、`--goodbye`、`--sysinfo` は引き続き受け付ける。旧テキストには新構文を適用しない。

`runtime --check-display-resources --display-dir DIR --display-local-dir DIR` は、起動と同じ検査を実行し、問題があればファイル、行番号、理由を標準エラーへ出して終了コード2を返す。リスナーやデータベースは開かない。反映には再起動が必要。元に戻すには新しい引数を外すか、事前に保存した局固有ディレクトリへ戻して再起動する。

## テンプレート

直接入力する文字はUTF-8。UTF-8 BOMは先頭で省略できる。CR・LF・CRLFは端末へのCRLFに正規化する。末尾の改行も明示的に書く。装飾以外の文字はそのまま出力する。

| 書式 | 意味 |
| --- | --- |
| `${BBS_NAME}`、`${USER_NAME}` | 局名（先行適用では `Liner Notes BBS`）と、認証済み会員の名前。未認証時の名前は空。 |
| `${CONNECTION_NO}` | 現在の接続番号。 |
| `${USER_NAME:L20}`、`${USER_NAME:R20}`、`${USER_NAME:C20}` | 最大20セルまでの文字列を左・右・中央寄せ。セル幅は現行端末UIに準じる。 |
| `${CONNECTION_NO:04}` | 数値を最小4桁までゼロ埋め。数字の上位桁を切り捨てない。 |
| `@IF IS_MEMBER@…@ELSE@…@ENDIF@` | 会員向けの表示を分ける。`IS_ADMIN`、`IS_SIGOP` も指定できる。`ELSE` は省略可。 |
| `@FG:CYAN@`、`@BG:+BLACK@` | 8色から前景・背景を選ぶ。`+` で高輝度。色名はBLACK、RED、GREEN、YELLOW、BLUE、MAGENTA、CYAN、WHITE。 |
| `@BOLD@`、`@UNDERLINE@`、`@BLINK@`、`@REVERSE@`、`@RESET@` | 装飾とリセット。装飾を使用した出力の末尾で必要に応じてリセットする。 |
| `@CLEAR@`、`@ERASE_LINE@` | 画面・行の消去。 |
| `@@`、`$$` | `@`、`$` を文字として表示する。例えば `$${USER_NAME}` を書くと `${USER_NAME}` 自体を表示する。 |

`--display-ansi` を指定した場合に限り制御マクロからANSIが出る。テキストは無装飾でも表示される。入力値は単一行として挿入され、制御文字と不正なUTF-8は `?` に置換される。入力値に含まれる記号は再展開しない。ベルは描画エンジン内で別能力として扱い、先行適用の端末経路では無効。任意の実ESC、OSC、DCS、ファイル参照は受け付けない。上限は1ファイル16 KiB、全読込1 MiB、条件8段、展開結果は終端を含め32 KiB。

主メニューでは `ui/<UI識別子>/<言語>/menus/main.txt` を使う。他UIのファイルにはフォールバックしない。各既存UIのコマンドと認可はそのまま使う。静的な案内を作る場合は、通常の操作キーに合わせ、無効な機能を掲載しない。`HAS_MAIL`、`HAS_CHAT`、`HAS_VAULT` は局の機能設定に基づく表示フラグ。`UI` と共通拡張の入口は従来の表示条件を維持する。

端末のUTF-8は維持する。残りUIのサブ画面と既定メニュー、日英メッセージの外部化、言語登録・会員設定、配色の会員設定、表示幅の追加検証、動的一覧とページャーの統合、通信文字コード、パッケージ配置は後続の実装範囲。
