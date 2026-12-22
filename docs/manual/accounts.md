# 接続・ログイン・会員登録

## 接続する

Telnetクライアントに設置者のホスト名・ポートを指定します。サーバーの動作確認は、**BBSが動いているホスト上で** `telnet localhost 2222` のように行います。別のPCでlocalhostを指定してもサーバーにはつながりません。Webは設置者が案内するHTTPS URLを開きます。

メニューが必要なら、本体を `--telnet --menu` で起動します。機械向け応答の `RTBBS-PROBE 1` や `ERR command` だけが出る場合は[起動障害](troubleshooting.md)を確認してください。

## 登録・ログイン

RTBBSの標準主メニューでは `A` で入会を開始できます。登録停止中はその場所に受付停止の案内が出ます。既存の会員は引き続き `LOGIN` を使えます。`HELP ACCOUNT` でも受付方法を確認できます。

自由ID方式では `REGISTER ログイン名` で登録を開始します。希望IDには1〜32文字の英小文字・数字・`_`・`-`を使用します。自動ID方式では `REGISTER` だけを入力します。局が発行したID（例 `ln00042`）を控え、次回はそのIDでログインしてください。承認待ちのときもIDが表示され、承認後に利用できます。登録停止中は発行されません。登録未完了でIDの確保が通知されたときは、再申請せずにSYSOPに連絡してください。ハンドルとログイン名は別です。パスワードは画面の非表示入力を使い、8〜128バイトで設定します。コマンド行にパスワードを連結しません。

入会方法は設置者の `open`（登録後利用）、`approval`（承認待ち）、`closed`（登録停止）によります。詳細申請フォームではプロフィール、紹介元BBS、SYSOPへのメモ等を入力し、確認画面のYで確定、Eで再入力、`/CANCEL`で中止します。Eでの再入力は最初の項目からやり直します。確認画面のYの後にパスワードを入力し、登録処理へ進みます。承認待ちの申請保存はログイン成功ではなく、管理者の承認後にログインして利用します。利用停止中の会員は、正しいパスワードでもログインできません。

詳細申請の生年月日は空欄にするか、1900〜9999年の実在する日付を `YYYY-MM-DD` で入力します。
ハンドルはUTF-8で80バイトまでです。入力に誤りがあるときは同じ欄で訂正できます。
確認画面に進む前に入力した `Y` や `E` は、その欄への回答として扱われます。

In the detailed application, leave the birthday blank or enter a valid date (years 1900–9999) as
`YYYY-MM-DD`. The handle limit is 80 UTF-8 bytes. Correct invalid entries in the same field.
Before the review screen, `Y` and `E` are field values.

`LOGIN ログイン名` の後、パスワードを別入力します。すでに登録済みのIDで接続し直すときも `LOGIN` を使います。再登録は不要です。ログインに成功すると、本人の表示設定を読み込み、接続案内、時間帯の挨拶、未読・下書き等を表示します。メッセージの有無や利用機能は設置者の設定に従います。ゲストは公開ボードを閲覧できますが、会員限定の機能はログインが必要です。

端末UIを保存していない場合は、局の選択ルールに従います。保存先の障害でUI設定を確認できない場合はログインが完了しません。表示言語・配色・通信文字コードは個別に読み込みます。どれかを取得できなくても、ほかの設定の読み込みは続きます。この処理で会員の保存値は書き換わりません。

登録時に `ERR application storage; account 名前 reserved` が出た場合は、会員名が確保され、申請項目の一部が保存されている可能性があります。登録を繰り返さず、表示された会員名とエラーを管理者へ知らせてください。この応答ではログインは完了していません。

## 自動発行の局で入会する

ログイン前の入力は画面によって異なります。自動発行の場合は入会の操作だけで進み、パスワードは別に入力してください。

| 端末UI | 入会時の入力 |
|---|---|
| RTBBS・KTBBS・BIG-Model・VS・WWIV | `REGISTER` |
| MMM・MASH・WANI-BBS | `register` |
| NET-COCK | `JOIN` |
| 絵理香K版 | `0` |

以下はMMMの簡易申請で承認を待つ場合の画面です。入力したパスワードは表示されません。例の `ln00004` の代わりに、自分の画面に表示されたIDを控えてください。

```text
LOGIN>> register
会員IDは局が自動発行します。
Password>
申請を受け付けました。会員ID ln00004 を控えてください。SYSOP承認後にログインできます。
```

On an automatic-ID site, use the command for your interface without a requested ID. In this MMM example, keep the issued ID and wait for approval before signing in.

```text
LOGIN>> register
Your login ID will be assigned automatically.
Password>
Application received. Keep your ID ln00004. You can log in after SYSOP approval.
```

ブラウザーからの申請は[WebUIの入会画面](web-users.md)を参照してください。

## パスワード・退会・終了

`PASSWD` で現在のパスワード、新しいパスワード、確認を入力します。変更を完了した接続はそのまま使えます。同じ会員で変更前からログインしていた他の接続は失効するため、新しいパスワードで接続し直してください。忘れた場合は管理者に再設定を依頼します。

RTBBSの `PASSWD` では、現在・新規・確認の各入力で `/CANCEL` を指定すると
変更を中止します。確認が一致しなかった場合は、現在のパスワードは変わりません。
再度 `PASSWD` から操作してください。

管理者に再設定を依頼した場合は、再設定が完了すると対象会員の既存の接続は失効します。新しいパスワードで接続し直してください。管理者の操作は[会員管理](member-admin.md)を参照してください。

`RETIRE CONFIRM` は退会処理です。会員番号とログイン名は再利用しません。記事や相手のメールまで一括で消す操作ではありません。管理者の自己退会は制限されます。

会員履歴を整理しても、退会した会員の番号・ログイン名と退会の記録は残ります。整理先にはその会員のパスワード検証用の値と記事の既読印を引き継ぎません。整理前のファイルとバックアップは引き続き保護してください。

Compacting the member journal preserves the retired member’s number, login name and removal record. The compacted copy omits that member’s password verifier and article read marks. Keep the original files and backups protected.

通常メニューの `O` / `Q` はY/Nで終了を確認し、空入力では戻ります。`QUIT` は確認なしで終了します。`LOGOUT` は会員ログアウトで、接続を終了する `QUIT` と区別します。通信断でも設定保存を試みます。通常の要求枠が埋まっていても、切断時の設定保存は別に受け付け、先に受け付けた要求の後に処理します。プロセスの異常終了や権限失効があった場合、保存は保証されません。

ゲストは `HANDLE 名前` で接続中の表示名を変更できます。会員登録名を変更する機能ではありません。[プロフィール](personal-settings.md)も参照してください。
