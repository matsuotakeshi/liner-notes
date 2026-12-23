# バックアップ・復元・データ整理

<a id="backup-restore"></a>

## 初期バックアップと復元確認

計画停止の前に、進行中の保管庫操作と転送の結果を確認してください。停止要求が届くと、保管庫で受け付けた処理でも完了を確認できない場合があります。バックアップは関連サービスがすべて終了したことを確認してから開始します。

閲覧・投稿、接続、ファイル取得の履歴を整理するときは、一時ファイル名の末尾に `.retaining-` と16桁の16進数が付きます。中断後に残ったファイルは調査用に保全し、元の履歴に上書きしないでください。

Keep any leftover `.retaining-*` files for diagnosis. They may contain incomplete history. Do not use them to replace the original log.

従来のファイル構成で `.extras` または `.moderation` の読み込みに失敗した場合は、記事の訂正・削除と非表示・利用停止の履歴が同じバックアップのものか確認します。両ファイルの役割は異なります。どちらかを他方で代用したり、空にしたりせず、一式を別の場所に復元して、既知の訂正と非表示の状態を照合してください。

復元先で `board: cannot open/lock/validate store` が出たら、同じデータを開いている別のプロセスがないか、起動ユーザーが保存先を読み書きできるか確認します。従来のファイル構成を POSIX 環境へ復元した場合は、会員・メールなどの記録を置く親ディレクトリを開いて同期できることも確認します。ファイルの破損や不足でも同じ表示になります。元のファイルを切り詰めたり初期化したりせず、復元元とサイズ・ハッシュを照合してください。

旧形式の記事ファイルを復元した場合は、試験用のコピーで親記事と返信を開き、長い本文の末尾まで読めることを確認します。返信を追加できる場合は、試験用の返信を1件保存し、再起動後も同じ親記事から読めることを確認してください。

復元後は、題名と本文からそれぞれ検索語を選んで検索し、該当記事の番号と内容を照合します。移動した記事がある場合は移動先のボードで開き、返信のつながりも確認してください。再起動後にもう一度検索して、同じ記事が見つかることを確かめます。

復元先の起動時に `board policy: missing required stage60 sidecar` が出た場合は、ボードの保護設定・移動履歴・アクセス履歴のいずれかを確認できていません。従来のファイル形式で先頭が `RTBOARD5` の場合は、記事ファイル名の末尾に `.boardpolicy`、`.boardmoves`、`.boardaccess` が付いた3ファイルが揃っているか確認します。SQLiteを使用している場合はデータベース内の記録が対象です。空ファイルを作って補わず、同じ時点のバックアップ一式から別の空き領域に復元し直してください。起動後はテスト用会員でログインし、ボードの閲覧範囲と保存済みの端末設定が復元されていることも確認します。

復元確認では、元のデータディレクトリに置いた独自ファイルも復元先と照合してください。特にDBと同じ名前で始まるファイル（例 `liner.sqlite-operator.txt`）は旧版の論理バックアップで欠ける場合があります。バックアップ内のハッシュ検査だけでは、最初から収録されなかったファイルを検出できません。元ファイルが残っている場合は別途保全し、復元先で内容を確認してください。

開発版の `db-backup` と `db-export` は停止中の局をロックし、出力先側の一時ディレクトリにDB本体と存在する `-wal`、`-journal` を複製して読み取ります。元の場所にSQLiteの共有メモリや書き込みログを生成しないための処理です。作業用にこれらの合計サイズとSQLiteの一時領域を、通常の出力容量に加えて確保してください。`-wal` にはDB本体へ未反映の確定データが含まれる場合があります。容量不足や読み込みエラーが起きても、元の補助ファイルを手で削除しないでください。

v0.77のツールでは、読み取り時に `-shm` や空の `-wal` が作られる場合があります。更新前の状態をそのまま保全したい場合は、全サービスを停止して補助ファイルを含む局データ一式を別の非公開領域に複製し、照合したコピーからバックアップを作成してください。

SQLite運用では `db-backup` を使います。`liner.sqlite`だけでは保管庫・添付の実ファイルや外部設定を保存できません。次の例はサービス停止後、データと補助ファイルを同じ日時のディレクトリへ保存します。途中で失敗した場合は停止したままになるので、出力を確認してから再開してください。

```sh
(
  set -eu
  backup_dir="/var/backups/liner-notes/$(date +%Y%m%d-%H%M%S)"
  install -d -m 700 "$backup_dir"
  web_was_running=NO
  if service liner_notes_web onestatus >/dev/null 2>&1; then
    web_was_running=YES
    service liner_notes_web stop
  fi
  service liner_notes stop
  if service liner_notes onestatus >/dev/null 2>&1; then echo 'BBS is still running'; exit 1; fi
  if service liner_notes_web onestatus >/dev/null 2>&1; then echo 'Web is still running'; exit 1; fi
  liner-notes-admin db-backup --root /var/db/liner-notes \
    --database /var/db/liner-notes/liner.sqlite \
    --board notes.dat --members members.dat "$backup_dir/data.tar.gz"
  liner-notes-admin verify "$backup_dir/data.tar.gz"
  tar -czpf "$backup_dir/support.tar.gz" -C / \
    usr/local/etc/liner-notes usr/local/share/liner-notes \
    var/log/liner-notes etc/rc.conf
  tar -tzf "$backup_dir/support.tar.gz" > "$backup_dir/support-files.txt"
  if [ -d /var/db/liner-notes-web ]; then
    tar -czpf "$backup_dir/web-spool.tar.gz" -C / var/db/liner-notes-web
  fi
  printf 'バックアップ先: %s\n' "$backup_dir"
  service liner_notes start
  if [ "$web_was_running" = YES ]; then service liner_notes_web start; fi
)
```

rc.confには他サービスの設定も含まれるため、バックアップは管理者だけが読める場所で保管します。追加の設定ファイル・外部ゲーム・独自helper・別のデータ領域があれば、それらも対象に加えます。公開後も同じ手順で定期的に取得し、別の機器にもコピーしてください。

復元は**存在しない新しいディレクトリ**へ行います。以下の `YYYYMMDD-HHMMSS` は実際のバックアップ日時に置き換えてください。

```sh
liner-notes-admin db-restore \
  /var/backups/liner-notes/YYYYMMDD-HHMMSS/data.tar.gz \
  /var/db/liner-notes-restorecheck
```

終了コード0を確認し、復元先を本番とは別のポート・設定で起動して記事や会員を確認します。転送helperはこの確認では有効にしません。有効にする場合はspoolも本番から分離します。復元ファイルは実行したユーザーの所有になるため、起動前に**復元先だけ**をサービスユーザーへ渡します。本番のrc.confはこの確認のために変更しません。設定・表示ファイルはsupport.tar.gzを別の作業ディレクトリに展開して確認します。

DBには設定先がデータ領域外の論理ログも含まれます。これらは復元先の `external/元の絶対パス` 以下に対応するため、別の場所で起動するときはUSERLOGとチャットログの指定も合わせます。具体的な移行・復元・整理の仕様は [DB保存仕様](storage.md) を参照してください。元データやバックアップを先に消さないでください。

**`db-restore` / `db-compact` は元の保存形式を維持します。** blocks／structuredの起動モードを復元元に合わせてください。別形式へ変更する場合は、停止中の別コピーを対象に `db-structure` を使います。[保存・復元形式の仕様](storage.md)を参照してください。

複数の添付があるメールは、復元前に控えた件数・順序と照合します。復元先で同じ受信者として各添付を取得し、ファイルの内容も確認してください。食い違いがあれば切り替えを止め、DBと添付の実ファイルが同じ時点のバックアップから揃っているか確認します。

復元確認では記事・私信・下書きの本文も開いてください。旧固定長レコードの本文上限は1,024バイトです。復元元に短い下書きと1,024バイトを超える下書きが混在するときは、両方の題名と本文末尾まで照合してください。会員の承認状態・所属グループ・既読位置も復元元と比較し、復元先を再起動した後にもう一度確認してください。

構造化変換や論理エクスポートがレコード長の不整合で止まった場合は元のDBとバックアップを保全し、別の復元先で最後に検証したバックアップを確認してください。本文の長さやチェックサムの手修正は復元内容の照合を困難にします。

構造化SQLiteの形式5では、元の保存形式で表せない数値や予約領域の不一致でも変換を中止します。変換を確認するときは、記事・会員・保管庫ごとに元の記録と書き戻したデータを照合します。この変更に伴う既存局の再変換は不要です。

異なるOSや32ビット・64ビット間で復元する場合は、記事番号や返信先に加え、記事・私信の日時と保管庫の登録日時を復元元と比較してください。保存時の数値の並びは共通です。画面で日時を照合するときは、両方の局のタイムゾーンとOSが扱える日時の範囲も確認してください。

記事・会員の読出しを確認するため、復元コピーを前景で起動する例です。12222が未使用であることを確認して実行します。再帰的な所有者変更の対象は、直前に作成した復元コピーだけです。

```sh
sockstat -4l -P tcp -p 12222
chown -R liner_notes:liner_notes /var/db/liner-notes-restorecheck
su -m liner_notes -c '/bin/sh -s' <<'SH'
set -eu
cd /var/db/liner-notes-restorecheck
exec /usr/local/sbin/liner-notes --database /var/db/liner-notes-restorecheck/liner.sqlite \
  --bind 127.0.0.1 --telnet --menu --lang ja \
  --menu-dir /usr/local/share/liner-notes/menus \
  --help-dir /usr/local/share/liner-notes/help --user-log - --chat-log - \
  12222 /var/db/liner-notes-restorecheck/notes.dat /var/db/liner-notes-restorecheck/members.dat
SH
```

別のSSH接続から `telnet 127.0.0.1 12222` で確認し、終了後は起動側の端末でCtrl-Cを送ります。この確認では保管庫・外部ゲーム・転送helper・履歴ログの記録を有効にしていません。通常運用へ復元するときは、それぞれの復元先と設定も合わせます。

## 項目別テーブルへの変換

`liner-notes-admin db-structure` は、停止中のSQLite保存領域を
新しいディレクトリへ変換します。元のDB、会員、添付、保管庫は変更しません。
稼働中DBのロックを取得できなければ失敗します。本番サービスの停止や切替は
このコマンドでは実行しません。

構造化済みのDBに保管庫の索引がまだない場合、初期化用の空の `index.dat` だけを
取り込めます。データの入った旧索引を配置しても、自動では移行しません。
起動できないときは元の索引を空にせず、作業先のDBと保管庫が同じ時点の
バックアップから復元されていることを確認してください。

旧形式の保管庫索引（`LNVLT001`）は、記録ごとにチェックサムと項目の長さ、余白を検査します。復元先で読み込めない場合は、元の索引を手で切り詰めたり書き換えたりせず、別の作業先に同じ時点のバックアップを展開して再確認してください。この変更に伴う索引の作り直しは不要です。分類付きの登録・受信予約も同じ索引から復元できます。復元後は通常のファイル一覧に加え、受信途中のファイルの番号と予約状態も確認してください。

整理した索引を復元するときは、ボード名が空のファイルと、ボードに登録したファイルの両方を確認してください。
受信途中のファイルがあった場合は、元のファイル番号で再開できることも確認します。

When restoring a compacted index, check files with and without a board name. For interrupted uploads, check that the original file number still identifies the resumable upload.

保管庫のボード案内は、長さ・本文の断片・完了の記録を一組として復元します。
整理済みの索引では、ひとつの日本語文字が複数の記録にまたがる場合があります。
監査出力の断片だけで破損と判断せず、復元先で案内の全文を確認してください。
完了記録の不足や記録間でボード・更新者が一致しない場合は、索引の読み込みに失敗します。

```sh
liner-notes-admin db-structure \
  --root /var/db/liner-notes \
  --database /var/db/liner-notes/liner.sqlite \
  --board notes.dat --members members.dat \
  /backup/liner-notes-structured
```

出力先は未作成のディレクトリを指定します。入力と出力の両方を置ける空き容量が
必要です。変換は、既存のC側レコード検証処理を使用します。記事・メール・会員と
対応履歴をschema3のテーブルに格納し、元の全ストリームと再構築した内容の
SHA-256を照合します。対応外ストリームはblocksに保持します。ファイル本体は
従来どおり外部ファイルです。「すべてのファイルをSQL化する」変換ではありません。

失敗した出力には `.liner-maint-incomplete` が残ります。起動せず、エラーを
解消して新しい出力先で再試行してください。既存出力先への上書きは拒否します。
低水準の `liner-notes-dbconvert` は管理ツール用であり、単独実行しません。

structured形式から作った `db-backup` は、形式情報もアーカイブに含めます。
`db-restore` と `db-compact` はその情報に従い、structured形式を保持します。
形式情報を持たない古いバックアップは既定でblocks形式へ復元します。
古いバックアップを別コピーのstructured形式へ復元する場合は `--structured`
を追加します。旧ファイル形式からの `db-migrate` にも同じ指定ができます。

復元後は別ポート・ループバック待受でログイン、記事、メール、保管庫、添付と
管理権限を確認してください。正式切替は停止、別途バックアップ、設定と所有者の
確認を行ってから手動で実施します。[バージョンアップと切り戻し](upgrade.md)も参照してください。

## 整理と本文回収

SQLite運用では `liner-notes-admin db-compact バックアップ.tar.gz 新しい出力先` を使用します。`--all-stores` は会員・プロフィール・設定・保管庫・添付等を現在状態へまとめ、`--reclaim-withdrawn` は取り消し記事の本文を整理先で回収します。記事ID・返信関係・移動対応は維持します。HIDEだけの記事本文は回収しません。

ログの期間整理は `--keep-log-days 90 --log members.dat.userlog` のように対象を明示します。対象はUSERLOG、取得、チャット、活動、閲覧・投稿ログで、設定・メール等の状態ジャーナルをログとして削ることはできません。`--log` は保存ルートからの相対パスです。0日指定は日付削除なしですが、ボード側の件数制限は別に適用します。

USERLOGの累計利用時間・回数、ファイル取得数は集計を保持します。接続中の履歴も保持します。同じ回線でログアウトして別の会員がログインした場合、ログアウト中の時間はどちらの会員にも加算されません。会員別のログイン通算回数は、履歴の次ページでも、古い履歴を整理した後でも引き継ぎます。Gatherの保持件数は `--gather-count`。保持件数を超えると古い伝言から外れます。整理前の続きの位置は変わることがあるため、最新の一覧を `GATHER READ` で開き直してください。業務上の記事・メール・ファイルIDは再利用しません。内部ログ連番や接続番号は整理で変わる場合があります。転送ワーカーを停止してから整理してください。

削除が確定していない未使用らしい添付、受信中・用途不明のデータを推測で消しません。終了会員の古い認証・プロフィールは整理できますが、番号とログイン名は永久予約です。元データとバックアップには過去本文が残るため、別途保存期限を管理します。

会員履歴を整理した後は、承認待ちの会員、承認済みの会員、グループ33〜100にも所属する会員を選び、整理前と承認状態・レベル・所属が一致することを確認してください。特にグループ1〜32と33〜100の両方に所属している会員は、両方の範囲を確認します。変更者と変更日時の確認には整理前のバックアップを使います。

隔離した復元先では、試験用会員でバックアップ時点のパスワードが使えることを確認します。バックアップ取得後に変更・再設定したパスワードは、そのバックアップからの復元には反映されません。

After compacting the member journal, compare pending and approved accounts, including members of groups 33–100. Verify approval status, levels and memberships against the backup. For members in both ranges, check groups 1–32 and 33–100 separately. Use the original backup to trace who made each change and when.

On an isolated restore, use a test account to check the password that was valid at backup time. Later password changes and resets are absent from that backup.

下書きのある会員では、整理後のデータで最後に保存した題名と本文が開けることも確認してください。整理時に下書きの版番号は1から始まります。整理前の編集セッションは引き継げません。

For a member with a draft, reopen it and compare the most recently saved title and body. Compaction restarts draft revisions at 1. Start a new editing session after restoring the compacted journal.

## 旧Liner Notes形式との間で移す

`db-migrate` は旧Liner NotesファイルからSQLiteへ、`db-export` はSQLiteから検証可能なファイルへ書き出します。旧RTBBSの変換機能ではありません。SQLite運用に旧 `backup` / `compact` を代用せず、`db-backup` / `db-compact` を使います。`--help` で実際のファイル名・ルート・出力先を確認し、新しいコピーへ出力してください。

## 復元先の扱い

復元先は未作成のディレクトリを指定し、既存データとマージしません。ディレクトリは0700、通常ファイルは0600、実行可能ファイルは0700です。所有者は実行ユーザーになり、元のACL・所有者・更新日時を自動復元しません。

失敗時の `.liner-maint-incomplete` がある出力は運用しません。runtimeの自動停止保証ではなく管理ツールの目印です。元データを保持して原因を解決し、別の新しい出力先で再試行します。設定内の絶対パス・PID・ログが本番を指さないよう確認して試運転します。

`verify` のハッシュ一致は保存バイト列の完全性で、業務上の整合や第三者の改ざんがないことを署名で保証するものではありません。復元後の実利用確認を必ず組み合わせます。外部配置のログ・設定・ゲーム・リンクDBは自動追跡されないため別途保存します。

## schema 5への変換

schema 5では、旧schema 1～4からの変換も新しいコピーだけを対象にします。
移行・復元時はストリームのSHA-256、外部キーと項目間の関連を検査し、WAL反映・接続の
終了後に完成DBを確定します。容量不足・変換中断・検証失敗時は出力先を起動せず、
元DBとバックアップを保持して、新しい出力先でやり直してください。途中のDBを手作業で
改名して起動したり、元DBのschema番号を書き換えたりしないでください。

更新前の復元確認で `--tools-dir` に旧パッケージの変換ツールを指定した場合は、
そのツールが出力したschema 2～4のDBとして検証します。schema 5専用の関連テーブルは
要求しませんが、内容のSHA-256・SQLite整合性・外部キー検査は行います。未知のschemaは
拒否し、結果の `database.schema` に実際の出力形式を記録します。復元コピーは対応する
版のBBSで確認してください。旧ツールによる復元はschema 5への移行完了を意味しません。

移行は履歴の削除・圧縮とは別です。過去の会員・記事・メールの番号と親子関係を維持し、
添付の順序も照合します。対応範囲と互換保存領域は[DB構造](storage.md)を参照してください。

## AppArmorを利用している構成の保全

通常のBBSバックアップに加え、管理者が作成した `/etc/apparmor.d/local/liner-notes*`、
追加したゲーム専用プロファイル、サービスのAppArmor用drop-inを保存します。
通常稼働プロファイルにはバックアップ保管先を付与しません。
オフライン管理で専用プロファイルを選ぶ例は
`sudo aa-exec -p liner-notes-admin -- /usr/bin/liner-notes-doctor --lang en` です。
専用バックアップ先を使う場合も、管理者が保護した権限を維持して作業コピーから検査します。
復元したプロファイルは構文を検査し、対応するサービスがEnforceで起動することを確認します。

一般Doorを専用UIDへ移行する前には、ゲームごとの保存領域と `doors.conf`、隔離JSON、OSアカウントとACLの情報をバックアップします。復元はゲームを止め、ファイル内容と所有者を検証してから行います。隔離状態領域の予約記録は実行中のプロセスと対応するため、別環境や再起動後に使用中の記録としてコピーしません。[Door移行の手順](external-games.md#shared-door-isolation)
