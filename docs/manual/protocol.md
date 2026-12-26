# 通信とコネクタの技術仕様

## 接続状態

Telnetではサーバー側のエコーを受け入れる設定にしてください。
パスワード入力に入るとき、または入力中にエコーの交渉が成立していないと接続が切れます。
パスワードは画面へ送り返しません。Telnetの通信内容は暗号化されないため、利用できる局ではSSHを推奨します。

Allow server echo in your Telnet client. The connection closes if server echo is refused
when password entry starts or while it is in progress. The BBS suppresses password echo.
Use SSH when available because Telnet sends data in clear text.

同じ通信待ちで既存回線と新規接続の両方に通知があれば、既存回線を処理してから
新規接続を受け付けます。途中まで入力した行はその接続に属し、再接続時に引き継がれません。

When existing sockets and listeners become ready in the same poll, the server
services existing connections first. A partial input line belongs to its connection
and cannot be continued after reconnecting.

RAWクライアントは終了要求を送った後も、先に送ったコマンドへの応答と終了応答を読み取ってから接続を閉じてください。クライアント側で先に切断すると、未受信の応答を確認できません。

After sending a quit request, keep reading the RAW connection for outstanding replies and the final response. Closing the socket early can leave replies unread.

一般端末はTelnet交渉を扱うクライアントで `--telnet --menu` の待受へ接続します。RAWは行単位の機械向け応答です。各コネクタも通常のBBS会員認証・権限確認を通り、OS側のサービスユーザーとBBS会員を混同しません。

従来のコネクタモードでも、マーカーを設定したコネクタでも、端末向けのDoor開始案内や接続期限の警告は表示しません。コネクタは画面用の通知の有無で処理の成否を判断せず、対応する応答を確認してください。

Webは `CONNECTOR OPEN`、ランダム要求番号付き `CONNECTOR SYNC` で応答終端・画面状態を同期します。`CONNECTOR LITERAL` で本文の `.` や `/CANCEL` を命令として誤認させず、`CONNECTOR BLOCK/DATA` で大きいブロックを分割します。同期トークン自体は認証情報ではありません。

0.75の同期応答に `core_views: 1` がある場合、Webの閲覧要求は `CONNECTOR VIEW トークン 要求番号 操作 番号 カーソル [保管庫パス]` を使用できます。対象は `boards`、`notes`、`read`、`readglobal`、`tree`、`mail`、`mail_read`、`files`、`profile` です。応答は同じ要求番号付きの `CONNECTOR VIEW` と、`text`・`data` を持つ1行のJSONです。会員・閲覧範囲は通常の接続状態とCoreの権限判定で決まります。

0.75の `core_updates: 1` は投稿・メール・下書き保存や管理フォーム向けの更新要求を示します。`CONNECTOR UPDATE トークン 長さ` に続けて `CONNECTOR DATA` で一つの要求を送り、本体が名前付きの操作と接続中の会員・権限を照合します。応答は `CONNECTOR UPDATE 要求番号 成功フラグ ID 版番号 監査警告フラグ 表示文の16進表記` です。IDや版番号が該当しない場合は0です。`input_limit` はDATAの接頭辞も含む1行の上限です。

分割要求は接続ごとに保持し、通常のBLOCKは最大90,000バイト、共有リンクのLINKBLOCKは最大360,000バイト、更新要求は16進表記とメタデータを合わせて最大524,800バイトです。開始から60秒以内に宣言した長さを受信する必要があり、DATAの到着ごとに期限を延長する方式ではありません。更新要求の途中への別コマンドの挿入は接続を終了します。超過DATAは拒否してそのブロックを破棄し、切断時にも未完了データを解放します。これらは要求の組み立て領域であり、保管庫の登録予約やZMODEM再開データとは別です。

認証入力や本文編集中の入力は、その状態の操作として処理します。通常コマンドとして扱われるとは限りません。非同期応答は対象の接続を照合し、切断済み・別接続の結果を現在の画面へ適用しません。

## ファイル転送API

line-v1はテキストコマンド、binary-v1は接続上のバイナリ受け渡しです。予約・チャンク・確定・状態照会・取消を区別し、オフセット、サイズ、SHA-256、所有会員、名前空間、登録先権限を検査します。公開保管庫と非公開メール添付の命令は分離します。旧FILEPUT/FILEGETの小さいチャンク上限を通常入力上限と混同しません。

Web対応コネクタは64KiB単位の転送を用います。更新結果が不明な場合は同じ予約を照合し、完了済みを重複登録しません。受信完了と登録完了、送信完了と利用者の保存完了は異なります。各方式の成功は個別完了通知で確定します。

独自クライアントを実装する場合、[0.75のプロトコル実装](https://github.com/matsuotakeshi/liner-notes/tree/v0.75/src)と同版のテストを使用します。以下の詳細リファレンスに従い、成功応答を推測せず、エラー時にオフセットを照合してください。

## line-v1の要求と応答

RAW表示で使用します。RAWでもTelnet制御は維持します。

| 要求 | 応答 |
|---|---|
| FILEMETA id | FILE id size sha256、END FILE |
| FILEGET id offset | FILEDATA id offset count base64 |
| LINECONF [ROOMS [after]] | ROOM id title / CONFERENCE END NEXT id THROUGH id |
| LINECONF HISTORY room [after] / LINECONF NEW [room [after]] | LINE id room user time name \| body / CONFERENCE END NEXT id THROUGH id |
| LINECONF POST room text | CONFERENCE SAVED id |
| LINECONF POSITION room / LINECONF SEEN room id | CONFERENCE POSITION room id |
| LINECONF CREATE room title | CONFERENCE CREATED room |
| FILESTART size sha256 name64 description64 | UPLOAD id |
| FILESTARTIN size sha256 name64 description64 category64 | UPLOAD id |
| FILEPUT id offset base64 | RECEIVED id next_offset |
| FILESTATUS id | UPLOADSTATUS id ACTIVE/COMMITTED/CANCELLED received size sha256 |
| FILEFINISH id | UPLOADED id size sha256 |
| FILECANCEL id | UPLOAD CANCELLED id |
| FILECHECK category64 | FILEBOARD READY |

名前（100バイトまで）・説明（240バイトまで）・分類（48バイトまで）はUTF-8のBase64です。名前は必須です。空の説明や分類は `-` で表し、項目の区切りには半角空白を1つ使います。ハッシュは小文字16進64桁です。通常FILEPUTは672バイト、FILEGETは最大768バイト。現在の通常入力行上限4096バイトへ拡大しても、この互換チャンク値は変更しません。FILEPUTBLOCK/FILEGETBLOCKは最大65536バイトで、長い要求はコネクタのBLOCK/DATA経路を使います。

主な拒否応答は `ERR vault denied` / `ERR no file` / `ERR vault busy` / `ERR vault limit` / `ERR vault storage` / `ERR vault syntax`。予約操作ではその時点の認証と所有者を確認します。一般会員は自分の予約だけを扱い、管理者の状態照会・取消権限と本人の書込・確定権限を区別します。

転送方式の記録に失敗し、`ERR vault protocol log … reservation id` が返った場合は、すでに予約が作成されています。新たに予約する前に、その番号を使って `FILESTATUS id` で状態を確認してください。`FILEFINISH id` で `ERR vault protocol log …` が返った場合は、その要求での公開処理には進んでいません。

## binary-v1

認証後に `TRANSFER BINARY` を送り、`BINARY READY binary-v1` の後にフレームを送ります。Telnetは双方向BINARY交渉が必要でIACのエスケープを維持します。転送中はメニュー・エコー・通常命令を混入させません。

フレームは `~` 1バイト、ペイロード長4バイト（big endian）、ペイロード。要求長1〜1024、応答長最大2048バイト。IDとオフセットも4バイトbig endianです。

長さには種別の1バイトを含め、先頭の `~` と長さ欄の計5バイトは含めません。`R`、`W`、`D` のペイロードは種別、ID、オフセットの順に始まります。`R` の長さは9、768バイトを書き込む `W` の長さは777です。

| 種別 | 内容 |
|---|---|
| L | FILEMETA/START/STATUS/FINISH/CANCEL等の改行なし行要求 |
| R | ファイルID+オフセット、最大768バイト取得 |
| W | 予約ID+オフセット+1〜768バイト書込 |
| Q | 正常終了。E応答後にBINARY CLOSEDと元画面 |
| T応答 | 通常の転送応答文字列 |
| D応答 | ファイルID+オフセット+0〜768バイト |

終了要求 `Q` の後は、まず `E` をフレームとして受け取り、その後の `BINARY CLOSED` を通常の行として確認してから次の命令を送ります。TCPの受信単位と応答の区切りは一致するとは限りません。

After sending the `Q` frame, read the `E` frame and then the `BINARY CLOSED` text line before sending the next command. Both replies can arrive in one TCP read.

1要求ずつ応答を待ちます。不正フレーム・未対応種別・通常BBS命令混入は切断。途中フレームは15秒、モード待機は60秒で切断します。これは外部lrzsz helperの無通信120秒とは別です。会員停止・認証失効時も通常画面の文字を混ぜず切断します。

## Python送受信クライアント

```sh
python3 scripts/vault-upload.py --connector binary-v1 --host 127.0.0.1 --port 2222 --user bob --state upload.json sample.zip
python3 scripts/vault-upload.py --connector binary-v1 --host 127.0.0.1 --port 2222 --user bob --state upload.json --resume sample.zip
python3 scripts/vault-upload.py --connector binary-v1 --host 127.0.0.1 --port 2222 --user bob --state upload.json --cancel
python3 scripts/vault-download.py --connector binary-v1 --host 127.0.0.1 --port 2222 --user bob 1 received.zip
```

省略時はline-v1。scripts一式が必要です。パスワードは対話入力し、引数・stateには保存しません。stateは接続先・会員・コネクタ・元ファイルパス・名前・説明・サイズ・ハッシュ・予約状態を持つ私有ファイルです。初回に既存stateを上書きしません。受信先も未作成パスです。

再開は元ファイル全体と接続先・会員・サーバー状態を照合します。切断時に自動再接続・取消をせず、開始応答を失ってID不明の場合も重複予約しません。確定後もstateを保持し、公開済みの再確定は別IDを作りません。確定後のcancelは拒否します。

## 保存とワーカーの境界

掲示板と保管庫は別々のキューを使います。掲示板は通常の操作と切断時の保存を受付順に処理し、保管庫は通常操作と転送補助の受付枠を分けて処理します。両キューの間で応答の順番は保証されません。保管庫の処理中に認証世代が変わった場合、取得した本文や一覧は返しません。

TransferBackendのinfo/read/start/write/status/finish/cancelを、line/binaryの符号化から分離します。保管庫ワーカーは会員DBを直接開かず、会員ワーカーが解決した主体と認証世代を使います。遅延応答を再利用済み接続枠へ送らず、確定直前にも認可を再確認します。ただし既に保存に入った処理は切断と同時でも完了する場合があるため、結果不明では状態照会を使います。

未公開予約は一覧に出ません。容量予約はOSのディスク事前割当ではなく、空き容量不足では失敗します。実体は内部IDから作り、利用者指定名を保存先パスにしません。確定にはサイズ・SHA-256・同期を確認し、未公開一時ファイルと公開記録を区別します。ローカル保管庫はハードリンク対応のファイルシステムが必要です。同時予約は全体24件、1主体2件で、完了・取消で枠を解放します。

## コネクタと認可の境界

`CONNECTOR UPDATE` の名前・題名・本文には、各バイトを小文字の16進数2桁で指定します。途中に NUL（`00`）を含む文字列、大文字の16進数、奇数桁の入力は拒否されます。

Encode each byte in the name, title and body of a `CONNECTOR UPDATE` request as two lowercase hexadecimal digits. Embedded NULs, uppercase digits and incomplete pairs are rejected.

WebUIなどのコネクタは、RAW接続で `CONNECTOR OPEN` に64桁の小文字16進マーカーを渡して応答を区別します。この交渉は会員ログインや権限の代わりにはなりません。分割転送や共有ボードの要求にも、会員状態・機能の利用条件・対象の権限確認が適用されます。

`LINKAPPLY` の発信元と記事の識別子も、それぞれ小文字16進64桁で渡します。先頭のゼロは省略しないでください。

For `LINKAPPLY`, send each origin and article identifier as exactly 64 lowercase hexadecimal digits, including any leading zeros.

`CONNECTOR SYNC` は同じマーカーと32桁の小文字16進識別子で現在の接続状態を確認します。認証入力や編集中でも入力本文として扱わず、秘密入力の内容を返しません。`CONNECTOR LITERAL` は許可された編集状態で次の1行を本文として扱うための指定です。要求の受理と、その後の操作の認可は別に確認します。

表示された本文や案内文は、認証や権限解除の証明にはなりません。コネクタからの操作も、その接続の会員・認証世代・対象ボードの権限に従います。既存のRAW／Telnetコマンドと保存形式は共通です。

ログアウト・権限失効後に、以前の接続の認証結果や入室許可を再利用することはできません。コネクタは応答の宛先と成否を確認し、失敗した操作の本文を表示しないようにします。

端末のメニュー表示や入力状態は、会員認証・アクセス権とは別に扱います。表示方法にかかわらず、認証結果や入室許可は接続を確認してから適用され、権限失効後の応答を利用して閲覧を再開することはできません。

通知・転送終了・外部ゲームからの復帰も、現在の接続状態に従って処理します。通信断後や権限失効後の通知で、終了した接続の操作を再開することはありません。
