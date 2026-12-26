# 絵理香K版風UIの使い方

絵理香K版風UIは、当時の稼働局の通信記録を基にしたLiner Notesの端末UIです。局の設定で許可されていれば、主画面から `UI erika-k` で切り替えられます。既定にする場合は起動設定で `--ui-default erika-k` を指定します。[端末UIの選択と起動設定](ui-comparison.md)も参照してください。

## 主画面

番号とダイレクトコマンドの両方を使えます。コマンド名の大文字・小文字は同じ扱いです。

|キー|操作|
|---|---|
|`1` / `BM`|ボード・フォーラム|
|`2` / `FM`|ファイル保管庫|
|`3` / `MAIL`|電子メール|
|`4` / `C`|回線一覧、電報、チャット|
|`6` / `MODE`|端末・会員設定|
|`7`|SYSOP宛メール|
|`9` / `BYE`|接続終了|
|`A` / `ASET`|未読巡回の開始／巡回順の確認と設定|
|`MA` / `T` / `V`|ボードマップ／現在のボードの未読／接続履歴|
|`H` / `?` / `GUIDE`|案内／主メニューへ復帰|

自分の接続履歴を開くときは `V`、続きの案内が出たときは `V +` を入力します。

Use `V` to open your connection history. Enter `V +` when the menu offers another page.

ログイン前の `0` で入会します。自由IDの局でのみ希望IDを入力します。自動発行されたIDは[承認後のログイン](accounts.md)にも使います。

以下は v0.78 の80桁×24行のTelnet出力例です。長いアペンド表示は冒頭の24行を掲載しています。

![絵理香K版風UIの主メニューの端末出力（日本語）](../assets/ui-erika-k-main-ja.png)

## フォーラムとアペンド

絵理香K版で接続を開始すると、局のバナーと歓迎文が表示されます。接続中に別のUIから切り替えた場合、これらは再表示されません。

The station banner and welcome message appear when you connect with ERIKA-K. Switching to ERIKA-K during a session skips this greeting.

全体の構成を見るには `MA` を使います。ボードマップは閲覧できる子ボードも一覧に含め、深さを字下げで示します。フォーラムを開くと、配下のボードを一覧できます。

Use `MA` for a map that includes visible child boards. Indentation shows their depth. Open a forum to see its own boards.

アペンドの本文を読み込んでも、掲示板で選択中の記事はそのアペンドに切り替わりません。

Loading an append keeps the current board selection and does not select the reply as the current article.

既読の記録はベース記事、各アペンドの本文ごとに行います。会員が本文を最後まで出力すると、
BBS側の送信待ちが解消してから、その記事の既読を記録するよう要求します。
続きが残ったまま表示を中断した場合、その先のアペンドまで既読にはなりません。

For members, the base post and each append have separate read marks.
After the last page of a post, the BBS waits for its output queue to drain
before requesting that mark. Stopping early leaves later appends untouched.

`BM` で番号を選びます。続きがある場合は `MORE` で次のページを開きます。番号は今のページの行を指します。`+` の付いたボードは `SUB` で下位を開けます。親ボードの記事は `BX` で一覧表示します。フォーラム一覧の空行は上位、`/` は主画面に戻ります。`BJ #ID` は一覧に表示された永続ボードIDで直接開く操作です。

`BX` はベース記事単位の一覧です。`*` は未読本文のあるスレッド、角括弧内の数は閲覧できるアペンド数です。`BR ID` で本文を続けて読み、`BR ID FROM` で指定記事ID以降から読みます。`BW` は新規投稿、`APPEND` または `REPLY` は開いているベースへの返信です。`BKILL ID` は削除の確認を開きます。記事を削除できるのは共通の権限を満たす場合です。

出力停止の案内ではEnterまたは `MORE` で続け、`Q` または `Z` で中断します。まだ表示していない本文は未読のままです。`A` の巡回順は `ASET 3 8` のように永続ボードIDで保存します。`ASET ALL` は可視カタログ順に戻す操作です。`ASET` だけで今の巡回順を確認できます。長いボード名は端末幅に合わせて折り返します。

![ベース記事とアペンドを続けて表示する端末画面（日本語）](../assets/ui-erika-k-append-ja.png)

エディタはLiner Notes標準です。本文入力は単独の `.` で終了します。編集画面で `p` は本文表示、`i` は行挿入、`d` は行削除、`r` は置換、`s` は下書き、`w` は保存、`q` は破棄です。`?` で詳しい書式を確認できます。

## 回線・電報

`C` を開き、表示された接続番号を入力して宛先を選びます。電報画面では `9` も宛先の番号です。電文入力で空行を入れると宛先の選択を取り消し、電報画面に戻ります。`S ON` / `S OFF` は受信設定、`A` / `B` はベル設定です。`P ひとこと` はその接続の一行プロフィール、Enterは回線一覧の再表示です。`X` → `0` で共通チャットに入り、`..` で電報画面へ戻ります。宛先が操作中・受信拒否・切断の場合はその旨を表示します。

![CALLの電報メニューと回線一覧の端末出力（日本語）](../assets/ui-erika-k-call-ja.png)

## メール・ファイル・拡張

- メールは `MX`、`UNREAD`、`MR ID`、`MW ID`、`REPLY ID`、`SENT`、`MKILL ID`。削除には確認が必要です。
- ファイルは `FJ PATH`、`FX`、`FR ID`、`TEXT ID`、`FIND 語句`、`FW`、`GET ID`。方式は `PROTOCOL`、一括取得は `ADD ID` と `BAT` です。局の許可と導入済みの転送方式に従います。
- `MODE` で端末サイズ、日英表示、ページ停止、ANSI、メニュー表示量を設定できます。絵理香K版のベル、メニュー表示、ANSIの設定は、同じ会員がWWIVで使うメニュー設定とは別に保存されます。`PASS` はパスワード変更です。変更を取り消すには、現在のパスワード、新しいパスワード、確認のいずれかの入力時に `/CANCEL` と入力します。
- `LN` は拡張案内、`LN GAMES` はDoor、`LN TALK` は一行会議、`TOPIC` は短文伝言です。メール添付・転送再開・管理の案内は該当画面の `LN` から開きます。

Enter `PASS` to change your password. At any password prompt, enter `/CANCEL` in uppercase to cancel the change.

JUNK、全員宛電報、追加チャットルーム、旧ASETマクロ、BXS・BWX・FXS・FWXの詳細動作、絵理香固有のエディタは保留しています。

<div lang="en" markdown="1">

## English quick guide

Choose `UI erika-k` if the site allows it. Use `BM` to select a board, `SUB` for its children, `BX` for a thread index, and `BR ID [FROM]` to read the base and appendices. Use `APPEND` to reply. `T` lists unread threads in the current board, while `A` runs the personal tour. At a stop prompt, press Enter to continue or `Q` to stop. Your bell, menu and ANSI settings here are independent of the WWIV menu settings. In `CALL`, choose a listed line to send a telegram, `S ON|OFF` to change receipt settings, and `X` then `0` for chat. In the telegram menu, `9` selects line 9. Leave the message blank to cancel. Enter `..` to leave chat. `MAIL`, `FM`, `MODE`, and `LN` open the other services.

![Erika-K style main menu in English](../assets/ui-erika-k-main-en.png)

![Base article and appendices in English](../assets/ui-erika-k-append-en.png)

![CALL menu and active connections in English](../assets/ui-erika-k-call-en.png)

</div>
