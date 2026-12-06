# v0.77 データ・ドメイン監査

基準コミットは `e1f4c52f2851aabb511111c7d6084432c337bd0b`。この記録は会員・記事・メール・保管庫の認可と読書、SQLiteとジャーナルの境界、オフライン復元の調査を扱う。テストデータは一時領域に生成した。

## 初回監査と修正

| 指摘 | 基準コミットの箇所 | 条件と影響 | 修正 |
| --- | --- | --- | --- |
| RT-01 Medium | `src/storage_records.inc:52` の `row_size`、`row_insert`、`row_load`、`scripts/structured_db.py:47` の `encode` | 固定長記事・メール・下書きは本文領域が1,024バイトだが、構造化レコード変換器の一部は可変長形式の上限まで受理した。旧スキーマのメール添付数と属性長も相互に未照合だった。不整合な保存データの再構成に影響する。 | `8ee5e7b`。C/Pythonの両方で物理形式と長さを照合し、可変長形式の本文上限262,144バイトを維持した。 |
| RT-02 Low | `src/storage_records.inc:65` の `row_load`、同159行の `row_block` | 別行の再構成が途中で失敗すると、上書き途中のバッファに前行のキャッシュ範囲が残った。符号付き64ビットの最終ブロックでは、範囲終端の先行加算もオーバーフローし得た。 | `8ee5e7b`。再構成前に旧範囲を無効化し、長さの差と乗算の上限で対象範囲を検査した。 |
| RT-03 Medium | `src/board.c:221` の `article_body`、`src/mailbox.c:81` の `mailbox_body`、`src/members.c:313` の `members_draft` | 破損した永続作業索引の本文長・位置を宛先容量と再照合せずに使用した。正常なジャーナル更新で索引を作る際の検査は、破損した索引を再利用した場合の境界を保証しない。 | `f88d312`。`db_read_text` で宛先、終端、位置、短い読み込みを検査し、失敗時は本文を返さない。下書き題名の終端も確認する。 |

## ドメイン経路の確認

| 対象 | 確認した経路・条件 |
| --- | --- |
| 会員・認証 | `authentication_core` は会員ストレージ、入会・停止状態を確認してセッションに `moderation_epoch` を渡す。`members_auth` は登録ごとに16バイトの乱数saltを生成し、PBKDF2-HMAC-SHA256を600,000回実行する。照合には `CRYPTO_memcmp` を使用する。`members_key_auth` は削除・申請中会員を除き、鍵登録の照合を行う。結合先のSSH transportは別の監査領域。 |
| 記事・巡回 | `article_core.c` の `identity`、`posting_access`、`ordered_thread`、`article_append_page`、`article_mark_seen` を追跡した。ページ取得時はボードACL、ルート・個別記事の所属と表示可否を確認する。ページ当たり8件、走査は256件まで。ページ一覧操作と本文閲覧時の既読更新は別要求。 |
| メール・添付 | `mail_core.c` の `authorize_sender`、`reply_matches`、`write_check` から会員世代、送信者・受信者、返信元、添付を確認した。添付の読出しに `mailbox_attachment_readable` を使う。メールの既読記録後に本文I/Oが失敗すると既読は残る。これは [既存メール仕様](MAIL_READING.md)に定義され、失敗時は部分本文を返さない。 |
| 保管庫・転送 | `vault.c` の `board_allows` は保管庫階層の権限・パスワード世代を確認する。`vault_upload_write_block` は所有者、位置、再送範囲、書込み前の認可を検査し、`vault_upload_finish` で完了サイズと内容を確かめる。子一覧の `VaultQueryChildren` は旧カーソル互換のため7件の残りと次ページ8件を保持できる。配列と既存単体試験でも15件を確認した。 |
| ストレージと復元 | `storage_sqlite.c` の `storage_write`、`storage_sync`、`storage_close` を追跡した。書込みのトランザクション、失敗時のrollback、未確定のクローズを確認した。`database_tools.py` の `import_copy`、`backup`、`restore` は別コピーから移行し、ストリームハッシュ、SQLite整合性・外部キー検査を使用する。変換失敗時の未公開と既存ファイル保持を試験した。 |
| データ互換性 | 永続レコードはフィールド単位のリトルエンディアン表現。作業索引のネイティブ構造体は `db_signature` がビルド、ポインター・整数幅、バイト順を照合する。検査した保存形式には変更がない。`tests/test_x86_abi.c` は64ビットのファイル位置と、FreeBSD i386の符号付き32ビット `time_t` 上限（UTC 2038-01-19 03:14:07）を個別に扱う。 |

## 修正後の再監査・試験

対象は基準コミットに上記2件の修正を適用したコード。Windows amd64、UCRT64 GCC 16.2.0、ローカルSQLite、OpenSSLで実行した。

* `tests/test_storage_relations.c`、`tests/test_storage_normalized.c`。スキーマ2～5、0～16添付、最大可変長記事、旧固定長本文の境界、末尾ブロック、失敗後のキャッシュ再取得、トランザクションのrollbackを通過した。
* 上のC実行ファイルが生成したSQLiteデータを `tests/test_structured_relations.py` と `tests/test_storage_normalized.py` で再構成した。7件成功、POSIXディレクトリfsyncを使う1件はWindowsのためスキップ。変換対象はコードで生成した会員・記事・メール・保管庫ファイル。アーキテクチャは同一。バックアップ在庫試験 `tests/test_db_backup_inventory.py` と生成定義の `normalized_fields.py --check` も通過した。
* `test_article_core`、`test_authentication_core`、`test_member_core`、`test_mail_core`、`test_vault_query_core`、`test_vault_management_core`、`test_traversal_core` のC単体試験を `-Wall -Wextra -Werror` でビルド・実行した。記事・メール参加者と認証世代、ACL変更、不可視記事、失敗時の出力消去、保管庫の型付きページ契約を含む。
* `db_read_text` はWindowsファイルディスクリプターと一時ファイルで、正常読取り、容量不足、位置の上限、途中EOFを確認した。SQLite仮想ファイルディスクリプターを使う同じ契約をPOSIXの `test-storage-init` に追加した。
* GCC `-fanalyzer` を `src/authentication_core.c`、`src/member_core.c`、`src/mail_core.c`、`src/vault_query_core.c`、構造化レコードを取り込む `tests/test_storage_relations.c` に適用した。調査時の診断出力は0件だった。

### 最終SHAで必要な検証

完全な `make check`、POSIXディレクトリfsync、SQLite仮想FDの統合試験、実32/64ビット局間のデータ往復、実機でのバックアップからの起動、並行処理の高負荷・TSan、最終パッケージの導入・更新については、上記Windows試験からは判定できない。最終SHAのHosted・Native CIと配布物の試験証跡で確認する。

## UI変更の独立再監査

基準コミットからのSession・UI変更をストレージ担当から再確認した。

* `session_core_submit` はリクエストの会員・認証世代・接続ID・スロット・ボード別許可情報を接続の値から設定する。`session_core_matches` と `session_result` で接続IDとスロットを照合してから状態や表示に反映する。ログアウト時の保留要求は拒否し、失効時は `clear_identity` とUI状態の消去を行う。パスワード世代通知は `session_core_password_epoch` が同じ有効な会員・接続での単調な更新に限定する。
* 絵理香K版は `erika_execute` から `article_append_page` で可視の同一ルートの記事IDを取得し、本文は改めて `article_read` で再認可する。ページ中断は未表示分を破棄する。`erika_tick` は最終本文の送信キューが空になってから対象IDの `article_mark_seen` を要求し、同Coreが世代・ボード・記事を再確認する。
* WWIVの本文は同じ読書Coreを使用するが、最終ページのキュー投入直後に既読を要求していた（RT-04 Medium）。出力が詰まった状態の切断で、その記事が未読から消える可能性があった。`63d1a1a` で `wwiv_tick` が送信キューの排出を確認してから記録するよう修正し、待機中の記事ID・ボードIDはアダプター側に保持する。新しい `SessionUiSnapshot.hold_input` を `session_ready` が参照するため、次の入力が先に消費されない。接続側での排出までを確認でき、相手端末での表示完了はプロトコルから観測できない。
* Windows amd64でWWIV、共通Session、共有アダプター、送信待ちを模擬する実アダプター試験の翻訳単位を警告エラー設定でコンパイル検査した。実アダプター試験のPOSIX実行はHosted CIの確認項目とした。既存のTelnet試験が正常配送での既読を扱い、追加した契約試験が出力待ち、次入力の保留、ページ中断、失効を扱う。
* GNU make の展開結果（110ターゲット、うちPHONY 93）を走査した。Cソースを前提に持つ差分ビルド対象について、リポジトリ内ヘッダーの推移的includeと6個の新規契約ヘッダーの依存を照合した。追加漏れ2本は `6ddc1ac` で修正後、再照合で0件。WindowsでSession/UIライフサイクル試験と依存境界11試験も実行して成功した。

### ローカルLinuxでの追加検証

コミット `47720e128401815feca4a1bf3453033d0baa0d8a` の `git archive` を使い、Alpine Linux 3.22.6 x86_64（Linux 6.12.110、GCC 14.2.0、SQLite 3.49.2）で次の試験が成功した。一時VMはネットワークカードを持たず、テスト用会員・記事・ファイルのみ使用した。ループバックの通信と試験プログラムは非rootで実行した。

| 実行 | 確認結果 |
| --- | --- |
| `make test-adapters && ./test-adapters` | 実アダプターで出力待ち、中断、会員失効、古い処理結果の破棄を確認した。 |
| `make test-wwiv` | Telnet上でBBS/PDS、読了と新着巡回、メール、再起動、他UIからの返信を確認した。 |
| `make test-erika-k` | Telnet上で階層移動、アペンド表示、ページ中断時の未読保持、電報・チャット、他UIからの返信を確認した。 |
| `make test-storage-init test-storage-relations test-storage-normalized` | POSIX上でSQLite仮想FDの読取り契約と初期化失敗、スキーマ2～5の添付数・復元・ロールバック、CとPythonの互換性を確認した。付属Python試験8件が成功した。 |

各コマンドの終了コードは0。上記は開発中のx86_64コミットに対する記録であり、最終mainの32bit実機、OS別パッケージ、強制アクセス制御の受入証跡は各CIで取得する。
