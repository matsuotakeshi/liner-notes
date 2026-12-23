# KTBBS風UIの使い方

ログイン前に、自由IDの局では `REGISTER 希望ID`、自動発行の局では `REGISTER` で[会員登録](accounts.md)を始めます。

このページはLiner Notes v0.76の独自実装を説明します。実際に選択できるUIや機能は局の設定、接続状態、会員権限によります。原典の完全な互換や公式移植を意味しません。端末はUTF-8です。

切り替えは主画面で `UI`、`UI 識別子`、`UI RESET`、`UI CANCEL` を使用します。編集・転送・Doorなどを終了して主画面に戻ります。局設定がFIXEDの場合は選択できません。MEMBERSは会員、ALLはゲストも接続中に選択できます。会員の希望は保存され、許可一覧が優先されます。[共通のUI設定](personal-settings.md#ui選択とmmm風ui)も参照してください。

## 操作とコマンド

局が許可しているときは、主メニューで `UI ktbbs` を選びます。接続時に `User ID` が出た場合はLiner Notesの会員IDを入力し、続く秘密入力でパスワードを入力します。入会の受付は局の設定に従います。既存の会員情報、記事、メール、既読状態は他のUIと共有します。

広い端末では、主メニュー・読書・ファイル・チャットの操作を分類した3段組みで表示します。端末が狭い場合は列数が減ります。操作キーは同じです。

| 入口 | 操作 |
|---|---|
| `R` 読書 | ボード番号・名前を入力。`?` で選択肢、`L` で続き。ボード内の `L` は記事一覧、`R` は題名から順次読書、`I` は記事IDを直接指定、`S` は投稿者または題名・本文検索。`R` では題名を1件ずつ確認し、Enterでその記事の本文を開きます。 |
| `E` 書込 | `W` 新規投稿、`R` 返信、`M` メール。題名を確認して本文を入力し、行頭の `//` だけで編集メニューへ。 `S` 送信、`L` 再読、`C` 追加、`0` 中止。 `save` はLiner Notesの下書き保存。 |
| `N` 新着 | 日付を省略すると保存済みの巡回位置を使用。 `YY/MM/DD` と `YYYY-MM-DD` を受け付けます。 `N@` で連続表示し、`C` または Ctrl+C で中断、`Y` で続行。 |
| `M` メール | Enterで順次読み出し、`L` で送信・受信一覧。 `I ID` 直接閲覧、`R ID` 返信、`K ID` 削除確認、`S 語句` 検索。添付一覧・転送・下書きには `files`、`upload`、`get`、`getall`、`resume` も使えます。 |
| `F` 保管庫 | パスまたは一覧の番号で選択。 `L` 一覧、`S` 検索、`N 日付` 新着、`X/Y/Z/M` 転送方式、`U` 登録、`D` 取得。 `cd`、`resume`、`add`、`batch` で追加の保管庫操作。 |
| `C` チャット | そのまま発言。 `W` 接続者一覧、`T 接続番号` で個別に送信、`S` SYSOP呼び出し、`//` で退出。 |
| `I` 設定 | `lang ja` または `lang en`、`size 列 行`、`pager on` または `pager off`。`save` で会員設定を保存。 |
| `!` Liner Notes拡張 | `games`、`talk`、権限を持つ利用者の `manage`、記事の `draft resume`。ゲーム終了後はゲーム一覧へ戻ります。 |

記事一覧の左端はそのページ内の選択番号で、`#` 付きの番号が記事IDです。本文の読書中は Enterで次へ、`P` で前へ、`R` で返信します。本文を表示したあとは `D` で返信元へ移動できます。本文のページ停止中は Enterまたは空白で続き、`0` でページ表示を中止します。主メニューの `?` で案内を再表示し、`G` で接続を終了します。

新着一覧では、番号でそのページの記事を選べます。Enter で順に読む場合は、新しいページごとに先頭の記事から始まります。続きがあれば `L` で次のページへ進めます。

In the new article list, select a row by number. Enter starts with the first article on each new page. Use `L` to advance when another page is available.

新着一覧の番号を直接指定しても、Enter で順に読む位置は進みません。通常の記事一覧で `#` 付きの記事IDを指定したときは、そのボードの記事だけを開けます。

Selecting a row by number in the new article list leaves the Enter cursor in place. In the regular index, a `#` article ID must belong to the selected board.

`N@` の中断中は、`Y` で再開、`N` または `0` で主メニューへ戻ります。

日付を指定して連続表示するには、主メニューで `N @ 2026-12-22` のように入力します。`N` の後で日付を聞かれた場合は `@ 2026-12-22` と入力できます。

During an `N@` scan, press `C` to pause. At the prompt, press `Y` to continue or `N` or `0` to exit. To start continuous reading from a date, enter `N @ 2026-12-22` at the main menu or `@ 2026-12-22` at the date prompt.

KTBBS風の端末モードでは会員認証が必要です。利用できる機能や公開範囲は局の設定と共通のアクセス権に従います。このUIはUTF-8を使います。DOS版の通信制御や旧ゲストIDの自動発行はありません。

`R` → `?` で子・孫を含む利用可能な全ボードを表示し、`L` で次ページへ進みます。一覧に表示された永続ボードIDを指定します。`#ID` の書式も使えます。`0` で戻ります。`B` は互換用の子ボード一覧です。局間の共有ボードも通常一覧から直接開けます。

## 関連する共通機能

本文のページ停止中は Enter または空白で次へ進みます。`0` で途中で打ち切ると、
その読書操作では既読の更新を要求しません。すでに読んだ記事を未読に戻す操作ではありません。

At an article page break, press Enter or Space to continue. Leaving early with `0`
skips the read receipt for this view. Previously read articles stay read.

[掲示板](boards.md) · [記事検索と未読](article-search.md) · [メール](mail.md) · [会話](conversation.md) · [保管庫と転送](files.md) · [ゲーム](external-games.md) · [WebUI](web-users.md) · [UI横断表](ui-comparison.md)

## ログイン後の画面

Liner Notes v0.76.4を隔離されたLinuxの検証環境で起動し、試用会員でログインしてUIを切り替えた実際の端末出力です。80×24の出力を画像に描画しています。局の設定や権限により表示は異なります。

![日本語のメニュー](../assets/ui-ktbbs-ja.png)

![英語のメニュー](../assets/ui-ktbbs-en.png)

## 記事一覧の画面例

隔離したLinux検証環境のv0.76.4で試用会員と検証用の記事を使った実際の端末出力を、80×24文字の画像に描画しています。

![日本語の記事一覧](../assets/ui-ktbbs-articles-ja.png)

![英語の記事一覧](../assets/ui-ktbbs-articles-en.png)
