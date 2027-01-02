# 運用・監視・告知・停止

## 起動状態を確認する

0.75の`liner-notes-doctor --check-all`で設定・DB・権限・外部機能を読み取り専用で診断できます。終了コードと対象範囲は[設定診断](troubleshooting.md)を参照してください。停止や自動修正は行いません。

FreeBSDは `service liner_notes status` と `sockstat -4l -P tcp`、Linuxは `systemctl status liner-notes`、`ss -ltnp`、`journalctl -u liner-notes` を使います。Web・リンクは別サービスです。監督プロセスが存在するだけで本体が待受中とは限りません。変更後は実際のログインまで確認します。

rc.confの `liner_notes_program` が標準以外を指している場合、パッケージの更新だけでは起動中プログラムは切り替わりません。実行ファイルの存在と設定優先順位を確認します。Linuxで古いunitが別ディレクトリから優先される場合も同様です。

## BBS内の接続管理

無入力時間と会員レベル別の接続制限時間は別々に計測します。掲示板の処理待ちやバイナリ転送、ZMODEM転送の間は無入力時間を更新します。接続制限時間はその間も経過します。転送中に予告が表示されなくても、制限時間と猶予時間を過ぎると切断されます。

`CONNECTIONS` はゲスト、通常操作、転送、Doorを含む現在接続を表示し、通信量・無入力時間・接続元・状態を確認できます。`DISCONNECT 接続番号 CONFIRM` は指定接続を切断します。対象を現在の一覧で確認してください。切断後は `CONNECTIONS` で対象の番号が消えたことを確認できます。RAWでは該当する接続がすでになければ `ERR no connection` が返ります。これらの操作と告知・停止は全体管理者に限定され、SIGOPの担当権限だけでは使えません。RTBBSでは一覧の応答を受け取った時点でも、ログイン中の全体管理者に限って接続情報を表示します。

同じ会員の接続が複数ある場合も、切断の指定には一覧に表示された対象回線の接続番号を使います。
途中の回線が切断され、その枠を別の利用者が使い始めても、接続中のほかの回線の番号は変わりません。一覧の行番号を入力しないでください。
切断して再接続した場合は、同じ会員でも新しい接続として扱われます。以前のDoor起動要求や進行中だった転送の応答は、新しい接続には引き継がれません。

When a member has several connections, use the connection ID shown for the intended session. If an earlier session disconnects, the others keep their IDs even when a new connection takes the vacant slot.
A reconnect starts a new session, even for the same member. It does not inherit a pending Door launch or replies from a previous transfer.

RAWの `CONNECTIONS` で `ERR connection report` が返った場合は、一覧の作成に失敗しています。
途中までの一覧は返りません。接続の有無をこのエラーから判断しないでください。

For RAW clients, `ERR connection report` means the server could not produce a complete list.
It returns no partial rows. This error does not indicate whether anyone is connected.

ZMODEM転送中、サーバーは全回線の入出力を確認する際の待ち時間を最長1ミリ秒に短縮します。
これは待ち時間の上限です。転送速度や応答時間を保証する値ではありません。

During ZMODEM transfers the server limits the shared I/O poll timeout to one millisecond.
Actual response time also depends on processing and scheduling.

接続一覧にある送信待ちのバイト数は、まだ送信処理に渡し終えていない量です。
一部だけ送信できたときは残りのバイト数を示します。相手の画面に表示されたかは判断できません。

The queued byte count in the connection list tracks data still waiting to be sent.
A partial write reduces it by the number of bytes accepted by the transport.
The count cannot tell you whether the remote terminal has displayed the data.

通常の行入力では、次の行の途中まで受信していても、先の行の処理が終わるまでその続きを保持します。
巡回を止めたときやDoorの開始・終了時には、受信済みの先行入力を破棄します。画面が切り替わってから次の操作を入力してください。

During regular line input the server keeps any partial next line while processing the first.
Stopping a scan or entering or leaving a Door discards buffered input. Wait for the new prompt
before typing the next command.

自動巡回中に送信待ちが増えると、次の記事の表示を保留します。この間も接続期限は進みます。
受信した停止キーは次の記事より先に処理します。

When output backs up during a scan, the server holds the next article and continues to enforce
connection deadlines. A buffered stop key takes priority over displaying the next article.

一覧の通信量は、通常接続ではソケット、内蔵SSHでは端末用のチャネルで実際に読み書きしたバイト数です。
送信待ちのデータは書き込めた分から加算します。通信量だけでは、相手の端末での表示やファイルの受信完了は確認できません。

一度に送信しきれなかった部分は次の書き込みまで送信待ちに残ります。
一時的に書き込めない間も、その分が送信済みの通信量に重複して加算されることはありません。

After a short write, the unsent bytes stay queued for the next write.
Waiting for the connection to become writable adds nothing to the transmitted byte count.

送信待ちが回線ごとの出力バッファの半分を超えると、その回線では新たな端末入力や次の記事の自動表示などを一時保留します。半分以下になると再び処理できます。

When pending output exceeds half of a connection's buffer, the server pauses work such as reading new terminal input and advancing through articles on that connection. It can resume once the queue falls to half capacity or less.

RTBBSの管理者画面で `DISCONNECT 接続番号` または `SHUTDOWN NOW` を入力すると、確認方法が表示されます。この時点では切断も停止も実行されません。RAW接続では確認語を省いたこれらの入力はエラーになります。

`ANNOUNCE 本文` は接続中のメニュー利用者へ告知。`SHUTDOWN 秒数 理由` は1〜86400秒の終了予告、`SHUTDOWN CANCEL` は解除、`SHUTDOWN NOW CONFIRM` は即時停止です。外部監督が自動再起動する構成では、長時間停止したい場合にOS側でもサービスを止めます。

告知は認証・転送・Door・ページ停止や処理待ちの間は保留されます。メール新着通知とは異なり、本文編集中でもこれらの状態でなければ表示されます。告知の受信待ち領域には上限があり、満杯の接続では追加の告知が入らない場合があります。受付の応答は、全接続への表示完了を保証するものではありません。

告知・切断・停止予告・予告解除の要求は、記録を保存してから実行します。記録は要求の受付を表し、操作の成功を保証しません。たとえば切断対象が既に退出していれば、要求を記録した後に「該当接続なし」を返します。実行結果の応答も確認してください。CONNECTIONSによる参照はこの操作記録を追加しません。

RAWの `ANNOUNCE SENT` は告知の受付、`DISCONNECTED 番号` は指定回線の切断、`SHUTDOWN SCHEDULED 秒数` は停止の予約、`SHUTDOWN CANCELLED` は予約の取消を示します。即時停止では予約の秒数が0になります。

For RAW clients, `ANNOUNCE SENT` confirms acceptance. Individual displays may be delayed. `DISCONNECTED` includes the connection number. `SHUTDOWN SCHEDULED` includes the delay in seconds, with zero indicating immediate shutdown. `SHUTDOWN CANCELLED` confirms cancellation.

## 無入力・接続時間

通常操作には無入力時間制限、会員レベル別には接続時間と警告・猶予を設定できます。**admins.confで指定した全体管理者は、この利用時間・無入力制限の対象外**です。会員レベル5やSIGOPだけでは免除されません。外部転送・COMの無通信タイムアウトは独立して適用されます。

接続時間はログイン後ではなく接続開始から計算します。認証・Door・転送中は接続時間の警告表示を抑制しますが、設定された接続時間と猶予の合計に達すれば切断対象です。転送や非同期処理の待機中には通常操作の無入力制限を適用しません。Doorはキー入力を無入力時間の更新に使います。

## 日常確認

- DB・保管庫・添付・Web spool・転送spoolとバックアップ先の空き容量を確認する。
- 起動・接続・権限・転送失敗のログを確認し、秘密入力や私信本文を診断ログへ追加しない。
- 切断時に `disconnect preferences` のエラーが出た場合は、再接続後に個人設定が保存されたか確認する。
  `disconnect preferences: preparation failed` の場合、保存要求を作成できず、キューへは渡していない。
  `userlog: disconnect write failed` は利用履歴の記録失敗で、サーバーは停止処理に入る。
  再起動前に履歴の保存先の空き容量と書き込み権限を確認する。
  If you see a `disconnect preferences` error, check the saved preferences after reconnecting.
  `disconnect preferences: preparation failed` means the save request could not be prepared and was never queued.
  A `userlog: disconnect write failed` error triggers shutdown. Check free space and write permissions
  for the connection log before restarting.
- 更新前に新しいパッケージを構築し、停止・バックアップ後に配置する。
- 復元コピーでログイン、記事、メール、添付、保管庫、ゲーム、権限を定期確認する。
- 共有リンクの待ち件数・容量・証明書期限と、相手との同期状態を確認する。

全機能の入口があることと、全端末・ブラウザー・最大容量の組合せを確認済みであることは別です。物理モデム、設置先のHTTPS経路、最大規模の長期運転、外部ゲームは個別の受入確認が必要です。テスト結果の詳細は開発リポジトリに保管し、運用手順とは分けています。

### 並列転送の継続確認

隔離した検証環境でソース一式と試験用のlrzszを用意します。次の例では2組の送受信を60秒以上繰り返し、各回に2ファイルを送ります。パスは検証用バイナリに合わせます。

```sh
python3 tests/test_zmodem_soak.py /path/to/lrz /path/to/lsz --parallel 2 --seconds 60 --files 2 --bytes 65536
```

開始前に並列数、継続秒数、バッチ件数、1ファイルのバイト数を決め、専用の一時領域に送受信合計と余裕を確保します。`--grace` は終了時に進行中のバッチを検証する猶予秒数です。各組でファイル名、容量、SHA-256がすべて一致した場合に、実測秒数・完了バッチ数・検証バイト数をJSONで出力します。対象コミット、OSとエンジンの版とともに保存してください。

同時転送数と一括件数の上限で試す例です。1ファイルは64 KiBです。隔離した検証機で負荷と空き容量を確認してから実行します。

```sh
python3 tests/test_zmodem_soak.py /path/to/lrz /path/to/lsz --parallel 24 --seconds 900 --files 16 --bytes 65536 --min-batches 2
```

`--min-batches` は各組が継続時間内と最後の転送で完了すべき最低バッチ数です。既定値は1です。`overlap_ns` は全組が揃ってから最初の組が終了するまでの共通区間をナノ秒で示し、照合と次の送受信の準備も含みます。`verified_files` と `verified_bytes` は全組の照合済み合計です。最大容量の検証には対象局の上限と空き容量に合わせて別途ファイルサイズを指定します。

この試験では合成データとローカルのソケットを使います。通常CIの短い並列試験が成功しても、対象局の最大規模での長時間運転、実回線、BBSへの同時接続や公開処理の受入は別途必要です。

SolarisでDoorを設定した場合、`liner-notes-doctor --check-doors`は小さい排他helperの配置・所有者・mode・実行権と親ディレクトリを検査します。helper自体は起動せず、Door未使用時には必須扱いしません。詳しくは[Solarisの導入](install-solaris.md)を参照してください。

## AppArmorポリシーの更新と解除

有効化したサービスの `/proc/<PID>/attr/current` と `aa-status` を更新前後で確認します。
ポリシーの `apparmor_parser -r -K /etc/apparmor.d/<名前>` は稼働中の同名プロファイルにも
影響するため、構文検査とバックアップを先に行い、変更後に正規操作と拒否ログを確認します。
AppArmorパッケージを利用中なら、同じ版の本体とAppArmor用DEBを一緒に更新します。
署名付き配備計画に導入済みのポリシーが含まれない場合、配備前検査で停止します。Debianの設定ファイルだけを残して削除したWeb・リンク等のパッケージは、更新対象から除外します。

解除時は、対象サービスとDoor・転送の子プロセスを先に停止します。
適用中のプロセスがないことを `aa-status` で確認し、設置時に追加した
`90-apparmor.conf` だけを退避して `systemctl daemon-reload` を行います。
管理者がロードしたLiner Notes専用プロファイルを、対応するファイルが残っている間に
`apparmor_parser -R /etc/apparmor.d/<名前>` で解除します。
必要ならその後に `apt remove liner-notes-apparmor` を行います。
別のアプリケーションのプロファイルや既存のsystemd制約はこの操作の対象外です。
