# WWIV風UIの使い方

ログイン前に、自由IDの局では `REGISTER 希望ID`、自動発行の局では `REGISTER` で[会員登録](accounts.md)を始めます。

`UI wwiv` でWWIV風UIに切り替えます。日本のWWIV稼働局の操作資料を参考にした端末UIです。主画面では `[1][General]:` のように現在の掲示板を表示します。各コマンドはEnterで確定します。

## 掲示板とファイルの操作

掲示板・メールを扱うBBSと、ファイルを扱うPDSとでは、一部のキーの意味が変わります。

| キー | BBS | PDS |
| --- | --- | --- |
| `*` | 閲覧できる掲示板の一覧 | 閲覧できるPDSディレクトリの一覧 |
| 番号 | 掲示板を選択 | 一覧に表示されたディレクトリを選択 |
| `S` | 読書開始位置または検索語の入力 | ファイル名検索 `S 名前` |
| `N` | 設定したボードの新着巡回 | 新着ファイル |
| `Q` | 現在の掲示板の新着巡回 | 選択していた掲示板へ戻る |
| `T` | PDSへ移動 | |
| `D` | 端末設定 | ダウンロード |
| `X` | メニュー表示切替 | バッチ待ち行列 |
| `L` | 本日の接続履歴 | ファイル一覧 |
| `P` | 新規投稿 | 新着ファイルの基準日 |
| `?` | 現在の操作案内 | 現在の操作案内 |

BBSの主画面で `$` を入力すると、パスワードを変更できます。現在のパスワード、新しいパスワード、確認の順に入力します。途中で取り消すときは `/CANCEL` を大文字で入力してください。

Enter `$` on the main BBS screen to change your password. Enter the current password, then the new one twice. Type `/CANCEL` in uppercase at any of these prompts to cancel.

BBSの主画面では `L` で本日の接続履歴を開き、続きの案内があれば `L +` で次のページを読みます。PDSでは `L` はファイル一覧です。

From the BBS main screen, use `L` for today’s connections and `L +` when another page is available. In PDS, `L` lists files.

## 掲示板の読み書き

巡回中の本文の読み込みや新規投稿が完了しても、通常の読書で選んでいたボードと記事は切り替わりません。

Reading a message or completing a new post during a scan preserves the regular board and article selection.

巡回中に記事番号を入力したときや `R` で再読するときは、その時点で巡回しているボードの記事を開きます。
別のボードの記事を読むには、`Q` で読書を終了し、目当てのボードを選んでください。
巡回中の題名一覧、投稿、返信も巡回先が対象です。全ボード巡回で B を押して次のボードへ進むと、前のボードの検索語や続きの位置は引き継ぎません。

During a scan, titles, posts and replies refer to the board being read. In an all-board scan, B advances to the next board and clears the previous search and reading position.

During a scan, entering an article number or pressing `R` to reread a message
uses the board currently being scanned. To read an article on another board,
exit the reader with `Q` and select that board.

`*` の一覧には閲覧可能な子・孫ボードとBBS間共有ボードも含まれます。`MORE` で次ページを表示できます。掲示板番号を入力して移動し、`ST` で記事題名一覧を表示します。題名の `*` は未読、`+` は自分の投稿を示します。本文は記事番号で開きます。

読書中のEnterで次の記事、`T` で題名一覧、`R` で再読、`Q` で終了です。`A` は投稿者へのメール、`REPLY` は掲示板で現在の記事に返信します。`P` は新規投稿です。主画面の `R 番号` は確認して自分の記事を取り消す操作です。

`N` の既定巡回対象は閲覧できるボードです。`D` で設定画面に移り、引数なしの `SCANSET` で現在の対象を確認できます。確認だけでは巡回を開始しません。`D` → `SCANSET SET 1,3` などで対象ボードを保存できます。`SCANSET RESET` は既定に戻します。全ボード巡回中は `B` で次の対象へ進みます。既定の巡回対象には閲覧できる子ボードも含まれます。一覧だけを見た記事や、ページ送りの途中で中断した記事は未読のままです。

本文の最後まで出力すると、BBS側に送信待ちのデータがなくなってから既読の記録を要求します。端末での表示完了を確認する仕組みではありません。

## 端末画面の例

v0.78 の80桁×24行のTelnet出力例です。PDSで転送が有効な場合、画面下部の `D` で取得、`U` で登録、`RESUME` でZMODEM登録の再開を選べます。利用できるメニュー項目は局の設定と会員権限で変わります。

![BBSの主画面（日本語）](../assets/ui-wwiv-bbs-ja.png)

![PDSの主画面（日本語）](../assets/ui-wwiv-pds-ja.png)

## エディタとメール

題名を入力してから本文を書きます。`/EX` で編集操作へ、`/ES` で保存・送信、`/ABT` で破棄、`/HELP` で操作を表示します。`/LI` で一覧、`/ADD` で入力再開、`/CLR` で本文消去、`/RL 本文` と `/SU/旧/新/` で最終行を編集できます。`/DRAFT` で通常の投稿やメールの下書きを保存できます。エディタを抜けた後、記事は `DRAFT RESUME`、メールは `LN RESUME` で再開します。

`/RL` で置き換わるのは入力済みの最終行だけです。題名と前の行はそのまま残ります。

`/RL text` replaces only the last line of the draft. It leaves the title and earlier lines intact.

`E` だけを入力すると宛先の入力に進みます。送信を取りやめるには宛先欄で `/CANCEL` と入力します。削除・送信取消の確認では `Y` だけを入力したときに処理を依頼します。

`M` は受信箱、`E 会員ID` はメール作成、`F` はSYSOPへのメール、`K` は送信一覧です。受信読書中の `I` は次の未読、`R` は再読、`A` は返信、`D` は表示中のメールの削除です。返信後も元メールが残ります。送信一覧の `K 番号` は未読の送信メールを確認付きで取り消します。添付はメール画面の `LN` を参照してください。

## PDSとバッチ転送

`*` でディレクトリを表示して番号で選ぶと、`L`、`S 語`、`F 語`、`N` はその場所を対象にします。
続きがあるときは `MORE` で次のページへ進みます。たとえば `S txt` の後の `MORE` は同じ名前検索の続きです。

In PDS, use `*` and a directory number to choose where to list files, search by
name or description, or check for new files. When another page is available,
`MORE` continues the listing or search with the same criteria.

同じファイル番号を再度追加しても、件数や合計に二重計上されません。選択していない番号を除外しても、待ち行列は変わりません。表示サイズは追加時に取得した情報です。

`B 番号` はファイル情報、`F 語` は説明文検索です。`P 2026-12-04` のように新着ファイルの基準日を設定します。以前の日付に戻してから `N` で探し直すこともできます。存在しない日付を指定しても前の基準日は変わりません。BBSの `X` で切り替えるメニュー表示とは別に会員ごとに保存されます。

転送対応の接続では `D 番号` で詳細と方式選択、`U 説明` でファイル登録を開始します。転送方式は表示されたものから選びます。`RESUME` はZMODEM登録再開です。

`X` の待ち行列では `A 番号` で追加、`L` で対象と合計サイズ、`D 番号` で除外、`C` で消去します。`Y` で転送、`O` で全件の成功後に切断を選択できます。転送時は現在の権限で再検査します。中断した対象は完了扱いになりません。未完了のファイルが残っていれば自動切断しません。再試行後に切断したいときは改めて `O` を選びます。

## 設定と拡張

`D` または `Y` から `lang ja|en`、`size 80 24`、`PAGER ON|OFF`、`ANSI ON|OFF` を設定します。言語・サイズ・ページ停止は `save` で共通設定へ保存します。WWIVのメニュー表示、ANSI装飾、巡回対象、PDSの基準日は会員ごとに保存します。 `L` で表示される会員範囲は接続履歴の権限に従います。接続時間に上限がある場合は主画面に残り時間を表示します。

残り時間は接続開始時から数えます。ログインすると、会員レベルに応じた上限が適用されます。制限後の猶予時間は表示に含めません。上限がない場合や全体管理者には残り時間を表示しません。

`C` はSYSOP呼び出し、`CHAT` は共通チャットです。 `.` から登録済みのDoorを利用できます。 `LN`、`TALK`、`TOPIC`、`UI` も利用できます。投票、マクロ、同報メール、旧外部アプリケーション仕様、旧通信ソフトとの互換は対象外です。

<div lang="en" markdown="1">

## English quick guide

`UI wwiv` selects the profile. In BBS mode, `*` lists boards, `ST` lists titles, `N` scans subscribed boards, and `Q` scans only the current board. In reading mode `Q` exits, `A` sends personal mail, and `REPLY` posts a board reply. Use `/ES` to send, `/EX` to enter the editor, and `/ABT` to cancel.

`T` enters PDS and `Q` returns to the selected BBS board. In PDS, `L` lists files, `S name` searches filenames, `F text` searches descriptions, `D ID` downloads, and `X` opens the batch queue. Use `P YYYY-MM-DD` to move the new-file date back and `N` to scan again. This date is independent of your BBS menu preference. The queue uses `A ID` to add a file, `Y` to transfer, and `O` to disconnect after successful completion. Enter `?` for the current menu.

![BBS main menu in English](../assets/ui-wwiv-bbs-en.png)

![PDS main menu in English](../assets/ui-wwiv-pds-en.png)

</div>
