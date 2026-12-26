# 中断した転送データの管理

## 中断データの管理

転送後はメニューや入力案内に戻るまで次のコマンドを待ってください。
転送補助プロセスの終了処理では、後続の受信データを破棄し、500ミリ秒間入力が途切れるのを待ちます。
終了処理の開始から2秒を超えた時点で直近500ミリ秒以内にも入力が続いている場合、接続を切断します。

Wait for the terminal prompt before entering another command. During transfer cleanup the server discards trailing input and waits for 500 ms of silence. If more than two seconds have elapsed and the quiet interval is still incomplete, the server disconnects.

サービス所有者または管理者が、外部管理ツールで実行します。公開ファイル・添付の本体には触れず、転送用spoolだけを対象にします。

```sh
liner-notes-admin transfers list --root /var/db/liner-notes/spool
liner-notes-admin transfers restore --root /var/db/liner-notes/spool retained-表示されたID
liner-notes-admin transfers restore --root /var/db/liner-notes/spool retained-表示されたID --apply
liner-notes-admin transfers remove --root /var/db/liner-notes/spool pending-表示されたID
liner-notes-admin transfers remove --root /var/db/liner-notes/spool pending-表示されたID --apply
```

IDはlistの`id`をそのまま指定します。restore/removeは`--apply`がなければ確認表示だけです。

- `active`: 使用中。変更不可。
- `interrupted`: 通信中断。退避済みならrestoreでZRESUMEの対象へ戻せます。同じ会員・名前空間・ボードのpendingがある場合は上書きしません。
- `publication-pending`: 受信済みで登録結果の照合が必要。削除・復帰を拒否し、BBSからZRESUMEで照合・登録を完了させます。
- `invalid`: メタデータやファイル構造が不正。自動削除せず個別確認します。

一覧には会員・保管庫/添付の区別・ボード・容量・経過時間を表示します。リンク、公開権限のあるspool項目、使用中のロックを拒否します。削除に自動的な経過日数判定は設けていません。旧スタンドアロン転送領域も一覧・詳細へ表示しますが、共通ロックがないため自動削除しません。

### 受信中の一時ログ

保管庫と私信添付の再開可能なZMODEM受信では、一時ログは対象の `pending-…` の下で、受信ファイルを置く `data/` の外に作られます。受信中に補助プロセスが異常終了した場合は、ログが中断データと一緒に残ることがあります。再開時は新しいログで転送結果を確認し、登録が完了すると対象の作業領域と一緒に回収します。古いログを登録完了の証明には使えません。

旧版でspool直下に残った `liner-zmodem-log-…` は、別の転送が使用中の可能性があるため自動削除しません。ディレクトリ名だけで判断して一括削除しないでください。

## 中断データの照合

外部管理ツールの`show`と`reconcile`を使います。`show`はファイル名、サイズ、SHA-256、予約番号、保存済み状態を表示します。`reconcile`は**元の登録会員として認証**し、サーバ側の状態を問い合わせます。管理者という理由で他会員の非公開添付へアクセスする例外は設けません。管理ツールはサービス所有者またはrootが使用します。

```sh
liner-notes-admin transfers list --root /var/db/liner-notes/spool
liner-notes-admin transfers show --root /var/db/liner-notes/spool pending-ID
liner-notes-admin transfers reconcile --root /var/db/liner-notes/spool pending-ID \
  --host 127.0.0.1 --port 2222 --user original_uploader
```

`pending-ID`はlistで表示された完全なIDに置き換えます。接続先・ポート・会員名は記録と完全一致する値を明示します。パスワードは非表示入力で、コマンド行や記録には保存しません。照合にはBBSの稼働が必要です。使用中の項目はロックにより拒否します。

結果は`NOT_STARTED`、`UNKNOWN_START`、`ACTIVE`、`COMMITTED`、`CANCELLED`に分類します。転送予約を新規作成する操作は行いません。

- 通常は照合結果を見て、`--apply`を付けて予約状態の記録を更新し、BBSでZRESUMEします。
- 開始応答が失われ予約番号が不明な場合、FILEAUDIT等で元の予約を確認し、`--bind 'filename=予約番号'`を指定できます。登録会員・名前空間・保存済みファイル名・ボードと、リモートの容量・SHA-256を検査します。ファイル名・ボードはローカル記録同士の整合確認であり、予約番号の選択を自動推測しません。容量・ハッシュが一致しない番号や他会員の番号は拒否します。
- 全ファイルがリモートで`COMMITTED`と確認できた場合だけ、`--cleanup --apply`でローカルの中断領域を回収できます。公開ファイル・添付本体は削除しません。
- `--apply`がなければ保存記録を変更せず、cleanupも確認だけです。
- 旧`liner-zmodem-*`領域もlist/showへ統合しました。旧ヘルパーには共通ロックがないため、この領域の自動削除はしません。元の`upload.json`を使った再開・取消を、旧転送プロセスの終了確認後に行います。

受信途中のpending/retainedは前節の復帰・削除を使います。受信済みの不明データを通常のremoveで消すことは引き続き拒否します。

## MMMパーソナルファイルの受信一時領域

開発版の `pfile -b`、`pfile -bin`、`pfile -get` は、正常終了や中断の後に受信一時データを消去します。プロセスの強制終了などで残った項目は `liner-notes-admin transfers list --root PATH` に `kind: personal-file` と表示されます。`active` は使用中です。`interrupted` の場合に限り `liner-notes-admin transfers remove --root PATH ID --apply` で消去できます。`PATH` は転送spool、`ID` は一覧の完全なIDです。パーソナルファイルには再開操作がありません。

## Solaris移植中のspool排他

Solarisではspool直下に空の`.namespace-lock`を0600で保持します。これは転送データではなく、削除・復元の対象にできません。転送データを整理した後にも残る正常な管理ファイルです。手作業で削除・置換すると排他対象が変わるため操作しないでください。FreeBSD/Linuxでは従来のディレクトリflockを維持します。[Solarisの検証状況](install-solaris.md)を参照してください。
