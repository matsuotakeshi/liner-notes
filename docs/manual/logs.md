# 監査ログ・接続履歴・取得回数

| 履歴 | 内容・入口 |
|---|---|
| AUDIT | 記事の取り消し・題名・投稿者変更、管理操作 |
| BOARDLOG | ボード設定変更 |
| BOARDACCESS 番号 | ボードの閲覧・投稿履歴 |
| FILEAUDIT | 保管庫の登録後変更・方式記録 |
| FILEHISTORY / FILESTATS | 取得履歴 / 完了確認済み回数 |
| USERLOG / USERTABLE | 接続履歴 / 接続単位の表 |
| USERSTATS | 累計接続回数・利用時間 |
| チャットログ | 設定済みの保存先へ共通発言を保存 |

`AUDIT ARTICLE 番号`、`AUDIT ACTOR ログイン名`、`AUDIT ACTORID 会員番号` は記事・操作者の絞り込みで、併用できます。`AUDIT REFRESH` は再取得、`AUDIT ALL` は全体、`+` は続きです。操作権限・担当範囲を確認します。

`USERLOG`・`USERTABLE`・`USERSTATS` はログイン必須で、対象省略時は本人分です。他会員番号またはALLの指定は、通常は全体管理者に限定されます。`--userlog-public` または `--rtbbs-member-policy` を有効にすると、登録会員も他会員分・ALLを閲覧できますが、ゲストは閲覧できません。これらの公開設定で接続管理の権限が増えることはありません。任意の会員公開設定は[会員設定](personal-settings.md)を参照してください。過去のUSERLOGにある接続番号を現在の強制切断へ使わず、CONNECTIONSで現在の接続を確認します。

`BOARDLOG`・`BOARDACCESS`・`USERLOG`・`USERTABLE`・`FILEHISTORY`・`FILESTATS` の続きは `+` で表示します。選択した履歴と対象を引き継ぎますが、各要求で権限を確認するため、途中で担当や権限が変わると続きが拒否される場合があります。

`USERLOG` は接続やログインなどの出来事を、`USERTABLE` は接続ごとの利用状況を表示します。両者のページの区切りは異なります。`USERSTATS` は指定した範囲をまとめて集計するため、続きのページはありません。

`USERLOG` lists events and `USERTABLE` groups activity by connection. Their page boundaries can differ. `USERSTATS` returns a single summary for the selected scope.

RAW接続で `USERLOG` と `USERTABLE` を読み取る場合は、成功したページの末尾にある
`END NEXT 番号` まで受信してから続きを判断します。番号が 0 なら最終ページです。
接続が途中で切れて末尾を受信できなかった場合は、最後に表示された行から続きの番号を推定しないでください。

For RAW clients, wait for the complete `END NEXT` line on a successful
`USERLOG` or `USERTABLE` page. Zero marks the last page. If the response is
interrupted, do not infer the next position from the last row received.

`FILEAUDIT [位置]` は全体管理者向けの保管庫変更履歴で、ファイルボードのSIGOP担当だけでは閲覧できません。

`FILEHISTORY` は全体管理者向けの取得履歴です。`FILESTATS` は閲覧可能なファイルの回数を表示し、全体管理者には非公開・削除済みでも累計が残るファイルの回数を表示できます。ファイルボードの取得履歴保持件数を減らしても、累計取得回数は維持します。履歴の継続番号は保持中の記録に対する位置であり、整理をまたいで固定される識別子ではありません。

取得回数が見えても、誰が取得したかを確認するには全体管理者の権限が必要です。非公開・削除済みで累計が0のファイルは、管理者の回数一覧にも出ません。

Viewing a file’s download count does not grant access to individual download records. Even the administrator’s count list omits inaccessible or deleted files with no recorded downloads.

取得完了は転送コネクタの個別完了通知に基づきます。一括途中失敗でも成功分の履歴は保持し、未完了を成功にしません。WebではHTTPへの送出完了であり、利用者のディスク保存完了までは保証しません。

ログの保存先は[設定一覧](configuration.md)。保持件数は全体またはボード設定、日数整理は[外部管理ツール](backup-recovery.md)で明示します。集計・業務IDは保持しても整理後の内部連番・接続番号は変わる場合があります。監査証跡を必要な期間保存してから整理してください。
