# BIG-MODEL風UIの使い方

ログイン前に、自由IDの局では `REGISTER 希望ID`、自動発行の局では `REGISTER` で[会員登録](accounts.md)を始めます。

BIG-Model風UIはLiner Notesの独立実装です。実際に選択できるUIや機能は局の設定、接続状態、会員権限によります。端末はUTF-8です。

切り替えは主画面で `UI`、`UI 識別子`、`UI RESET`、`UI CANCEL` を使用します。編集・転送・Doorなどを終了して主画面に戻ります。局設定がFIXEDの場合は選択できません。MEMBERSは会員、ALLはゲストも接続中に選択できます。会員の希望は保存され、許可一覧が優先されます。[共通のUI設定](personal-settings.md#ui選択とmmm風ui)も参照してください。

## 操作とコマンド

対応版で局が許可していれば、ログイン後の主メニューで `UI big-model` を入力します。接続時に `ID >` が出た場合は、既存の会員IDでログインします。入会の可否は局の設定に従います。

| 場面 | 操作 |
|---|---|
| 主メニュー | `B` SIG・掲示板、`M` メール、`P` 保管庫、`C` チャット、`T` 電報、`U` 設定、`W` 接続一覧、`E` 終了。コマンドはEnterで確定。 `?` または `H` で案内。 |
| SIG | ページに表示された番号で選択、`L` で続き、`0` で上位、`/` で主メニュー。ボードの `B` は配下のSIG・ボード。 |
| 記事 | `R` 一覧、`R 番号` 本文、`W` 新規、`A` 表示中の記事に返信、`S 語句` 検索。本文では `N/P` で記事番号順に移動、`G` で返信元、`0` で戻る。編集は本文を `.` だけの行で閉じてから `w` で保存。 |
| 新着 | 主メニューの `N` は未読、`O` は既読を含む見出し、`X` は個人探索表を使わない全SIG。ボード内の `N` はそのボード、`X` は配下。日付を指定するとその日以降の一覧。 `Q` で中断し、主メニューの `N resume` で再開。 |
| 電報 | 主メニューで `T`、掲示板・チャットで `!`。一覧から宛先番号を入力し、UTF-8で21文字までの電文を送ります。 `/CANCEL` で中止。チャット終了は `/leave`。 |
| メール | `R [番号]` 一覧・本文、`N` 未読、`W 会員ID` 新規、`A 番号` 返信、`K 番号 confirm` 削除。添付は `files`、`upload`、`get`、`getall`。メール下書きは `resume`、一括添付は `resumebatch` で再開。 |
| 保管庫 | `L` 一覧、`S パターン` 検索、`I 番号` 詳細、`D 番号` 取得、`U [説明]` 登録、`R` 再開。 `protocol` で方式選択、`add` と `batch` で一括取得。 |
| 端末設定 | `1` メニュー表示量、`2` パスワード、`3` プロフィール、`4` 会員一覧、`5` 探索日仮設定。 `6 #2 #1` で探索順を保存、`6 RESET` で解除、`7` で個人設定、`8` で既定を表示。 `9 ON/OFF` は共通の個別トーク受信設定、`10 方式` は転送方式。 |
| Liner Notes拡張 | 主メニューの `+` から `talk`、`games`、`manage`、`draft`。ゲーム終了後はゲーム一覧に戻ります。 |

主メニューでは角括弧内のキーを入力します。画面幅に応じて列数が変わります。`N resume`、`+`、`LN` 等は枠の下から確認できます。端末設定 `U` → `1` で通常表示と熟練者向け表示を切り替えます。熟練者向け表示でも `H` または `?` で主メニューを確認できます。管理の項目は局の権限に応じて表示されます。

新規記事と返信を同じ段に並べます。最低5桁の `NUM` が記事IDで、大きな番号もそのまま表示します。狭い端末では題名を次の行に表示します。題名末尾が `~` のときは、記事本文で題名全体を確認できます。日時は局のタイムゾーンです。返信の親子関係と既読は他のUIと共有し、見出し表示だけでは既読にしません。日時仮設定は接続中の探索にだけ反映します。

旧来の自動ダウンロード、アンケート、ハムレット、BigMAP専用の動作は未対応です。端末入出力は既存のUTF-8を使います。

`B` で最上位のSIGを表示します。`[+]` のあるボードで `B` を選ぶと直下の子ボードを一覧できます。`0` で上位へ戻り、`L` で続きのページへ進みます。局間の共有ボードも同じ経路で開けます。

## 関連する共通機能

新着一覧で `L` を入力すると、現在のボードの続きがあればそのページへ進みます。
続きがなく、個人探索表に次のボードがあれば、そちらの先頭へ進みます。

端末設定で `6 #2 #1` と入力して保存し、`7` で順序を確認できます。解除するときは `6 RESET` と入力します。MMM・MASH の `scanlist` の設定は変わりません。

In terminal settings, enter `6 #2 #1` to save the board order and `7` to check it. Use `6 RESET` to clear the BIG-Model list. This leaves the MMM and MASH scan list unchanged.
Enter は一覧の記事を順に開き、表示分を読み終えると `L` と同じように進みます。

In the news list, `L` continues on the current board before moving to the next board
in your personal list. Enter opens the listed articles in order, then advances like `L`.

本文のページ停止中は Enter または空白で次へ進みます。`Q` で途中で打ち切ると、
その読書操作では既読の更新を要求しません。すでに読んだ記事を未読に戻す操作ではありません。

At an article page break, press Enter or Space to continue. Leaving early with `Q`
skips the read receipt for this view. Previously read articles stay read.

[掲示板](boards.md) · [記事検索と未読](article-search.md) · [メール](mail.md) · [会話](conversation.md) · [保管庫と転送](files.md) · [ゲーム](external-games.md) · [WebUI](web-users.md) · [UI横断表](ui-comparison.md)

## ログイン後の画面

隔離Linuxに試用会員でTelnet接続し、80×24桁で表示した主メニューです。局の設定や権限により表示は異なります。

![日本語のメニュー](../assets/ui-big-model-ja.png)

![英語のメニュー](../assets/ui-big-model-en.png)

## 記事一覧の画面例

同じ隔離環境で、検証用の記事を読み込んだときの80×24桁の表示です。

![日本語の記事一覧](../assets/ui-big-model-articles-ja.png)

![英語の記事一覧](../assets/ui-big-model-articles-en.png)
