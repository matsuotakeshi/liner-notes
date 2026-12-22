# 検索・新着巡回・未読管理

## 検索範囲を選ぶ

同じ範囲・投稿者・検索語で一覧から連続読書に切り替えるときは、`FIND` の条件をそのまま `SCAN ASC` または `SCAN DESC` の後に指定します。どちらも参照できる記事だけが対象です。

`SEARCH 検索語` は現在ボードの題名・本文検索です。複数ボードでは次を使います。

```text
FIND HERE alice *
FIND ALL * FreeBSD
FIND SUBTREE alice 設定
SCAN DESC SUBTREE * FreeBSD
```

現在のボードで全投稿者を対象に検索する例は `FIND HERE * FreeBSD` です。`FIND` と `SCAN` では、投稿者を絞らないときも投稿者欄の `*` を入力してください。

検索語に `*` 一文字を指定すると、`SEARCH *` は題名か本文に星印そのものを含む記事を探します。`FIND HERE * *` は投稿者と検索語の両方で絞り込みを外します。

`SEARCH *` looks for a literal asterisk in the title or body. In `FIND HERE * *`, the two asterisks leave both author and text unrestricted.

HEREは現在ボード、SUBTREEは現在ボードと子孫、ALLは閲覧可能な全ボードです。投稿者に `*` で全員、検索語に `*` で語句指定なしにします。検索結果の `+` は続き、番号は該当ボードへ移動して本文を表示します。非公開・取り消し・権限外の記事を検索から取得することはできません。

子ボードを含む新着一覧や検索では、記事があるボードごとに閲覧権限を確認します。親ボードを読めても、閲覧が制限された子ボードの記事は表示されません。

News and searches across multiple boards check read access on each article’s own board. Reading a parent board does not grant access to a restricted child.

検索結果の一覧では、候補を一定数調べるごとに区切ります。該当記事が表示されなくても、続きがある場合は `+` で次の範囲を確認できます。

A search page can be empty when the candidates examined so far do not match. If the menu offers a continuation, enter `+` to search the next range.

`SCAN [ASC|DESC] 範囲 投稿者 語句` で条件に合う記事を連続表示します。`FIND` は一覧を返します。同じ条件で本文を読み進めるには、記事番号の小さい順に `SCAN ASC`、大きい順に `SCAN DESC` を使います。Enter / CONTINUE、P、+N / -N、Fを使えます。Lは同じ記事を再表示し、Pは現在の読書方向を反転して前の候補へ進みます。移動中も開始時の範囲・投稿者・検索語を使います。STOP / 0 / Qは連続読書の終了で、接続終了ではありません。ページ停止中のQも連続表示を止めます。

## 未読を扱う

`UNREAD` で未読一覧、`NEW` で次の未読、`SEEN [番号]` で既読、`UNSEEN 番号` で未読へ戻します。`SEEN NEXT` は既読にして次へ進みます。`NOTES UNREAD` は未読のあるスレッドに絞り、`NEXTBOARD` は未読がある次の閲覧可能ボードへ移動します。現在のボードは飛ばし、末尾まで探すと先頭に戻って探します。ほかに該当するボードがなければ、現在のボードと記事の選択を保ちます。

`NEXTBOARD` はボード一覧の並び順に探します。番号順とは限りません。現在のボードに戻った時点で探索を終えます。

`NEXTBOARD` follows catalog order, which can differ from numeric order. The search stops when it reaches the current board again.

未読一覧のページを送っても既読にはなりません。親記事を既に読んでいても、閲覧可能な未読の返信があれば `NOTES UNREAD` にそのスレッドが出ます。`NEW` は表示中のページにかかわらず、対象の先頭の未読記事を開きます。

`NOTES UNREAD` includes a thread with a visible unread reply even if you have read the original post.

RTBBSで一覧に続きがあるときは `+` で次のページへ進みます。`NOTES UNREAD` では未読のあるスレッドへの絞り込みを、`UNREAD` や `TREE` では表示中の対象を引き継ぎます。

`SEEN` と `UNSEEN` で番号を指定できるのは、現在のボードで読める記事です。別のボードの記事を対象にするには、先にそのボードへ移ってください。非表示になった記事や取り消された記事の既読状態は変更できません。

既読は会員ごとに保存します。記事・返信・検索・連続表示の閲覧だけでは既読にしません。ボード一覧の未読件数とログイン時案内は、その会員の閲覧可能範囲によります。

### 一覧の見方

検索では一度に調べる記事数に上限があります。そのページに該当記事がなくても、続きが案内されていれば `+` で次を確認できます。

ボードやノートの一覧で未読件数が `-` と表示されるときは、件数を確認できていません。例えば、パスワードをまだ入力していないボードで表示されることがあります。未読がないと確認できた場合の表示は `0` です。

## 日付指定と前回確認日時

日付は `YYYY-MM-DD`、**サーバー設定タイムゾーンの午前0時以降**です。保存時刻と画面表示の基準は[日時設定](configuration.md)を参照してください。

| 操作 | 対象 |
|---|---|
| NEWS [ALL\|HERE] YYYY-MM-DD | 指定範囲の記事 |
| MAIL NEWS YYYY-MM-DD | 本人への受信メール。既読も含む |
| FILENEWS パス\|YYYY-MM-DD | 指定ファイルボードと子孫 |
| CHECK ARTICLES HERE\|SUBTREE\|ALL | 前回の記事確認日時以後 |
| CHECK MAIL | 前回のメール確認日時以後 |
| CHECK FILES [パス] | 前回のファイル確認日時以後 |

記事・メール・ファイルの確認日時は会員ごとに別々に保存します。巡回を開始しただけでは確認日時は進みません。巡回の開始時刻を上限にするため、巡回中に到着した項目は次回の対象になります。`CHECK NEXT` で続き、`CHECK CANCEL` で中止します。

確認日時は会員ごとに保存されます。記事のHERE・SUBTREEはボードと範囲ごと、ファイルは指定パスごとに分かれ、ALLやパス省略時の日時とは独立しています。同じ会員の複数接続から巡回を終えても、古い巡回の完了によって保存日時が巻き戻ることはありません。

メニューのAUTO方式では最後まで確認したときに日時を更新します。MANUAL方式では `CHECK DONE` で確定します。RAWの既定はMANUALです。途中中止・切断では日時を進めません。確認日時の保存に失敗した場合はAUTOを解除し、完了した巡回の条件を保持します。原因を解消してから `CHECK DONE` で再試行してください。設定は `CHECKMODE AUTO` / `CHECKMODE MANUAL`。新着巡回と記事の既読は別管理です。

MMMの `scanlist`、BIG-Modelの個人探索表、WWIVの `SCANSET`、絵理香K版の `ASET` は、同じ会員でも巡回先と順序を別々に保存します。たとえばWWIVで既定の巡回先に戻しても、絵理香K版で指定した順序は変わりません。MMMの巡回先と除外条件はまとめて保存します。保存エラーが出たら、`scanlist` で現在の設定を確認してください。

主画面や記事側のNで日付を空入力した場合は現在ボードの記事巡回です。保管庫では現在のファイルボードを使います。`BATCH MATCH` は現在ファイルボード内だけであり、配下新着検索の範囲とは異なります。
