# MMM風UIの使い方

ログイン前に、自由IDの局では `register 希望ID`、自動発行の局では `register` で[会員登録](accounts.md)を始めます。詳細申請は必要事項を入力して Y で確定し、その後でパスワードを設定します。承認待ちでも発行IDを控え、承認後に `login 発行ID` で接続してください。別のUIでも同じIDが使えます。

MMM・MASHのログイン前は、`login` だけを入力して次の案内でIDを指定することもできます。書式だけを確認するときは `login -?` を使います。

In MMM and MASH, enter `login` by itself to be prompted for your ID. Use `login -?` to see the syntax without starting a login.

実際に選択できるUIや機能は局の設定、接続状態、会員権限によります。MMM風UIはLiner Notesの独立実装です。端末はUTF-8です。

切り替えは主画面で `UI`、`UI 識別子`、`UI RESET`、`UI CANCEL` を使用します。編集・転送・Doorなどを終了して主画面に戻ります。局設定がFIXEDの場合は選択できません。MEMBERSは会員、ALLはゲストも接続中に選択できます。会員の希望は保存され、許可一覧が優先されます。[共通のUI設定](personal-settings.md#ui選択とmmm風ui)も参照してください。

## 操作とコマンド

**チャット**　`chat` で入室し、`/who` で接続中の回線を確認します。
`/wire 4 こんにちは` は回線4への電報です。送信前に宛先を確認してください。
部屋でコマンドの書き方を説明するには、`/say /who` と入力すると `/who` が発言になります。
この場合は `/say ` の5バイトも本文の上限512バイトに含みます。`/leave` で退室します。

In chat, `/who` lists connections. Check the line number before using `/wire 4 Hello`.
To say a command literally, use `/say /who`. The 512-byte UTF-8 limit includes
the five-byte prefix. Leave the room with `/leave`.

**保管庫の番号指定**　`filer` の `list` で番号を確認します。`info 12` は詳細の確認、`add 12` は一括転送への追加、`get 12` は単体の取得です。どれも番号を一つだけ指定します。一括転送では必要な番号ごとに `add` を繰り返してから `batch` を使います。転送方式の選び方は[ファイルの操作](files.md)を参照してください。

In `filer`, use `list` to find a file number. Use `info 12` for details, `add 12` to select the file for a batch, or `get 12` for a single download. Select one number per `add` command, then use `batch`.

**索引と本文の読書キー**　索引では `1`～`8` で表示中の行を選びます。本文で `1`～`9` を押すと返信番号の入力が始まります。残りの桁を入力して Enter で確定してください。本文では `>` で次へ、`<` で前へ、`X` で再表示、`i` で索引に戻ります。読書中は大文字と小文字を区別し、`f` で題名を検索し、`F` でその検索を続けます。

In the index, press `1` through `8` to open a displayed row. While reading, a digit from `1` through `9` starts a reply number. Finish with Enter. Use `>` and `<` to move, `X` to redisplay and `i` to return to the index. Use `f` to find a title and `F` to repeat the search.

本文で小文字の `l` を押すと、現在のノート内から次の未読を探し始めます。大文字の `L` ではノートを限定せず、現在の記事の次から探します。索引ではどちらもボードの先頭から未読を探します。

While reading, lowercase `l` starts looking for unread replies in the current note. Uppercase `L` starts after the current article across notes. From the index, both keys start at the beginning of the board.

本文で `+` または `j` を押すと、未読に限定せず次のノートを探します。`<` は返信からは同じノート内を戻り、親記事からは前のノートを探します。

While reading, press `+` or `j` to find the next note regardless of read status. Use `<` to move back within the current note from a reply or to look for the previous note from the base article.

記事番号と題名は空白またはタブで区切ります。例えば `retitle 12 New Plan` の題名は `New Plan` です。取り消しの確認語は `withdraw 12 confirm` のように小文字で入力します。番号だけの `withdraw 12` や、確認語の後に別の語を付けた入力では取り消しません。

英字のコマンド名は大文字でも小文字でも入力できます。たとえば `OPEN -i Music.Synth` と `open -i Music.Synth` は同じ操作です。ボード名などの引数は入力した大文字と小文字を保って各操作に渡します。

主メニューでは番号と英字コマンドのどちらでも移動できます。80桁では番号付きの主要機能を枠内の2列に表示し、補助コマンドを下にまとめます。40桁では各区画を左列の上から下、続いて右列の上から下の順で1列に表示します。60桁以上でも、長い項目が収まらない区画だけは1列になります。ノート・メール・保管庫・設定の枠では、その画面で使える操作を案内します。エディタの `?` は編集中の種類に合った日英の案内を表示します。

MMMの標準のメール画面と保管庫では、端末幅が59桁以下なら簡略版の枠、60桁以上なら通常の枠を使います。枠が変わっても入力できるコマンドは同じです。端末幅の通知がない場合は80桁として扱います。

主メニューの番号は `1 mail`、`2 notes`、`3 filer`、`4 chat`、`5 term`、`6 games`、`7 off` です。提供している機能は局の設定に従います。`/` で主メニュー、`.` で上位へ戻ります。設定画面から転送方式を確認する場合は主メニューへ戻って `filer` を開き、その画面で `protocol [方式]` を使います。

`6 games` で番号が不明と表示されたときは、一覧で利用できるゲームの番号を確認します。満員の場合は空きができてから再度選択してください。

In `6 games`, check the list for a valid game number. If all slots are busy, try again after a slot becomes available.

番号は今いる画面で意味が変わります。たとえば主メニューで `2` を入力すると `notes` と同じ一覧が開きます。そこで `1` を入力すると、メールではなく一覧の先頭のボードを選びます。MASHの番号は[MASH風UIの使い方](ui-mash.md)を参照してください。

`UI` を主メニューから選ぶと現在の端末UIと局が許可する候補を表示します。`UI 番号` または `UI 識別子` で切り替え、`UI CANCEL` で中止できます。FIXEDの局では切替候補を表示しません。会員の希望は即時保存します。`UI RESET` は局の既定に戻り、保存済み希望を解除します。未ログイン時の選択は接続中のみです。編集・転送・Doorなどの途中では切り替えません。局の既定はRTBBS風の `rtbbs` です。

MMM・MASH・KTBBS・BIG-Model・WANI-BBS・NET-COCK・VSの主画面では、`LN` で共通拡張を表示できます。署名は `LN SIGNATURE`、接続一覧は `LN ONLINE`、電報の受信可否は `LN TELEGRAM ON` / `LN TELEGRAM OFF` です。メール画面と保管庫でも `LN` で添付、検索、一括選択、転送再開の操作を確認できます。

`LN` だけを入力すると、その画面での使い方を確認できます。コマンド名は大文字・小文字のどちらでも入力できます。区切りには半角空白を使います。

| 画面 | 入力例 | 操作 |
| --- | --- | --- |
| 主画面 | `LN TELEGRAM OFF` | 電報の受信を止める。再開は `LN TELEGRAM ON` |
| メール | `LN FILES` | 自分の非公開添付一覧を見る |
| 保管庫 | `LN FIND Manual` | ファイルを検索する |

電報の設定値は `ON`、`OFF`、`on`、`off` のいずれかを指定します。`LN MANAGE` は主画面で全体管理者またはSIGOPが使えます。
管理報告の長い行は端末幅に応じて折り返します。空行はそのまま表示します。

管理画面では `info` の番号を省略すると現在のボードが対象です。全体管理者が会員一覧を開くときは `members`、特定の会員について確認するときは `member 番号` を使います。

In the management menu, `info` without a number selects the current board. Site administrators can use `members` to list members or `member NUMBER` to look up one member.

Long lines in management reports wrap to the terminal width. Blank lines are preserved.

局のFIXED/MEMBERS/ALLと許可一覧が保存値より優先します。禁止・未導入UIの希望は保持したまま既定へ戻ります。ログイン前にその接続で明示選択したUIは、ログイン時の保存値で上書きしません。保存に失敗すると通知します。

局が許可した場合に `UI mmm` でMMM風インターフェースを試せます。会員ログイン後、主メニューからメール、ノート、保管庫、チャット、設定、ゲームに進みます。案内は `?`、主メニューのコマンドごとの書式は `コマンド -?` です。`term` で `lang ja|en` と `size 列 行` を指定し、`save` で保存します。`load` で保存した言語とサイズを読み直せます。言語を変更してもページ停止の設定は維持されます。[以前の保存値を確認する方法](personal-settings.md)も参照してください。機能の提供条件は局の設定・利用権限に従います。

`new` はMMMで前回確認した時刻以降の閲覧可能な記事を巡回します。`scanlist` で現在の巡回先を確認し、`scanlist set #3 @synth #1` のように指定すると、会員ごとに最大64ボードを指定順に保存できます。`@syn*` や `@t?st` はアクセスラベルのパターン、`*` は閲覧可能な全ボード、`!#3` は除外です。`scanlist set -i #3 -x @syn* !#2` のように項目の前に `-i`（索引）または `-x`（新着がなければ索引）を指定できます。ワイルドカードは巡回開始時のボードと権限で評価します。`scanlist reset` または `scanlist -d` で閲覧可能な全ボードを対象に戻します。個人リストではアクセスを失ったボードを飛ばし、閲覧できる巡回先がなくなった場合は空の結果を表示します。

番号とラベルだけで巡回先を並べる場合、同じボードは一度だけ指定してください。番号とラベルが同じボードを指す場合も重複となり、以前の設定が残ります。

パターン指定では、除外条件を末尾に置いても先に適用します。複数の選択条件が同じボードに当てはまると、最初の条件で順番と表示方法が決まり、同じボードを二度巡回することはありません。

Exclusions apply first, even at the end of a pattern list. The first matching selection sets the position and mode for each board. Later matches do not add it again.

When listing individual boards by number or label, include each board only once. If a number and a label refer to the same board, the previous list remains in effect.

個人リストが空のときや末尾に達したとき、標準の巡回へ自動移行しません。
連続読書では、索引指定のあるボードでも新着記事を読みます。

An empty or exhausted personal list ends the scan without switching to the
default list. Continuous reading requests new articles even for boards marked
for index display.

`scanlist` の個人リストでは、先頭の番号が巡回順、`#` に続く番号がボード番号です。
ラベルがあれば `@` の後に表示し、索引指定の `-i` や `-x` は行末に表示します。

In a personal `scanlist`, the first number gives the scan order. The number
after `#` identifies the board. A label starts with `@`. The index options
`-i` and `-x` appear at the end of the row.

通常の `new` で `-x` を指定したボードは、最後まで調べて新着が1件もなかった場合にだけ索引に切り替わります。`new -n` の連続表示では索引に切り替わりません。

For a board marked `-x`, `new` shows the index only if the entire board has no new articles. Continuous reading with `new -n` skips the index.

巡回開始日時を一時変更しても、指定ボードの連続表示にはその日時を使いません。
例えば、基準日時より前の未読も読むには `open -n #3` のようにボードを指定します。

A temporary scan date does not restrict continuous reading on a single board.
For example, `open -n #3` includes unread posts on board 3 from before that date.

巡回先を番号で登録するときは、メニュー専用のボードやパスワードの入力が必要なボードを指定できません。登録後にこれらの条件に変わった場合、そのボードは巡回時に飛ばします。BIG-Model・WWIV・絵理香K版の巡回先は別々に保存されます。

`open -s @synth` と `open -x @synth` は、指定したボードの最初の新着記事を開きます。新着がなければ `-s` は元の画面へ戻り、`-x` は索引を表示します。 `@synth` は[全体管理者が割り当てるアクセスラベル](board-admin.md#mmm-access-label)です。従来の `#番号` と表示名も使えます。

通常の `new`、`new -n` または `open -s/-x` で本文を読み、主メニューで `off` を使うと、今回のログイン時刻が次回の基準になります。`off -n` と通信断では更新しません。`new -n` は前回の基準時刻から新着を連続表示します。`open -n #3` は指定ボードの未読、`open -n -a #3` は同じボードの既読を含めて表示します。連続表示中に `c` を押すと一時停止します。停止中は `c` または `C` で再開し、小文字の `q` または `/` で主メニューに戻ります。`setsequencer` で基準時刻を確認し、`setsequencer YYYY-MM-DD` または `setsequencer reset` で接続中だけ調整できます。

連続表示中に一度だけ `q` を押した場合は一時停止します。終了するには停止中にもう一度 `q` を押します。

During continuous reading, the first `q` pauses the scan. Press `q` again to exit or `c` to resume.

MMM・MASHで停止中に大文字の `Q` を押しても終了しません。終了には小文字の `q` を使います。
KTBBSの `N@` では、停止中の `Y` が再開、`N` または `0` が終了です。

In MMM and MASH, uppercase `Q` does not exit a paused scan. Use lowercase `q`.
At the KTBBS `N@` pause prompt, use `Y` to continue or `N` or `0` to exit.

ノートメニューの `retitle 番号 題名` と `withdraw 番号 confirm` は、選択中のボードの記事を対象とします。権限と共有ボードの扱いはRTBBS風UIと共通です。編集中の `s` で記事を下書きに保存し、`draft resume` で再開、`draft drop confirm` で削除します。投稿後も保存済みの下書きは残ります。

設定メニューの `find 語句`、`findfield 項目 語句`、`ingroup グループ番号` は、会員のプロフィールを検索します。`privacy 項目 private|members|monthday` は公開範囲の設定です。`monthday` は誕生日の月日だけを公開します。

`pfile` は接続中だけの10KiBのパーソナルファイルです。記事読書中の `s`、メールメニューの `save 番号` で本文を追加します。`pfile -t` で表示、`pfile -e` で編集、`pfile -d confirm` で消去できます。記事やメールの編集中は `g` で本文に取り込めます。

記事やメールを追記するときは、残り容量に本文全体が収まる場合だけ保存します。収まらない場合、保存済みの内容は変わりません。

When appending an article or a message, the entire text must fit in the remaining space. Otherwise the personal file stays unchanged.

開発版のMMM・MASHでは、バイナリを扱うときだけ `protocol zmodem` を選び、主メニューで `pfile -bin` を入力して端末から1ファイルを送信します。成功すると、従来のテキストと同じ一時領域（最大10 KiB）の内容を置き換えます。改行やNULもそのまま保持し、失敗時は直前の内容が残ります。`pfile -get` で端末へ `personal.bin` として取得できます。取得後も消えません。バイナリ保管中は表示、編集、記事・メールからの追記、本文への取り込みができません。中身が文章でも、バイナリとして受信したファイルは同じ扱いです。取り込みを拒否しても、編集中の本文と取り消し用の履歴は変わりません。`pfile -d confirm` で消去するか、`pfile -b` でテキストに置き換えます。ログアウトや切断で消えるため、必要なファイルは先に取得してください。

`pfile -b` でPC上のテキストを取り込めます。端末でログインし、MMMの保管庫またはメール画面で `protocol zmodem` か `protocol ymodem` を選びます。主メニューへ戻って `pfile -b` を入力し、端末のファイル送信を開始します。既定はZMODEMです。XMODEM系を選んだ場合は、ファイルの正確なバイト数を調べて `pfile -b バイト数` を使います。

UTF-8のテキスト1件を、受信時と改行変換後の両方で10,240バイトまで受け付けます。先頭のUTF-8 BOMを取り除き、改行をCRLFに揃えます。不正な文字コードや改行以外の制御文字を含むファイルは拒否します。成功すると現在の内容を置き換え、空ファイルなら消去します。中断や失敗時は元の内容を保持します。受信したファイルは保管庫・メール添付へ登録されず、ログアウト・切断で消去されます。

MMMとMASHでは、転送を開始した接続と会員の認証状態を受信の確定時に再確認します。接続が終了するか、途中で認証が失効した場合、受信内容は別の接続に引き継がれません。

MMM and MASH check that the same member is still signed in on the original connection before accepting a personal file. If the session closes or its authorization expires, the incoming file does not carry over to another session.

`regsign -e` で署名を編集し、エディタの `w` で保存します。`regsign -t` は確認、`regsign -d confirm` は消去です。`regsign -a` で有効にすると記事の返信とメールの送信時に自動で付けます。`regsign -n` で停止できます。自動署名は下書きに含まれません。送信時に本文と署名の合計が局の本文上限を超えたときは、本文か署名を短くしてから送信してください。

`notes` または主画面の `2` で最上位のボードを表示します。`[+]` のあるボードを番号で開き、メニューの `3` で直下の子ボードを選べます。`.` で上位へ戻り、`L` で一覧の続きに進みます。局間の共有ボードも同じ経路で開けます。

## 関連する共通機能

局が切り替えを許可している場合、主画面で `UI mash` を使うと、一覧の番号を覚えずに
MASH風へ移れます。パスワードを尋ねられている間は、切替コマンドを入力しないでください。

If the station allows switching, use `UI mash` at the main menu to select
MASH by name. Never enter a UI command at a password prompt.

[掲示板](boards.md) · [記事検索と未読](article-search.md) · [メール](mail.md) · [会話](conversation.md) · [保管庫と転送](files.md) · [ゲーム](external-games.md) · [WebUI](web-users.md) · [UI横断表](ui-comparison.md)

## ログイン後の画面

隔離Linuxの試用会員でログインし、80×24桁に設定したTelnetの端末出力を画像に描画しました。局の設定や権限により表示は異なります。

![日本語のメニュー](../assets/ui-mmm-ja.png)

![英語のメニュー](../assets/ui-mmm-en.png)

## 記事一覧の画面例

隔離したLinux検証環境のv0.76.4で試用会員と検証用の記事を使った実際の端末出力を、80×24文字の画像に描画しています。

![日本語の記事一覧](../assets/ui-mmm-articles-ja.png)

![英語の記事一覧](../assets/ui-mmm-articles-en.png)
