# MASH風UIの使い方

ログイン前に、自由IDの局では `register 希望ID`、自動発行の局では `register` で[会員登録](accounts.md)を始めます。詳細申請は必要事項を入力して Y で確定し、その後でパスワードを設定します。承認待ちでも発行IDを控え、承認後に `login 発行ID` で接続してください。別のUIでも同じIDが使えます。

このページはLiner Notes v0.76の独自実装を説明します。実際に選択できるUIや機能は局の設定、接続状態、会員権限によります。原典の完全な互換や公式移植を意味しません。端末はUTF-8です。

切り替えは主画面で `UI`、`UI 識別子`、`UI RESET`、`UI CANCEL` を使用します。編集・転送・Doorなどを終了して主画面に戻ります。局設定がFIXEDの場合は選択できません。MEMBERSは会員、ALLはゲストも接続中に選択できます。会員の希望は保存され、許可一覧が優先されます。[共通のUI設定](personal-settings.md#ui選択とmmm風ui)も参照してください。

## 操作とコマンド

**チャット**　入室後は `/w` または `/who` で回線を確認できます。
`/wire 回線番号 電文` でその相手に電報を送ります。`/say /w` は部屋の全員に
`/w` を発言する操作です。退室は `/leave` です。

チャット中は `! 4 こんにちは` と `/wire 4 こんにちは` のどちらでも、回線4に電報を送れます。送信前に回線一覧で宛先を確認してください。

In the room, `/w` and `/who` list connections. Use `/wire number message` for a
telegram. The command `/say /w` sends the literal text `/w` to the room.
Both `! 4 Hello` and `/wire 4 Hello` address line 4 in chat. Check the current line list before sending. The `!` shortcut accepts up to ten digits including leading zeros.

局が許可していれば、Telnetまたは内蔵SSHでログインし、主メニューで `UI mash` を入力します。操作中のUIは `UI` で確認できます。管理者は `--ui-allow rtbbs,mmm,mash` で候補に追加し、MASHを接続時の既定にするときは `--ui-default mash` を指定します。既定のRTBBS風は、設定で変更するまで維持されます。MASHの機能にはログインが必要です。

| 番号 | 操作 |
| --- | --- |
| 1 / 2 | `mail` メール / `bbs` 掲示板 |
| 3 / 4 / 5 | `setup` 通信環境 / `pprof [ID]` プロフィール / `filer` ライブラリ |
| 6 / 7 / 8 | `others` オンライン操作 / `off` 終了 / `whoami` 自分の情報 |
| 9 / 10 | `manual` 操作案内 / `map` ボード階層 |
| 12 / 13 / 14 | `readnews -n` ニュースの連続表示 / `new -n` 記事新着巡回 / `talk -n` 一行会議の未読巡回 |

`setup`（3）で `lang ja|en` と `size 列 行` を指定し、`save` で保存します。`load` で保存した言語とサイズを読み直せます。言語を変更してもページ停止の設定は維持されます。[以前の保存値を確認する方法](personal-settings.md)も参照してください。

`cmdlst` でコマンド一覧、`コマンド -?` で書式を確認します。`/` で主メニュー、`.` で一つ戻ります。「オンライン操作」の1は接続一覧（`who`、`w`）、2はチャット（`chat`、`c`）、3は一行会議、4はゲームです。ゲームはLiner Notes拡張で、ゲーム終了後はゲーム一覧へ戻ります。`version`（`v`）でLiner Notesの版を確認できます。

`! 接続番号 本文` は現在接続中の1人への電報です。接続番号は先頭のゼロを含めて10桁以内の正の整数で指定します。`$` または `$ 本文` でオンラインのSYSOPを呼び出します。受信設定、連投制限、チャットの有効・無効は局の共通設定に従います。チャット中は `/w` で接続一覧を確認できます。 `bye` も `off` と同様に接続を終了します。

`readnews` は局が指定したニュースボードの索引を開きます。 `readnews -n` は既読も含めて連続表示します。管理者がニュース用の公開ボードに `BOARDLABEL 番号 mash-news` を設定すると使えます。そのボードの閲覧・投稿権限は通常の[ボード設定](board-admin.md#mmm-access-label)に従います。 `sets` は記事巡回の基準日時の表示、`sets YYYY-MM-DD` と `sets reset` は接続中だけの変更です。

返信を読んでいるときの `p` は直接の親へ移動し、`w` は表示中の記事へ返信します。 `p` はLiner Notes拡張です。スレッド、記事の可視性、会員データ、[一行会議の部屋と既読位置](conversation.md)は他のUIと共通です。パーソナルファイルは同じ接続内でもMMMとMASHで別々に保持します。開発版のバイナリ受け渡しは[MMMの操作](ui-mmm.md)と共通です。

公開局の例で11番にあった局専用ダウンロード、お別れ文付き `bye`、複数宛先・強制・ファイル入力の電報、MASHの追加 `pfile` オプションは提供範囲外です。端末の文字コードは既存のUTF-8を使用します。

`bbs`・`map` で最上位のボードを表示します。`[+]` のあるボードを開き、メニューの `3` で直下の子ボードを選べます。`.` で上位へ、`L` で一覧の続きへ進みます。局間の共有ボードも同じ経路で開けます。

`new -n` の連続表示中に `c` を押すと一時停止します。停止中にもう一度 `c` を押すと再開します。巡回を終えて主メニューに戻るには、停止中に小文字の `q` または `/` を押します。

In a continuous article scan, press `c` to pause. Press `c` again to resume, or use lowercase
`q` or `/` at the pause prompt to return to the main menu.

## 関連する共通機能

ニュースの連続表示には小文字の `-n` を指定します。巡回基準日の例は `sets 2000-01-01` です。
日付の後に空白を加えると引数の上限を超えます。現在の設定は `sets` で確認できます。

Use lowercase `-n` in `readnews -n`. To set the scan date for this session,
enter `sets 2000-01-01` without trailing spaces. Enter `sets` to check the setting.

局が切り替えを許可している場合、主画面で `UI mmm` を使うと、一覧の番号を覚えずに
MMM風へ移れます。パスワードを尋ねられている間は、切替コマンドを入力しないでください。

If the station allows switching, use `UI mmm` at the main menu to select
MMM by name. Never enter a UI command at a password prompt.

[掲示板](boards.md) · [記事検索と未読](article-search.md) · [メール](mail.md) · [会話](conversation.md) · [保管庫と転送](files.md) · [ゲーム](external-games.md) · [WebUI](web-users.md) · [UI横断表](ui-comparison.md)

## ログイン後の画面

Liner Notes v0.76.4を隔離されたLinuxの検証環境で起動し、試用会員でログインしてUIを切り替えた実際の端末出力です。80×24の出力を画像に描画しています。局の設定や権限により表示は異なります。

![日本語のメニュー](../assets/ui-mash-ja.png)

![英語のメニュー](../assets/ui-mash-en.png)

記事への返信とメールで自動署名を使えます。自動署名は下書きに含まれません。送信時に本文と署名の合計が局の本文上限を超えたときは、本文か署名を短くしてから送信してください。

## 記事一覧の画面例

隔離したLinux検証環境のv0.76.4で試用会員と検証用の記事を使った実際の端末出力を、80×24文字の画像に描画しています。

![日本語の記事一覧](../assets/ui-mash-articles-ja.png)

![英語の記事一覧](../assets/ui-mash-articles-en.png)
