# 会員間メールと添付

MMMのメール画面では `send 会員ID` で新しいメールの作成を始めます。
宛先を指定しただけでは送信されません。相手を確認できたら題名と本文を入力します。

In the MMM mailbox, use `send memberID` to start a message. After the BBS
resolves the recipient, enter the subject and body. Selecting the recipient
alone does not send mail.

MMM風UIのメール画面では、`find 語句` で本文と題名を検索し、`news YYYY-MM-DD` で指定日以降の受信メールを表示します。`notify on|off` は会員の通知設定を変更します。送信者は相手が未読の間だけ `killmail 番号 confirm` で送信を取り消せます。送受信の両方の一覧から外れ、添付へのアクセスも取り消されます。

MMMのメール画面では `read 12` と番号だけの `12` は同じメールを開きます。`delete 12 confirm` は受信したメールの削除、`killmail 12 confirm` は未読の送信メールの取消です。実行前に対象番号を確認し、確認語は小文字の `confirm` を入力してください。

In the MMM mailbox, `12` is shorthand for `read 12`. Use `delete 12 confirm` to delete received mail or `killmail 12 confirm` to retract an unread message you sent. Check the message number first and enter `confirm` in lowercase.

MMMで受信・送信・未読の一覧や検索結果に続きがあるときは、`more` で次のページを表示します。
同じ一覧の続きを見るために、検索語や日付を入力し直す必要はありません。

In MMM, enter `more` when another page is available. The next page keeps
the mailbox selection and any search term or date used for the listing.

## 読む・返信する

メール画面の `R` はUIによって異なります。NET-COCKの `R 7` は7番のメールを開き、
KTBBSの `R 7` は7番への返信に進みます。WWIVの `R` は表示中のメールを読み直し、
`A` は受信メールへの返信です。削除や送信取消の確認は、対象を確かめてから行ってください。

In the mailbox, `R 7` opens message 7 in NET-COCK and starts a reply to it in KTBBS.
In WWIV, `R` rereads the current message and `A` replies to incoming mail.
Check the target before confirming deletion or retraction.

標準表示では、RTBBSのメール一覧と添付一覧は続き位置が `0` なら末尾です。
MMMの添付一覧では、続きがあるときだけ `files` と続き位置が表示されます。

With the default screens, a cursor of `0` marks the last RTBBS mail or attachment page.
In MMM, the attachment list shows `files` and a cursor only when another page is available.

`MAIL` でメール画面へ進み、Lで一覧、番号で読書、Eで宛先・題名から作成、R番号で返信、K番号で削除確認、0で戻ります。`MAIL INBOX` / `SENT` / `UNREAD` で絞り、`MAIL NEXT` は次の未読、`MAIL LATEST` は最新1通です。

本文表示中はEnterで次、Pで前、Lで再表示、Fで無停止連続表示、+/-や+N/-Nで方向・相対移動。`MAIL LIST` で一覧に戻ります。メール番号の小さい順に読むには `MAIL SCAN ASC`、大きい順に読むには `MAIL SCAN DESC` を使います。既読のメールも対象です。G / `MAIL GET [番号]` は共通編集バッファへ取り込みます。

日付で受信メールを探すには、たとえば `MAIL NEWS 2026-12-01` と入力します。12月1日以降に受信した既読メールも一覧に含みます。未読だけを探す場合は `MAIL UNREAD` を使います。

メールは送受信者だけが扱えます。受信者が読むと既読になります。`MAIL SEARCH 語句` は本人の送受信メールの題名・本文を検索し、英字の大小を区別します。`MAIL NEWS 日付` と `CHECK MAIL` は[新着検索](article-search.md)を参照してください。

一覧は1ページ最大8件です。続きの `+` は選択中の一覧・検索条件を引き継ぎます。`MAIL LIST` / `SENT` / `INBOX` / `UNREAD` を指定すると、その一覧の先頭へ切り替わります。一覧・検索だけでは既読になりません。送信者が自分の送信メールを読んでも、受信者の既読状態は変更しません。

G / `MAIL GET 番号` による本文の取り込みだけでは既読になりません。本人の共通編集バッファを置き換えますが、メール本文や保存済み下書きは変更しません。

削除は送信者・受信者のいずれも実行でき、両者から削除されます。`MAIL DELETE 番号` の確認で、削除する場合は `Y` または `y`、取り消す場合は `N` を入力します。`MAIL NOTIFY ON` / `OFF` で新着通知を会員ごとに保存します。通知を切ってもメールは受信できます。設定は次回ログイン時にも引き継がれます。同じ設定を繰り返しても更新番号は進みません。

同じ会員IDで複数の端末にログインしている場合、新着通知の設定はほかの接続にも反映されます。本文入力中など、通知を表示できるタイミングは端末ごとに異なります。 通知を切ると、その端末で表示を待っていた通知も消えます。通知を再び有効にしても過去の分は表示されないので、未読メールは受信一覧で確認してください。

When you are signed in on multiple terminals with the same account, a change to mail notifications applies to your other sessions too. Each terminal may display the notice at a different time, for example while you edit a message. Turning notifications off clears notices waiting to appear. Turning them back on does not replay past notices. Check your inbox for unread messages.

UIを切り替えても、同じ会員の新着通知設定が引き継がれます。

Switching the terminal UI keeps the current member’s mail notification setting.

## 作成と下書き

RTBBSでは `MAIL SEND` で宛先と題名を順に入力できます。宛先または題名を聞かれているときは `0` または `/CANCEL` で作成を中止できます。

`MAIL SEND ログイン名 題名`、`MAIL REPLY 番号` も使用できます。本文編集と確定は[エディタ](editor.md)と共通です。`/SAVE` で下書きを保存します。`MAIL DRAFT` は版番号、宛先、題名などを確認する操作です。本文を読み込んで編集を続けるには `MAIL RESUME` を使います。RTBBSでは、再開時の編集位置は先頭行です。

下書きは本人専用です。`MAIL RESUME` で再開した下書きは、送信が完了すると下書きとしては残りません。同じ会員で複数接続から編集した場合、古い版による保存・送信・削除は拒否されます。最新の下書きを再開して内容を確認してください。`MAIL DRAFT DELETE 版番号` で削除できます。宛先が利用停止になった場合や返信先メールが削除された場合は再開できませんが、下書きの版確認・削除は可能です。

編集中に宛先が利用停止になると、下書きを保存できても送信は拒否されます。送信に失敗した場合は `MAIL DRAFT` で保存済みの版を確認してください。

If a recipient is suspended while you are editing, you may still save a draft. Delivery will be refused. Use `MAIL DRAFT` to check the saved revision.

`SYSOPMAIL 題名` はゲストからも利用でき、設定済み管理者のうち会員番号が最小の有効会員へ送信します。管理者の設定が必要です。宛先不明の公開伝言にはGatherを使います。

`SYSOPMAIL` は送信成功後、同じ接続から次の作成を始めるまで30秒の間隔を設けます。送信エラーでは本文を残して編集へ戻ります。この送信間隔は成功時から数えます。

会員が `SYSOPMAIL` で送信しても、保存済みの通常メールの下書きは消費されません。管理者の設定が変わっても、以前の宛先へ送ったメールが新しい管理者へ転送されることはありません。

## 添付する

1通最大16ファイル、1ファイル最大1GiB、合計最大16GiBです。設置者が小さい上限を設定している場合はそちらが適用されます。

端末では `ZMAILUPLOAD [説明]` または `ZMAILUPLOADBATCH 説明` で非公開添付領域へアップロードし、`MAIL FILES` で番号を確認します。編集中に `/ATTACH 番号` を繰り返し、`/DETACH 番号` で1件、`/DETACH` で全部を外します。同じ番号を重複して添付しません。下書きでも添付参照を保持します。

下書きやメールを確認したときに一部の添付情報を取得できない場合は、その位置に利用できない旨が表示されます。後続の添付も順番に確認できます。下書きを送信する前に `MAIL FILES` で自分のファイルを確認し、必要に応じて添付を選び直してください。

`MAIL FILES` は本人が登録したファイルを最大8件ずつ表示します。末尾の次番号が0以外なら `MAIL FILES 次番号` で続けます。受信メールの添付は、この一覧ではなくメール本文表示で確認してください。受信できるファイルでも、他の会員が登録したものを自分の新規メールへ添付することはできません。

添付のファイル情報を照会すると、閲覧権限がない場合も、ファイルが存在しない場合と同じ応答になります。受信メールを開き直し、添付の番号を確認してください。

WebUIではメール作成画面でファイルを選び、送信または下書き保存時にアップロードします。添付番号の手入力は不要です。保存済みの下書き添付は名前で確認できます。

`ZMAILDOWNLOAD ファイル番号` は単体取得、`ZMAILDOWNLOADALL メール番号` はそのメールの一括取得です。一括取得には添付のあるメールの番号を指定します。メールを参照できない場合や添付がない場合は転送を開始しません。同名ファイルには番号を前置して区別します。Zを付けない `MAILUPLOAD` / `MAILUPLOADBATCH` / `MAILDOWNLOAD` / `MAILDOWNLOADALL` はPROTOCOLで選んだ方式です。XMODEM・TEXTは単体のみで、アップロードに `名前|サイズ|説明` を指定します。

一括取得では、メールに添付された順にファイル番号を転送処理に渡します。保管庫で選んだ一括取得の対象は変わりません。

Batch retrieval sends file IDs to the transfer handler in attachment order and leaves the public vault selection unchanged.

RTBBS で添付一覧の取得後に混雑で転送を開始できなかった場合は、転送開始待ちを解除します。転送ソフトは起動せず、プロンプトが戻ったら時間をおいて一括取得をやり直してください。

If RTBBS reports a busy queue after listing the attachments, it cancels the pending transfer start. Leave the transfer client idle and retry the batch later from the prompt.

中断した単体は `ZMAILRESUME 元の説明`、一括は `ZMAILRESUMEBATCH 説明`。元と同じファイル・内容・説明で再開してください。[転送と再開](transfers.md)も参照します。

## 添付の公開範囲と回収

添付は送信者と受信者だけが取得できます。**SYSOPにも私信を読む例外はありません。** 最後のメール・下書き参照を削除すると容量を回収します。未使用の本人ファイルは `MAIL DROP 番号 CONFIRM` で回収できます。公開保管庫のファイル番号と混同しないでください。

新着通知には題名や本文を含めません。標準のRTBBSでは到着件数を、MMM・MASHでは新着があることを表示します。RTBBSの編集中や秘密入力中、転送中やDoorの利用中などに届いた分は、操作に戻ってからまとめて通知します。MMM・MASHでは転送の開始待ち、入力待ち、チャットや連続読書の間も表示を保留します。通知をOFFにすると保留分も解除され、ONへ戻してもその分を再通知しません。ログアウト後に以前の会員の通知件数を持ち越しません。
