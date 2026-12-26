# ファイル保管庫と一括選択

MMM風UIの保管庫・メール画面でも `protocol 方式名` で方式を選べます。`protocol` で現在の方式を確認します。再開にはZMODEMを選びます。XMODEM系とTEXTは単体転送です。これらの方式で保管庫に登録するときは `put 名前|バイト数|説明`、メール添付では `upload 名前|バイト数|説明` の形式を使います。

## 保管庫を開く

保管庫のボードが一覧に出ていても、ファイル登録には登録権限が必要です。
配下のボードを管理する SIGOP でも、メニュー専用のボードには登録できません。

A visible vault board still requires upload privileges for registration.
Even a delegated SIGOP cannot upload to a menu-only board.

標準のRTBBSのファイル一覧では、番号・サイズ・ファイル名の次の行に
ASCII／BINARYの区分、取得回数、説明が並びます。MMM・MASH・WWIVの標準一覧は
番号・サイズ・ファイル名を一行にまとめます。

The default RTBBS listing places the file type, download count and description
below each file. The standard MMM, MASH and WWIV lists show the number, size
and filename on one line.

保管庫で一階層上に戻るには、WANI-BBSでは `cd ..`、VSでは `.` を入力します。
たとえば `Tools/Docs` からは `Tools` に戻ります。移動要求を受け付けられない場合、現在位置は変わりません。

In the vault, enter `cd ..` in WANI-BBS or `.` in VS to move up one level.
If the request is busy, the current directory stays the same.

日付を指定して新着ファイルを探すときは、次のように入力します。

- KTBBSでは保管庫で `N 24/02/29` または `N 2024-02-29`。年を2桁で指定すると、70～99は1900年代、00～69は2000年代として扱います。
- WANI-BBSでは保管庫で `down 2024-02-29` または `summary 2024-02-29`。日付はハイフンで区切ります。
- VSでは主画面で `NF 2024-02-29` または `NF 2024/02/29`。有効な日付を入力すると、保管庫の現在位置をルートに戻します。

For new files by date, use `N 24/02/29` in the KTBBS vault or `down 2024-02-29`
in the WANI-BBS vault. Both keep the current directory. In VS, `NF 2024-02-29`
from the main screen resets the directory to the root.

F / `VAULT` で専用メニューへ入ります。`FILEBOARDS` は利用可能なファイルボード、`FILEBOARD パス` は現在位置の選択（ルートは `-`）、DIRは直下の子一覧です。番号はその一覧内の位置です。一覧が変わったら、移動先の番号を再確認してください。DIR表示中は番号で子へ、`CD 子パス`、`CD ..` / 0で親へ戻ります。ルートの0はBBS主画面へ戻ります。移動先を閲覧できない場合は元の現在位置を維持します。

新しい一覧を受け取ると、前の一覧にしかなかった番号は使えなくなります。一覧の更新だけで現在位置は変わりません。

A new directory listing replaces all previous numbers without changing the current path.

DIR の表示名が未設定のときは、パスの最後の名前を使います。同じ文字列で始まる別の親の子や、さらに下の階層は混ざりません。

DIR uses the last part of the path when there is no display name. It omits grandchildren and boards under other parents with similar names.

DIR は直下の項目が8件に達したときも、読み込んだ区切りの最後まで表示するため、最大15件が並びます。

DIR keeps the whole last group of results even when it reaches eight direct children partway through the group. A page can therefore show up to 15 items.

`FILEBOARDS` は表示順の数値が小さい順に並び、同じ値なら登録順です。
ページをめくる間にボードの追加や並び順の変更があった場合は、先頭から一覧を開き直してください。
閲覧・登録できるかどうかは、各ページの表示時に確認します。
続きの番号は、その一覧でだけ使ってください。ボードの表示順とファイル番号は別々に管理されます。

一覧の読み込みに失敗した場合は、前の画面に残った番号を使わず、同じ検索や一覧表示をもう一度行ってください。

If a listing fails, repeat the search or reopen the list before choosing a number from it.
保管庫ではボードのパスの大文字と小文字を区別します。`Docs` と `docs` は別のボードです。
複製先や登録先は一覧に表示されたパスと同じ表記で指定してください。
表示名や表示順を変えても、複製先を指定するパスや親子関係は変わりません。

たとえばファイル番号4を `Docs/Old` に複製する場合は `FILECOPY 4 Docs/Old` と入力します。本文表示の `FILETYPE 4` は先頭から読み始めます。続きは `+` で表示できます。
UTF-8として読めない部分や表示できない制御文字は `?` で表示します。続きの位置は元のファイルのバイト数で数えます。

To copy file 4 to the board named `Docs/Old`, enter `FILECOPY 4 Docs/Old`. Use `FILETYPE 4` to read text from the beginning and `+` to continue.
The preview replaces malformed UTF-8 and unsupported controls with `?`. Continuation offsets count bytes in the original file.
SIGOPの担当範囲はパスの区切りで決まります。例えば `A/B` の担当者は `A/B/C` も担当しますが、
`A/BB` はその範囲に含まれません。ボードを設定した保管庫では、複製先に既存のボードを指定します。
管理者もメニュー専用ボードには複製やアップロードができません。配下の登録可能なボードを選んでください。
担当範囲にある未登録のボード名を指定しても、親ボードへの登録や複製には切り替わりません。
ボードを後から設定すると、以前の分類名が一覧にないファイルや受信予約にも現在の管理権限が適用されます。
担当のSIGOPが自分の受信予約を再開できても、その分類名で新たに登録するにはボードの作成が必要です。
事前確認では登録先を確保しません。予約前にボードの設定が変わって登録を拒否された場合は、一覧を開き直して登録先を確認してください。

保管庫のファイル番号には欠番があるため、最大の番号から登録件数は分かりません。

索引にないファイルでも、保管庫の命名規則に沿う同じ番号の「.bin」と「.part」が残っていれば、複製時の容量確認には両方のサイズが含まれます。

When copying a file, the vault counts both the .bin and .part files for the same number if their names match the vault format, even when the index has no entry for that number.
索引を整理して別ファイルに複製しても、ファイル番号は振り直されません。

保管庫の初期化を繰り返しても、既存の索引は上書きされません。破損した索引の修復には使えません。復旧作業の前に保管庫への書き込みを止め、索引とファイルを一緒に退避してください。

Initializing the vault again leaves the existing index intact. It cannot repair a damaged index. Stop writes and back up the index and files together before recovery.

`FILEBOARDS` lists lower order numbers first and breaks ties by registration order.
If a board is added or reordered while you are paging, reopen the list from the start.
The server checks read and upload permissions for each page.
Use each continuation only with the list that returned it. Board positions and file IDs are independent.
Vault board paths are case-sensitive. For example, `Docs` and `docs` are separate boards.
Changing a display name or the order of the list leaves the destination path and parent board unchanged.
Use the exact path shown in the list when copying or uploading a file.
A SIGOP for `A/B` also manages `A/B/C`. The similarly named `A/BB` is outside that delegation.
When vault boards are configured, select an existing destination board for a copy.
Even managers cannot copy or upload files to a menu-only board. Choose a writable board under it.
If the requested board does not exist, the vault does not redirect the upload or copy to its parent, even within your delegated area.
When you enable boards, current management rights apply to older files and reservations even if their categories are missing from the list.
A SIGOP may still resume their own upload within their area. New uploads to that path require an existing board.
A preliminary check does not reserve the destination. If the board settings change and the server denies your upload, refresh the list and check the destination.

File IDs may have gaps. The highest ID does not indicate the file count.
Compacting the vault index into a separate file preserves the original IDs.

Lは一覧、Iは案内、Uは登録、D番号は取得、Bはバッチ、Sは検索、Nは日付新着です。現在位置を維持して操作します。親ボードの閲覧権限・共通パスワードも適用され、`FILEUNLOCK パス` で非表示入力します。パスワード解除は接続中だけで、変更・ログアウトで無効です。

管理者がパスワードを変更した場合は、接続中でも新しいパスワードで解錠し直してください。入力を間違えても以前の解錠状態が復活することはありません。

If the password changes during your session, unlock the file board again with the new password. A failed attempt does not restore the old grant.

## 一覧・検索・選択後の操作

NET-COCKとVSではファイルの詳細を表示すると、その番号が操作対象になります。詳細を見るだけで一括転送の対象に追加されることはありません。

In NET-COCK and VS, viewing file details selects that file for further actions. Viewing the details alone does not add the file to a batch.

選択済みのファイルをXMODEMで取得するキーは、保管庫画面のNET-COCKでは `X`、
VSでは `XD` です。別のファイルを指定するときは `X 7`、`XD 7` のように
番号を付けます。番号を省略したときだけ選択中のファイルを使用します。
`0` や範囲外の番号を指定しても選択済みファイルの転送は始まりません。

To download the selected file with XMODEM, use `X` in NET-COCK or `XD` in VS.
Use `X 7` or `XD 7` for file 7. Only an omitted number uses the current selection.
Zero or an out-of-range number will not start a transfer of the selected file.

一覧には属性、取得回数、説明を表示します。`FILE 番号` は詳細、番号だけなら操作画面です。詳細照会だけではファイルの転送は始まりません。TはASCII属性の本文表示、S/C/X/Y/G/Z/Mは転送方式、Bはバッチ追加、Eは説明編集、Kは削除、0は戻る操作です。

`FILESEARCH 語句` は閲覧可能な全ボード、`FILESEARCH パス|語句` は指定ボードと子孫を検索します。保管庫メニューの `S 語句` は現在ボードと子孫が対象です。`FILESIN パス` は配下一覧、`FILENEWS パス|YYYY-MM-DD` は配下の新着です。閲覧権限は各ファイルに適用します。RTBBS風UIでは検索結果から `FILE 番号` で詳細を確認しても、`+` で元の検索結果の続きを表示できます。`FILETYPE 番号 [バイト位置]` の続きは `+` です。

テキストの途中から読むときは、サーバーが案内した続きの位置を使ってください。位置は元ファイルの先頭から数えたバイト数です。端末の表示文字数や、文字コード変換後の長さとは異なる場合があります。

To resume a text preview, use the byte offset returned by the server. It counts bytes in the original file, so the number of characters displayed on screen may differ.

一覧に載っていても、保管庫の実ファイルが失われたり、登録されたサイズと一致しなかったりすると、詳細の確認や読み出しに失敗します。繰り返し失敗する場合は、ファイル番号を添えて管理者にお知らせください。

`*.LZH`、`file?.txt` のワイルドカードは英字大小を無視し、名前と拡張子を別々に比較します。`*.*` は拡張子なしにも一致し、`?` はDOS式の末尾空白にも一致します。通常の語句検索とは区別してください。

一覧・検索・新着・詳細は、その操作時点の閲覧権限とパスワード解除状態で判定します。非公開や閲覧権限のないファイルは一覧から除外し、番号を指定しても詳細を表示しません。新着確認では対象期間外の行を省くため、表示が空でも続きが残ることがあります。続きの表示を確認してから巡回を完了してください。

保管庫の検索では、該当するファイルがない区間を読み終えても、後の番号に一致するファイルが残っている場合があります。たとえばRTBBS風UIで続きが案内された場合は、結果が空でも `+` で次の区間を確認できます。

## 登録・取得

登録時に指定するのはファイル全体のバイト数です。再開する場合も残りのバイト数には変更しません。

受信済みの部分を再送した場合は、内容の一致と権限を確認してから、新しく届いた部分だけを追記します。受信済みの部分だけを再送しても再開位置は戻りません。

When an upload overlaps previously received data, the vault checks the overlap and authorization before appending any new bytes. Resending an earlier block does not move the resume position backwards.
受信途中のファイルが予約した容量を超えている場合、BBSはそこからの追記を受け付けません。
登録を確定するには全体の長さと内容の両方が一致している必要があります。

Use the total file size in bytes, even when resuming a transfer.
The BBS refuses further writes if the partial file already exceeds its reservation.
Both size and content must match before publication.

受信データの登録進捗が100%と表示されても、登録結果の通知までお待ちください。転送終了時に残った通信データを処理してから、通常の入力に戻ります。

Wait for the registration result even if progress reaches 100%. The BBS discards trailing transfer bytes before it resumes normal input.

KTBBSのファイル画面では `X`（XMODEM）、`Y`（YMODEM）、`Z`（ZMODEM）、
`M`（MLINK）で方式を選び、取得は `D`、登録は `U` に進みます。
NET-COCKの取得キーは `X`、`Y`、`Z` です。どちらの画面でも `X` は通常のXMODEMです。

On the KTBBS file screen, select `X` (XMODEM), `Y` (YMODEM), `Z` (ZMODEM) or
`M` (MLINK), then use `D` to download or `U` to upload.
NET-COCK offers `X`, `Y` and `Z` for downloads. Both screens use ordinary XMODEM for `X`.

RTBBSのコマンドでは `PROTOCOL` で現在の方式を確認し、たとえば `PROTOCOL YMODEM` で変更します。一括転送に使える方式は `ZMODEM`、`YMODEM`、`YMODEM-G`、`MLINK` です。`XMODEM`、`TEXT`、`XMODEM-SUM`、`XMODEM-1K` は単体用です。結果表示の `M-LINK` はコマンドでは `MLINK` と入力してください。実際に転送できるかは局の設定と接続方法によります。

一括取得の開始案内が出たら、端末側は受信にします。保管庫への一括登録やメールへの一括添付は端末側から送信します。
転送開始の案内だけでは完了を確認できません。転送後の結果も確認してください。
RTBBSやMMMでYMODEMを選んだ場合、一括転送でも開始案内には送受信の方向が表示されません。直前に選んだ操作に合わせて端末を設定してください。
MMMで一括転送時に単体用の方式だと案内された場合は、一括対応の方式に変更してから操作し直してください。保管庫への中断した登録を再開するにはZMODEMを選びます。

For a batch download, start receiving on your terminal. For a batch upload to the vault or a batch of mail attachments, start sending.
Check the result after the transfer. The start prompt only indicates readiness.
For YMODEM batches in RTBBS and MMM, the start prompt omits the direction. Choose send or receive on your terminal according to the command you just entered.
If MMM reports that your protocol only handles one file, select a batch protocol and retry. Select ZMODEM to resume an interrupted vault upload.

ファイルの取得時は画面によって `X` の意味が異なります。RTBBSのファイル選択後は `S` がXMODEM-SUM、`C` がXMODEM、`X` がXMODEM-1Kです。VSの `XD` とWWIVの転送方式選択での `X` はXMODEMです。`Y` はYMODEM、`G` はYMODEM-G、`Z` はZMODEMです。VSでは方式の後に取得なら `D`、登録なら `U` を付けます。

U / UBは方式→説明→必要なら名前・サイズを尋ねます。`UPLOAD パス|説明` / `UPLOADBATCH パス|説明` と `DOWNLOAD 番号` はPROTOCOL選択方式です。XMODEM・TEXTの単体登録は `パス|名前|バイト数|説明`。TEXTのサイズ0はCtrl-Zまで受信します。

`ZUPLOAD [説明]` の直接指定はルート登録です。別ボードなら `ZUPLOADIN パス|説明`。`ZDOWNLOAD 番号 [保存名]`、`ZUPLOADBATCH ボード|説明` はZMODEM固定です。**保管庫メニューのUは現在ボード、直接ZUPLOADはルート**という差に注意してください。

転送終了後もBBSが登録を続ける場合があります。100%は書き込み量で、公開成功は最後の登録完了表示で確認します。方式・上限・中断再開は[転送](transfers.md)にまとめています。

登録の確定が中断し、公開用の番号付きファイルがすでにある場合、その番号への追記はできません。確定時はその内容を再検査します。検査に失敗した場合は同じ番号の作業ファイルを代わりに公開せず、ファイルを残します。

If a numbered file already exists after an interrupted upload, the server refuses further writes and verifies that file again at finalization. If verification fails, the server keeps both files and does not publish the partial file in its place.

保管庫がアップロードの予約を受け付けると、まだ届いていない分も容量に含めます。例えば10 MiBの予約で4 MiBを受信済みなら、受信した4 MiBに残りの6 MiBを加えて計算します。回線を切ったりBBSを再起動したりしても、保管庫の予約が残っている間はこの容量を使います。

A vault upload reservation counts toward the storage limit even before all bytes arrive. For a 10 MiB reservation with 4 MiB received, the vault counts the 4 MiB on disk plus 6 MiB still expected. An active reservation continues to count after a disconnect or restart.

## 取得完了の再確認

取得履歴の記録後に保管庫の履歴整理でエラーが起きると、取得回数にはすでに反映されている場合があります。同じ取得チケットで `FILEDONE` を再送しても回数は増えません。権限と内容を再確認し、有効なチケットでは整理をやり直します。本体再起動後は、対応する履歴が残り、本人と内容を確認できた場合だけ完了を再確認できます。転送を最初からやり直すと別の取得になります。

履歴の保存件数を制限した場合は、ボードごとに新しい取得から残します。古い履歴が一覧から消えても、ファイルごとの累計取得回数には含まれます。

## 一括ダウンロード

`BATCH ADD 番号`、`REMOVE 番号`、`LIST`、`CLEAR`、`SEND` を使用します。`BATCH MATCH *.LZH` は**現在ボード内だけ**で選択を置き換えます。配下検索とは範囲が異なります。最大16ファイル・合計16GiBで、XMODEMとTEXTの一括送信はできません。

NET-COCKの `BATCH` とWWIVのPDSの `X` では、`Y` で接続を維持し、`O` で全件の取得成功後に切断します。失敗や中断の後に切断を希望するときは、再試行時にもう一度 `O` を選びます。パーソナルファイルの転送結果は、保管庫の一括取得の完了判定には使いません。

In NET-COCK’s `BATCH` and WWIV’s PDS `X` menu, choose `Y` to stay connected or `O` to disconnect after all downloads succeed. Select `O` again when retrying an interrupted or failed transfer. Personal file transfers do not count towards completion of a vault batch.

バッチ画面はDで方式を選んで送信、Lで一覧、Cで確認してクリア、Mで担当先へコピーします。同名ファイルはIDを前置して区別します。

DONEは完了確認済み、PENDINGは未完了です。SENDはPENDINGだけを再送し、成功分の取得回数を重複計上しません。失敗前に完了したファイルの履歴は残ります。もう一度取得する場合はREMOVE→ADDなどで選び直します。選択状態は接続中だけで、バッチコピーの完了状態とは別管理です。同じコピー先で再開するとコピー済みを除外し、コピー先を変更するとその選択のコピー完了状態をリセットします。コピー成功だけではダウンロードのDONEにはなりません。

全ファイルの取得確認が揃っても、転送自体が失敗した場合は自動切断しません。

An unsuccessful transfer does not trigger automatic disconnect even if all files have receipts.

一括取得を再試行すると、未取得分は選択した順に送られます。別の保管庫へのコピーを終えたファイルも、未取得なら対象に残ります。

Retries keep pending downloads in selection order, including files already copied to another board.

MATCH でボードを指定すると、子ボードのファイルは選択件数や合計サイズに含まれません。上限を超えた場合は途中までの検索結果を新しい選択として採用しません。

When MATCH targets a board, files in child boards do not count towards the selection or its byte limit. If a limit is exceeded, a partial result does not replace your selection.

RTBBSの `BATCH MATCH` は選択件数とIDを表示します。ファイルごとの取得とコピーの状況は `BATCH LIST` で確認できます。

- 選択からファイルを外しても、残りのファイルの順序と進捗は変わりません。
- MATCH で選択を置き換えると、コピー先は維持されますが、取得とコピーの完了記録はリセットされます。

In RTBBS, BATCH MATCH shows the count and IDs. Use BATCH LIST to check each file’s download and copy progress.

- Removing a file preserves the order and progress of the remaining files.
- Replacing the selection with MATCH keeps the copy destination but clears download and copy progress.
- In the same session, retrying a copy to the same destination skips files already copied. Changing the destination resets copy progress only. Copying a file does not mark it as downloaded or change which files SEND will retry.

## 登録後の管理

ファイル登録者が説明を変更する場合も、現在の閲覧・登録権限を確認します。
保管庫のボードパスワードが変更された場合は、改めてそのボードを解錠してください。

Editing your file description requires current read and upload permissions.
Unlock the vault board again if its password has changed.

管理取り込みには索引の空きが1件必要です。新しいアップロードは予約と完了・取消のために
2件分を使います。予約を取り消しても、その番号は次のファイルに再利用されません。

An administrative import needs one free index record. A new upload needs two,
one for the reservation and one for completion or cancellation. A cancelled
reservation does not release its file number for reuse.

受信中の予約は保管庫全体で24件、登録者ごとに2件までです。
同じ登録者の予約は、別のボードで開始した分も合計します。
再起動しても予約は残り、完了または取消で枠が空きます。

The vault allows up to 24 active reservations in total and two per uploader
across boards. Reservations survive restarts. Completing or cancelling an
upload releases its slot.

`FILEDESC 番号 説明`、`FILEDELETE 番号 CONFIRM` は登録者本人（閲覧・登録権限が必要）または管理権限を持つ担当者が使います。削除は物理回収を伴い、復元できません。

説明を変更する際は、元と同じ内容を指定しても権限の確認を行います。変更がなければ説明の更新履歴は増えません。登録者本人でも、ファイル名や登録者の変更には管理権限が必要です。

`FILESTATS [番号|ALL] [位置]` は完了確認済みの取得回数です。旧記録・失敗・スキップ・確認のない転送を成功と数えません。登録方式はFILEのPROTOCOLで確認でき、以前に記録されていないものはUNKNOWN、管理コピーはCOPYです。管理者・SIGOPの名称変更・登録者変更・公開状態・コピーは[保管庫管理](file-admin.md)を参照してください。

登録方式を確認するにはファイルの閲覧権限が必要です。管理権限だけでは内容や登録方式を読み出せません。

Reading a file or checking its registration protocol requires read access, even for a vault manager.

管理コピーでは、ファイルを登録した後に登録方式と必要なASCII属性を記録します。
保存エラーのほか、登録後の記録中に操作権限を失った場合も、コピー先にファイルが残ることがあります。再実行する前にコピー先の一覧を確認し、
新しい番号があれば登録方式と属性も確認してください。再実行すると別の番号で複製されることがあります。

A managed copy registers the file before recording the COPY label and any ASCII flag.
After a storage error or loss of authorization during the copy, check the destination listing
and the new file's protocol and attributes
before retrying. A retry may create another copy under a different number.

管理コピーと復元では、元ファイルのサイズが合っていても、内容が登録時のSHA-256と一致しないと保存エラーになります。
転送用の `FILEMETA`・`FILESTATUS`・`FILEFINISH` の成功応答では、SHA-256を先頭のゼロを含む小文字の16進数64桁で表します。
`vaultctl upload-start`、`FILESTART`、`FILESTARTIN`、`FILEDONE` に渡すときも64桁を保ってください。大文字や `0x` は使えません。ファイル番号は1から始まります。サイズと開始位置には0も指定できます。
管理者は元のファイル番号とバックアップを確認してください。アップロード確定時に申告値と内容が異なる場合は入力エラーです。
送信元のファイルを確認し、必要に応じて予約を取り消してから登録し直してください。

受信途中のファイルが予約サイズを超えると、受信状況の照会や追記では保存エラーになり、登録の確定では入力エラーになります。そのまま公開されることはありません。

If a partial upload exceeds its reserved size, status checks and further writes report a storage error. Finalization reports invalid data and leaves the file unpublished.

A managed copy or restore reports a storage error if the contents differ from the recorded
SHA-256 even when the size matches. Check the original file number and backup.
Successful `FILEMETA`, `FILESTATUS` and `FILEFINISH` responses use 64 lowercase hexadecimal digits for SHA-256, including leading zeros.
Keep all 64 digits for `vaultctl upload-start`, `FILESTART`, `FILESTARTIN` and `FILEDONE`. Uppercase letters and a `0x` prefix are invalid. File numbers start at 1. Sizes and offsets may be zero.
An upload that fails the checksum check at completion reports invalid input. Check the source
file and cancel the reservation before starting over if needed.
