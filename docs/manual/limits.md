# システム上限と無制限指定

## 実行時上限

`limits.conf` は運用上限の設定です。正の値を指定し、実装上限を超える値と0は拒否します。値の変更は本体再起動で反映します。

| キー | 既定値・実装上限 |
|---|---:|
| members | 累計999,999会員 |
| boards | 1,024ボード |
| input_bytes | 4,096バイト/入力行 |
| body_bytes | 262,144バイト（256KiB）/記事・メール本文 |
| file_bytes | 1,073,741,824バイト（1GiB）/ファイル |
| batch_files | 16ファイル/一括 |
| batch_bytes | 17,179,869,184バイト（16GiB）/一括 |
| connections | 既定128接続、実装上限320接続 |
| transfers | 24同時転送。転送ヘルパーからの保管庫要求には24件分の枠を確保し、通常の保管庫要求16件と分けます。処理は共通の受付順で進むため、通信終了後も登録に時間がかかる場合があります。 |

UTF-8のバイト数であり、日本語の文字数ではありません。Web・Apache・外部転送・保存先の空き容量に、より小さい制限がある場合はそれも適用されます。

通常接続と内蔵SSHは1回に最大512バイトずつ読み取ります。複数回に分けて届いた入力も行末までつなげるため、1行の上限は `input_bytes` で確認してください。

`connections` はTelnet・内蔵SSH・ゲームを起動している利用者を含む、1つのBBSプロセスの接続数です。専用Doorで使える枠数は別に設定します。例えば専用Doorを256枠にしてゲーム外にも64接続分を確保する運用では、`connections=320` を指定します。大きくする前に、メモリ・ファイル記述子・プロセス数の制限と負荷時の応答時間を検証してください。

## 保存件数・容量のquota

記事・メール・投稿者単位の件数制限は別の起動設定で、0はそのquotaを無制限にします。保管庫と非公開添付のlimitsは各領域に適用します。

記事・メールの件数は累計です。取り消し・削除・本文回収をしても、そのIDを再利用したり、累計の採番枠を戻したりはしません。保存容量の回収と、累計件数の制限解除を混同しないでください。

| vault-limits.conf | 配布既定値 | 0 |
|---|---:|---|
| max_files | 累計2,000ファイル | 件数quota無効 |
| max_events | 10,000イベント | イベントquota無効 |
| max_bytes | 17,179,869,184バイト（16GiB） | 容量quota無効 |

保管庫の `max_events` には索引に記録済みの件数に加え、受信中のファイルごとに確定または取消用の1件を見込みます。
新しい受信を始めるには開始と終了の計2件分が必要です。再起動しても受信予約は残り、取り込みなどにその終了枠は使えません。
管理コピーは登録・転送方式・ASCII属性の最大3件分の空きを確認してから開始します。実際に記録するのは必要な項目だけです。

`max_events` を引き下げるときは、記録済みの件数と進行中の受信予約数の合計を確認します。
たとえば記録済みが3件、受信中が1件なら、合計4件です。上限4件ではその予約の確定・取消分が残ります。
上限を3件に下げると、既存の索引を読み戻せても確定・取消を追記できません。
取消時は転送途中のファイルを削除した後で取消を記録するため、記録できなければ予約だけが残ります。
上限を変更する前に受信を終えるか、必要分の上限を確保してください。

Before reducing `max_events`, add one slot per active upload to the recorded count.
With three records and one active upload, a limit of four leaves room to record
the outcome. A limit of three still lets the vault read the index but prevents
it from recording completion or cancellation. Cancellation removes the partial
file before appending its record. An active reservation can therefore remain
without the partial file if the write fails.

取り込みは1件分の空きが必要です。これらの操作では、索引に必要な空きがない場合、ファイル番号を割り当てずに上限エラーを返します。
このエラーだけでは保管庫内のファイルの状態や空き容量は確認できません。

An import needs one free index entry. If the index has too few free entries, the operation stops before checking stored file sizes or assigning a file ID.

既存運用の設定ファイルが小さい場合は更新しても自動で上書きしません。quota無効はIDや整数の上限、ディスク容量がなくなる意味ではありません。記事・メール・会員・ファイルの業務IDは整理後も再利用せず、ファイルIDには2,147,483,646の表現上限があります。

各保管庫の `limits.conf` では、1行に `max_files=2000` のように空白を入れず、各項目を1回だけ指定します。
値は符号のない半角10進数で、`max_files` と `max_events` は最大2,147,483,646、`max_bytes` は最大18,446,744,073,709,551,615です。設定値には桁区切りを入れません。
空行と先頭が `#` の行は無視します。重複、未知の項目、範囲外の値があると保管庫を開けません。

## その他の制限

会員レベル0〜5、グループ1〜100、メール添付1通16件。プロフィールの1行自己紹介は320バイト、長文は8192バイト、ハンドルは80バイト。Gatherは70文字×10行、チャットは512バイト/発言。Door設定32件、同時枠はゲームごとに1〜32です。

Web max_sessionsの配布例は64で、本体接続枠とは独立です。補助端末を開くと追加接続を使用します。上限までの設定が可能なことと、その最大組合せでの長期運用を検証済みであることは別です。
