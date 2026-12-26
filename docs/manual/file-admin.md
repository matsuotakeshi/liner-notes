# ファイルボードと登録済みファイルの管理

ファイル形式の保管庫では、別のプロセスが `index.dat` を使用中のとき、管理ツールから同じ保管庫を開けないことがあります。実行中の処理が終了してから再試行してください。ロック解除のために `index.dat` を削除すると、登録情報を失います。

## ボード設定

```text
FILEBOARDSET パス|閲覧ACL|登録ACL
FILEBOARDNAME パス|表示名
FILEINFOEDIT パス
FILEBOARDSIGOP パス|会員番号
FILEBOARDSIGOP パス|NONE
FILEBOARDPASS パス
FILEBOARDPASS パス NONE CONFIRM
FILEBOARDOPTIONS パス|BOARDまたはMENU 表示順 取得履歴保持件数
```

ルートのパスは `-`。階層の親から閲覧条件・パスワード・SIGOP権限を適用します。MENUは振り分け専用で登録できません。取得履歴保持0は無制限です。履歴を削っても累計取得回数は保持します。

例えば `FILEBOARDOPTIONS Docs|BOARD 7 100` で、Docsの表示順を7、取得履歴の保持件数を100に設定します。`BOARD` または `MENU` に続けて、表示順（0～4294967295）と保持件数（0～1000000）を半角空白一つずつで区切ります。数値は符号や先頭のゼロを付けずに入力します。ファイルまたは進行中のアップロードがあるボードは `MENU` に変更できません。

既存ボードの `FILEBOARDSET` で変わるのは閲覧と登録の条件です。表示名、案内文、担当者、パスワード、表示順、取得履歴の保持件数は維持されます。子ボードを新設する場合は、先に親ボードを作成してください。

たとえば `A/B/C` を一般会員に公開するときは、ルート、`A`、`A/B`、`A/B/C` の閲覧条件を確認します。
`A/BB` のように名前の似た別のボードの設定は影響しません。表示順を変えても親子関係は同じです。

For ordinary members to read `A/B/C`, check the read permissions on the root, `A`, `A/B` and `A/B/C`.
A similarly named board such as `A/BB` is outside that path. Changing menu order does not change the hierarchy.

`FILEBOARDNAME` の表示名はUTF-8で80バイトまでの1行です。例えば漢字やかなを1文字3バイトで入力した場合、26文字で78バイトになります。複数行の説明には `FILEINFOEDIT` を使います。

`FILEBOARDNAME` accepts a single line of up to 80 UTF-8 bytes for the display name. Use `FILEINFOEDIT` for a multiline introduction.

閲覧条件と登録条件の両方に保存済みの文字列をそのまま指定すると、管理権限を確認したうえで成功を返します。この場合、索引に新しい設定記録は追加されません。

On an existing board, `FILEBOARDSET` updates the read and upload rules together. It preserves the display name, guide, SIGOP, password, display order and download history limit. Create the parent before adding a child. If both rules match the stored text exactly, the command checks management rights and succeeds without adding another index record.

`FILEBOARDINFO パス` は閲覧可能なボードの設定・案内表示です。`FILEINFOEDIT パス` による編集には管理権限が必要で、閲覧できるだけでは編集できません。担当解除やパスワード変更は後続の操作にも適用されます。

たとえば `A/B` だけを担当するSIGOPは、`A/B/C` やその下の担当者を変更できます。
`A/B` 自身の担当者を変更するには、さらに上のボードの担当権限か保管庫全体の管理権限が必要です。
`A/BB` は `A/B` の担当範囲に含まれません。

A SIGOP assigned only to `A/B` can appoint a SIGOP on `A/B/C` and its descendants.
Changing the assignment on `A/B` itself requires authority on a higher board or global vault management rights.
The assignment on `A/B` does not cover `A/BB`.

案内文の保存後は `FILEBOARDINFO パス` で末尾まで確認してください。保管庫の索引には、長い案内文が複数の記録に分かれて保存されます。途中で切れた記録が残ると、保管庫を開けません。元の索引とファイルを保全し、別の場所で同一時点のバックアップから復元を確認してください。

案内文を更新するには、索引に開始と確定の2枠に加え、UTF-8の本文236バイトごとに1枠（端数切り上げ）の空きが必要です。たとえば237バイトなら4枠を確認します。実際に使う枠が少なければ、差分は次の操作で使えます。空き不足で事前に拒否された場合、元の案内文は残ります。

A guide update needs two journal slots plus one per 236 bytes of UTF-8 text, rounded up. A 237-byte guide requires four free slots. Any unused slots remain available. If this capacity check fails, the previous guide remains intact.

`FILEBOARDOPTIONS` の後に `ERR vault log storage` が出た場合、設定保存は成功し、その後の取得履歴整理に失敗しています。RTBBSでは設定済みと整理失敗を分けて案内します。`FILEBOARDINFO パス` で保存された種別・順序・保持件数を確認し、履歴の保存領域の空きと書き込み権限を点検してください。復旧後に現在値が意図した設定と一致していれば、同じ属性を明示的に再設定して整理をやり直せます。設定自体の保存エラーの場合は、先に保存状態を確認します。`FILEHISTORY` と `FILESTATS` で履歴の件数と累計を別々に照合してください。

## ファイル管理

登録者を変更するには、`FILEOWNER 番号 会員番号` で変更先の会員番号を指定します。ボードの担当者を外す場合は `FILEBOARDSIGOP パス|NONE` を使います。登録者の変更には `NONE` を使えません。変更先には有効な会員を指定してください。存在しない会員や利用停止中の会員を指定すると、保管庫に変更要求を渡す前に拒否されます。

| 命令 | 用途 |
|---|---|
| FILEOWNER 番号 会員番号 | 登録者変更 |
| FILERENAME 番号 名前 | 登録名変更。IDと実体は維持 |
| FILEDESC 番号 説明 | 説明変更。RTBBSで番号だけを指定すると、既存の説明を消去します |
| FILEASCII 番号 ON/OFF | 端末で直接表示するテキスト属性 |
| FILECATEGORY 番号 パス | 分類変更 |
| FILEHIDE 番号 CONFIRM | 公開を停止 |
| FILERESTORE 番号 CONFIRM | 再公開 |
| FILEDELETE 番号 CONFIRM | 削除・本体回収。復元不可 |
| FILECOPY 番号 宛先 / BATCH COPY 宛先 | 担当範囲間コピー |

保管庫に保存できる登録名はUTF-8で最大100バイト、説明は最大240バイトです。全角文字を含む場合は文字数とバイト数が異なります。登録名に `/`、`\`、`:` は使えず、`.` と `..` も指定できません。説明は空にできます。

File names in the vault can contain up to 100 UTF-8 bytes and descriptions up to 240. Names cannot contain `/`, `\` or `:`, or consist of `.` or `..`. Descriptions may be empty.

アップロードの予約番号だけでは、ファイルをコピーしたり分類を変更したりできません。
公開を停止したファイルも、停止中はコピーや分類変更の対象になりません。
再公開が必要な場合は、実体の内容と公開範囲を確認してから `FILERESTORE` を使ってください。

担当者は公開停止中でも登録名や説明を訂正できます。削除したファイルは訂正も再公開もできません。

Managers can correct the name or description of a hidden file before restoring it.
Only published files can be copied or moved. Deleted files cannot be edited or restored.

容量と次の登録番号を調べるときは、索引にない番号付きの実体（`.bin`）や転送途中のファイル（`.part`）も数えます。
受信予約がある場合、実体と転送途中のファイルを数えた後、予約量に足りない分だけ加算します。
たとえば12バイトの予約のうち5バイトを受信済みなら、残り7バイトも確保されます。

保管庫のボードを設定している場合は、登録先の名前も確認してください。登録先が見つからないと、管理取り込みでは指定エラー、アップロード予約ではアクセス拒否になります。どちらもこの時点で登録番号を消費しません。

When vault boards are configured, check the destination name. A missing destination produces an invalid argument for an administrative import and an access denial for an upload reservation. Neither attempt consumes a file number.

登録番号は索引と実ファイルの最大番号の次から発行し、欠番を再利用しません。
受信予約の番号も含むため、最大番号は公開ファイル数とは一致しない場合があります。

The highest file number can include gaps and pending uploads. Use the file list to check which files are available.

一覧に出ていないファイルがある場合は、進行中の転送とバックアップを確認し、保管庫内で直接削除したり改名したりしないでください。

登録者が説明を変更したり削除したりできない場合は、対象ボードの登録条件に加え、親ボードの閲覧条件やパスワード変更の有無も確認してください。登録者であってもファイル名や登録者の変更には管理権限が必要です。

If the publisher cannot edit the description or delete a file, check the upload rules and the read permissions and passwords of parent boards. Renaming the file or changing its publisher requires management rights.

本人の説明変更・削除には閲覧・登録権限が必要です。管理コピーは元と先の両方の管理権限を確認します。登録者・説明・日付・ASCIIを保持し、新IDを発行して取得回数は0から始めます。新しいファイルとして容量・件数を消費します。

`FILECATEGORY` で分類を変える場合も、元と先の両方の管理権限が必要です。
分類変更では同じ登録番号と実体を使います。`FILECOPY` で複製する場合は、振り分け専用の
`MENU` を避けて、ファイルを登録できるボードを指定してください。
コピーの結果を確認できないときは、再実行する前にコピー先の一覧と履歴を照合してください。元の登録番号はコピー先の番号としては使えません。

管理コピーではコピー元の内容を登録時のSHA-256と照合してから、コピー先を索引に登録します。照合に失敗した場合は、コピー元をバックアップと比較してください。

Before recording a copy in the index, the vault checks the source against its original SHA-256 digest. If verification fails, compare the source file with the backup.

Both `FILECATEGORY` and `FILECOPY` require management rights on the source and destination boards.
Changing the category keeps the file and its ID. A copy needs a new ID and a destination that accepts files.
You cannot copy a file to a `MENU` board.

同じボード内で複製する場合も管理権限が必要です。親ボードでの担当変更は次の操作から反映されます。

Copying within the same board also requires management rights. Changes to a parent board’s delegation apply to the next operation.

管理コピーの実行者を調べるときは、コピー先の登録番号に対応する `COPY` の履歴を確認します。
ファイルの登録者と登録日はコピー元から引き継がれます。索引を整理した後に元の操作履歴を
調べるには、整理前に保存した索引のバックアップを使ってください。

登録者や ASCII 属性を変えたコピーをさらに複製すると、次のコピーには変更後の値が引き継がれます。`FILEAUDIT` で確認する際、登録記録はコピー元の登録者を示し、続く `COPY` と ASCII 属性の記録は複製を行った担当者を示します。

If you change a copy’s owner or ASCII setting and copy it again, the new copy inherits the updated values. The publication record identifies the source owner. The following `COPY` record and any ASCII flag record identify the operator.

旧形式の索引に残る `D` は公開停止を表します。この記録から停止した人や日時は特定できません。
履歴の実行者欄が `unknown` の場合、ファイルの登録者が停止したと推定しないでください。

A legacy `D` record marks a file as hidden. It does not identify who hid it
or when. An actor of `unknown` gives no grounds for attributing that action to
the publisher.

To identify who copied a file, check the COPY event for the new file number.
The file retains the original publisher and registration date. After index
compaction, use the pre-compaction backup to inspect the original audit trail.

受信後に名称や登録者を変更したファイルは、整理後も現在の名称と登録者で確認できます。
受信を確定した人と現在の登録者が異なる場合もあります。

After compaction, check a renamed or reassigned upload under its current name and
owner. The person who completed the upload may differ from its current owner.

転送方式を複数回記録した場合、整理後の索引には最後の方式が残ります。受信中の予約には確定や取消の記録を追加しません。

Compaction retains the last recorded transfer protocol. A pending reservation stays pending.

保管庫の索引を整理したら、ボードの階層、表示名、担当者、パスワードによる入室制限、案内文を確認してください。書き込みや同期に失敗した出力は、ファイルが残っていても復旧には使わず、原因を解消してから別の出力先に作り直します。

After compacting the vault index, check the board hierarchy, labels, delegated operators, password restrictions and guides. If writing or syncing fails, keep the original index. Resolve the error and create a fresh copy at a different path before restoring.

ファイルについても、整理前後で転送方式、現在の登録者、ASCII属性、非公開・削除状態が一致することを確認します。同期エラーの場合は最後の記録まで書かれていることがあるため、出力サイズだけでは成功を判定できません。

Compare the transfer protocol, current owner, ASCII setting and visibility or deletion state before and after compaction. A failed sync may leave even the final record in the output, so size alone cannot confirm success.

`FILEAUDIT [位置]` は全体管理者向けの変更履歴、`FILEHISTORY` は取得履歴、`FILESTATS` は完了確認済み取得回数です。履歴の転送方式は実際の登録・転送記録に基づき、古い未記録分を推測して補完しません。

複数の受信が同時に進むと、予約した順と確定する順が異なることがあります。
`FILEAUDIT` では、予約と確定・取消を同じ登録番号で照合してください。
履歴の通し番号は変更ごとに進みます。コピーの登録方式やASCII属性は、コピー先の登録番号でファイル詳細を開いて確認します。

Concurrent uploads can finish in a different order from their reservations.
In `FILEAUDIT`, match a reservation to its completion or cancellation by file ID.
Each event has its own sequence number. For a copy, open the file details for the
destination ID to check the registration method and ASCII flag.

取得履歴の `LINE` は行単位の転送、`UNKNOWN` は方式の記録がない履歴です。転送方式を変更しても過去の記録は変わりません。保管庫での管理コピーを示す `COPY` はファイルの登録方式で、取得方式の名前には使いません。

受信予約を作った本人が同じ登録方式を再指定した場合は、再起動後でも履歴は増えません。方式を変えるには履歴の空きが必要です。受信の確定または取消用に確保した枠は、方式の変更には使えません。

ファイル詳細の登録方式が `UNKNOWN` の場合、方式の記録がありません。コピー先の登録後に方式の記録だけが失敗した場合にも、この表示になります。ファイル詳細を取得できない場合は、閲覧権限、公開状態、実体の有無とサイズも確認してください。

In file details, `UNKNOWN` means the registration method was not recorded. This can also happen if the copy was registered but its method could not be saved. If details are unavailable, check read access, visibility, and whether the stored file exists and matches its recorded size.

`FILERESTORE` による再公開では、保管庫の実ファイルのサイズと内容を登録時の記録と照合します。公開停止のままエラーになった場合は、担当範囲を再確認し、復元用のコピーで実ファイルと索引の組み合わせを点検してください。サイズが同じでも内容が異なると再公開できません。

### コピーや削除が途中で止まった場合

保管庫の `index.dat` は先頭8バイトが `LNVLT001` で、続く各記録は640バイトです。
ヘッダーが違う場合や末尾に不完全な記録がある場合は、読み込みに失敗します。
長さが合っていても内容の整合性は保証できません。原本を切り詰めず、バックアップのコピーを使って履歴と実体を確認してください。

The vault rejects an unexpected index header or an incomplete final record. A matching file length alone does not establish integrity. Keep the original intact and check the history and payloads on a separate backup copy.

取り込みと管理コピーでは、実体の書き込み・同期に失敗した場合や、索引への記録前に権限・件数の検査で拒否された場合、新しく作成した実体の削除を試みます。
削除できた未登録の番号は次回の登録で使われることがあります。索引の書き込みを始めてからエラーになった場合は実体を残します。エラーの表示だけで未登録と判断せず、次の手順で確認してください。

1. 追加の変更を止めてエラーと対象IDを控えます。再起動しても操作が取り消されるとは限りません。保管庫の索引・実体とDBを同じ時点で[バックアップ](backup-recovery.md)してください。
2. コピーでは管理者が `FILEAUDIT` とコピー先の一覧・詳細を確認します。登録済みならサイズ・ハッシュ・転送方式・ASCII属性を元と照合します。登録後に付随情報だけが失敗する場合があるので、同じコピーをすぐ繰り返さないでください。必要に応じて公開を止め、検証用の復元先で確認します。不整合がある場合は索引や実体を直接編集せず、整合したバックアップからの復旧を検討します。
3. 削除記録がある場合、一覧から消えても実体の回収が済んだとは限りません。容量・権限・ファイル種別を調べ、異常なパスや実体欠損は隔離した復元先で確認します。削除するIDと意図を再確認したうえで、通常ファイルの回収だけが残っていれば権限のある管理者が同じ `FILEDELETE 番号 CONFIRM` を再実行できます。削除記録を重ねずに残った実体を回収します。

中断受信は公開ファイルの削除とは別です。[中断データの管理](transfer-admin.md)を使います。私信添付の取得権限が保管庫SIGOPによって広がることはありません。

受信予約の取消では、受信途中のデータを消してから取消を記録します。エラーの後に予約が残っていても、受信済みのデータが残っているとは限りません。再試行の前に対象番号、予約の状態、受信済みのバイト数を確認してください。

受信が完了しても、公開の記録が終わるまでは予約中と表示される場合があります。この段階で確定用のファイルがあると、サーバーはそちらのサイズを表示し、追記を拒否します。確定を再試行すると長さと内容を再検査します。検査に失敗した場合、転送途中のファイルが残っていても自動では切り替わりません。両方のファイルと索引を保全してください。

When an upload is cancelled, the server removes the pending data before recording the cancellation. After an error, check the ID, reservation status and received byte count before retrying. An active reservation can have zero bytes left.

管理者は他の利用者の受信予約を照会・取消できます。管理者に登録権限があっても、他の利用者の予約にデータを追記したり、本人に代わって公開を確定したりすることはできません。確定済みの予約は取消できません。 管理権限のない会員が照会・取消できるのは、現在も登録権限のある保管庫で自分が作成した受信予約に限られます。

An administrator may inspect or cancel another user's pending upload. Even with upload permission, the administrator cannot append data or finish that upload on the owner's behalf. A committed upload cannot be cancelled. Without management rights, users may inspect or cancel only their own pending uploads on boards where they still have upload permission.

管理権限を持たない登録者が自分のファイルの説明文を変更するときは、閲覧・登録の両方の権限が必要です。対象の保管庫で両方が許可されていることも確認してください。

Publishers without management rights who edit their own descriptions need both read and upload permission, including access to the target file board.

If the server staged the data before recording publication, the reservation can still be active. The server reports the staged size and refuses more writes. Retrying completion verifies the staged data again. If verification fails, preserve both files and the index. The server does not fall back to the partial file.
