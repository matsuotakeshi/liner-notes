# 端末コマンドの照合と引数の境界

基準は #361 の `d49988d64bc87eef9d49cae3fdc513eceb85568f`。
共通にしたのは文字と数値の照合で、コマンドの選択、入力中の状態、引数の区切り方は各画面が扱う。
以下のマニュアルと照合した。コマンド、認可、通信形式に変更はない。

## 入力の扱い

| 対象 | 維持する点 |
| --- | --- |
| [KTBBS](../../manual/ui-ktbbs.md) | キーだけを ASCII 大文字にする。番号の先頭にある `#` を一つだけ取り、1 から UINT32_MAX までを受け付ける。末尾に文字があれば出力先を書き換えない。 |
| [VS](../../manual/ui-vs.md) | 直接返信の親記事番号は 1 から CONTENT_ID_MAX まで。区切りと入力欄の長さは従来どおり先に確かめる。返信でだけ題名を省略でき、最後の確認は半角の Y または y 一文字。 |
| [MASH](../../manual/ui-mash.md) | コマンド名の長さだけを比較する。完全一致だけを採り、空白とタブを読み飛ばした先の引数は大小文字と末尾を維持する。 |
| [WANI-BBS](../../manual/ui-wani-bbs.md) | 大小文字を区別しない比較は完全一致に限る。郵便受けでの大文字 K の特別扱いと、ワイルドカード照合は独立している。 |
| [NET-COCK](../../manual/ui-net-cock.md) | 完全一致、従来の短縮キー、最初に一致した通常コマンドの前方一致の順に選ぶ。管理コマンドを前方一致で受け付けない。 |
| [MMM](../../manual/ui-mmm.md) | `open` の各指定と指定の組合せを別に検査する。`scanlist` は番号、ラベル、ワイルドカード、除外を項目ごとに取り出す。巡回時の権限確認や購読設定には触れない。 |
| [一行会議](../../manual/conversation.md) | `LINECONF` とその下位コマンドは大文字の完全一致と半角空白で判定する。部屋 0 の扱い、本文とカーソルの規則は引数の解析で決める。`TOPIC` の大小文字規則は別に保つ。 |

## 下書きと行編集

[エディタ](../../manual/editor.md) の下書きでコマンド名の文字数による固定位置の参照をやめ、
完全一致したコマンドの直後から引数を取得する。未対応のコマンドと、コマンドに対して誤った引数を区別する。
行番号の前の余分な空白は拒否する。挿入と置換では番号の後ろの最初の空白だけを取り除き、本文の字下げを残す。
削除には行番号以外を付けられない。行編集のキーには KTBBS と同じ ASCII 大文字化を使う。

## 確認範囲

Windows UCRT64、GCC 16.2、C11、`-Wall -Wextra -Werror` で既存の試験を実行した。
変更前後に KTBBS、VS、NET-COCK、WANI-BBS、MMM 入力と番号、WWIV、絵理香K版の入力試験を確認した。
一行会議の変更前後にはセッション、一行会議 Core、チャット Core の試験を実行した。
変更後には BIG-Model 入力、一覧とメールのページ移動も含む14 本が成功した。
エディタ変更の前後で下書きの構文と編集 Core の 2 本、最後に合計 16 本を再確認した。
7 個の C ファイルで GCC `-fanalyzer`、共通ヘッダーを含む 8 ファイルで clang-format 21.1.8 の確認を行った。
Makefile には KTBBS、VS、エディタのヘッダー依存のみを反映した。試験コードと実行手順は変えていない。

ここでの単体試験は実際の接続試験とは別に扱う。すべての入力と権限の組合せを網羅したものではない。

## 日時の表示と通信データの入口

`4414c0d0` から `9f0fd116` までの変更を、[通信文字コードの設定](../../manual/configuration.md) と
[局間通信の形式](../../manual/protocol.md) に照らして確認した。

- BIG-Model の記事日時は共通の `date_display_known` にローカル時刻への変換を任せる。
  値が 0 または OS が表現できない場合の代替表示と、通常の年月日と時分秒の書式は BIG-Model が持つ。
- 端末の文字コード名は ASCII の大小を区別せず完全一致で選ぶ。変換器を開いてから
  CP932 の場合は Windows 拡張文字を往復変換できることを確認する。
  入出力の両方を準備できてから切り替える。失敗した場合は新たに確保した変換器だけを閉じ、
  旧設定と受信途中の文字を維持する。
- `LINKAPPLY` は空欄を保持して 9 項目に分解し、識別子、位置、親、時刻、操作を確かめてから
  著者、題名、本文を復号する。親なしを表す `0` と、末尾の次を指す位置の上限
  `CONTENT_ID_MAX + 1` の扱いは維持した。失敗時は要求を初期化し、容量があれば出力を空文字列に戻す。
  署名検証や記事への反映はこの構文解析に含めない。

Windows UCRT64 の GCC 16.2 で変更前後に BIG-Model 入力、端末ポリシーと文字コード、
MMM 入力、コネクタ通信、バッチ、巡回の既存 7 本が成功した。CP932、Shift_JIS、EUC-JP は
いずれも変換試験を実行した。変更した C 3 ファイルは GCC の `-fanalyzer` と clang-format 21.1.8 の検査を通過した。
32 ビットの日時上限と変換器の確保失敗を強制する試験はこのローカル確認には含まない。

## 端末と Web の新着巡回

`fa06a5df` と `9b4f3986` を比較し、[新着巡回と確認日時](../../manual/article-search.md) の手順と照合した。

- `CHECK` の引数を、メール、保管庫、記事の順に判別する。記事の ALL は省略できる。
  HERE と SUBTREE の保存キーには開始時のボード番号と従来の範囲番号を使う。
  保管庫の指定には従来どおり空欄を許し、48 バイトを超えるパスや区切り文字を拒否する。
- 開始時のサービス番号は記事 0、メール 1、保管庫 2。セッションの稼働状態は 0 が停止、
  巡回中はサービス番号に 1 を足した値になる。ページの要求、記事の対象ボード、確認日時の保存で
  同じ変換を使う。端末と Web のどちらも開始時に不正な指定を拒否し、会員側の他の巡回種別へ渡さない。
- 認可、ウィンドウの保存、失敗後の再試行条件には変更がない。既存の応答文字列用の関数は
  互換試験で使用し、端末と Web の処理は引き続き型付きの完了情報を参照する。

Windows UCRT64 で変更前後に既存の巡回、メール移動、一覧移動の 3 本が成功した。
巡回試験にはセッション間の独立、パスの境界、保存失敗後の再試行、自動確定の待機条件を含む。
GCC 16.2 の `-fanalyzer` で C 4 ファイルを検査した。端末と Web の通し試験は Hosted CI で別に確認する。

## メール一覧とコマンド入力

`e2fa5dee` から `ab63d0e8` までの変更を [メールの操作](../../manual/mail.md)、
[コマンド一覧](../../manual/command-reference.md) と照合した。

- 検索語と日付を次ページに渡す一覧の判定を共有した。通常の一覧に戻ると、保存中の
  検索語を要求へ含めない。RTBBS の `+` は直前の条件と続き位置を使う。
  不正な日付や位置を拒否しても直前の絞り込みは残る。
- MMM 系の入力と保管庫の区切り付きフィールドは共通のバイト数・制御文字検査を使う。
  メールの検索語は端末と Web で 80 バイトまで。Web の通常一覧では従来どおり未使用の ID を
  許容するが、検索と日付指定では ID が 0 の要求だけを受け付ける。
- RTBBS は入力行を変更せず、最初の半角空白の後ろをそのまま使う。
  `R` と `K` の単独入力だけが対象番号を省略できる返信・削除操作。
  番号のない長いコマンドや空白の後ろに番号がない入力から、現在のメールを削除する確認には進まない。
  削除の確定は引き続き Y または y 一文字。添付の `DROP` は番号の後の ` CONFIRM` を照合する。
  宛先と題名を入力中の GET や SCAN は引き続き入力データとして扱う。
- GCC の解析では、引数なしの `MAIL` が補う短い文字列 `L` と `GET` を比較したときに
  `strncmp` が一致したと仮定し、区切りの添字を範囲外と報告した。実際には先頭文字が異なるため
  一致しない。共通処理はキーと入力を一文字ずつ比較し、一致した分だけポインタを進める形にした。

Windows UCRT64 で変更前後にメール移動、メール一覧応答、一覧移動、巡回、MMM 入力と番号、
エディタ、一行会議、バイト境界、転送コネクタの既存 10 本を実行した。
転送コネクタは POSIX のファイルロックを使うストレージを Windows でビルドできないため、
既存のメモリ上の試験用バックエンドで `tests/test_transfer_connector.c` と `src/transfer_line.c` を実行した。
また、既存の `tests/test_web_request.c` の `web_request_test` を単独で呼び出し、
日付の妥当性、検索語の上限、余計な引数の拒否を確認した。いずれも成功した。
変更後の GCC 16.2 の `-fanalyzer` はコマンド照合の利用先を含む C 16 ファイルで成功した。
`tests/test_session_mail.c` を含むアダプター全体と POSIX のビルドは Hosted CI で確認する。

## 端末と Web の記事検索・連続読書

`4db09747` から `741891f8` までの変更を [記事検索と新着確認](../../manual/article-search.md)、
[メール](../../manual/mail.md) と照合した。

- 記事の検索範囲は HERE、ALL、SUBTREE の完全一致で選ぶ。投稿者は 1～32 バイト、
  題名は 1～80 バイト。区切りの半角空白を一つだけ消費し、題名の中の空白や大文字小文字を保持する。
  端末の NEWS は従来どおり日付だけ、または ALL、HERE のいずれかと日付を受け付ける。
- 連続読書の ASC、DESC とその直後の区切りは共通の処理で読む。端末の記事では方向を省略できる。
  Web の記事には方向と条件が必要で、メールは方向だけを指定する。Web では続き位置があればそちらを使い、
  0 のときは昇順で 1、降順で UINT32_MAX から始める。
- Web のメール一覧は表示名を一覧種別に対応付けてから各種別の引数を検査する。
  活動報告の ALL と個別 ID は同時指定できず、userstats は続き位置を受け付けない。
  会員一覧と入会申請では ALL を受け付けない。認証状態や操作権限の判定に変更はない。

Windows UCRT64 の GCC 16.2 で変更前後に上記の 10 本と `web_request_test` が成功した。
Web 試験には SUBTREE での投稿者と題名の受け渡し、方向の余分な文字、条件なしの記事、
末尾空白付きのメール方向、会員 ID と ALL の同時指定、userstats の続き位置の拒否を含む。
変更した C 3 ファイルの `-fanalyzer` とヘッダを含む 4 ファイルの整形検査も通過した。
端末の実際の要求と結果の照合は Hosted CI のアダプター試験で確認する。

## RTBBS の管理操作と引数の境界

`766d9308` で回線切断と停止の要求をそれぞれ分離し、`a8e2ec7f` で改行を整えた。

- BOARDLABEL、BOARDSET、BOARDINFO、BOARDLOG、SIGOP、SYSOPMAIL、ANNOUNCE、DISCONNECT、
  SHUTDOWN は共通のコマンド照合で最初の半角空白の直後から引数を渡す。
  BOARDLOG は単独なら先頭から読む。空白の後に番号がなければ入力エラーとする。
- 回線番号だけの切断と NOW だけの停止は RTBBS の確認表示で止める。表示できない場合は拒否する。
  即時実行には従来の確認語を末尾まで正確に指定する必要がある。
  停止予告は 1〜86400 秒と理由を検査し、CANCEL は予告の解除を要求する。
  認可、監査記録と実行順は Activity Core が引き続き管理する。

Windows UCRT64 の GCC 16.2 で変更前、構造変更後、整形後に activity、connection、message-flow、
list-navigation、chat、notification、session の既存 Core 試験 7 本が成功した。
`session_services.c` と `activity_core.c` の `-fanalyzer` も通過した。
コマンドから要求への変換と確認語の拒否は Hosted CI の `test_session_services.c` で確認する。

## GATHER の閲覧と下書き

`e9564fd4` でページ操作と本文追加を分け、`afde9611` で対象を整形した。

- 閲覧後に編集する場合と閲覧だけの場合を名前で区別し、次ページでも同じモードを使う。
  従来の状態値、要求を受理した場合だけ応答待ちにする手順、保存失敗時の下書きは維持した。
- 閲覧中の Q と + はページ操作、編集中は本文になる。空行も 1 行に数える。
  本文の追加前に改行と終端を含む容量を確認する。収まらなければ本文にも行数にも触れない。
- 10 行目の自動送信と保存前の検査は同じ行数上限を参照する。1 行 70 文字の UTF-8 上限を
  280 バイトとし、全行に CRLF が付いても保存枠に収まることをビルド時に検査する。
  `Makefile` の関連する単体試験 2 本にも共有ヘッダの依存を加えた。試験内容に変更はない。

Windows UCRT64 で前節の 7 本を変更前、構造変更後、整形後に実行し成功した。
連続閲覧、読取専用終了、容量不足とちょうど収まる場合、10 行での投稿、キュー拒否、
保存失敗後の再送、重複応答の無視、保存時の権限再確認を含む。変更した C 3 ファイルの
GCC 16.2 `-fanalyzer`、ヘッダを含む整形検査も成功した。手引の `conversation.md` と照合し、
操作と保存形式は変えていない。

## チャット登録と通知

- `f2c9e491`、整形 `216a23c6`。入室時は登録処理が返した接続枠を使用する。
  同一接続を入室の前後で繰り返し検索せず、重複入室と会員の不一致は設定を反映する前に拒否する。
  入室で初めて登録した枠は退出時に解放し、入室前からある枠は世代を保つ。新しい接続は同じ会員の
  より新しい設定だけを引き継ぐ。履歴再生には入室時の通知先、通常配送には登録時の通知先を使う。
- `0be03690`、整形 `83d5cb47`。接続者一覧の候補判定を通知と一覧取得で共有した。
  要求者の本人確認、電報の受信可否、接続世代は従来どおり一覧取得で扱う。接続者メモの 80 バイト上限は
  入力、Core、一覧行で共有する。TALK、MEMO、CALL は引数なしと空白後の空文字を区別し、
  CALL 単独の既定値と /REPLY で参照する世代を変えない。
- `9cf3d5dc`、整形 `f35f0c3f`。RTBBS のメール・告知と同じ入力状態から、チャット外の個人宛て通知と
  呼び出しを受けられるか判断する。読み進めているだけでは拒否しない。Door と転送の除外は全イベントで
  先に行う。相手の離脱は個別トーク中も検知し、対象外の回線切断は無視する。RAW の文字列生成を分け、
  描画成功後の返信先記録、出力、プロンプトの順を維持した。

Windows UCRT64 の GCC 16.2 で変更前後と整形後に chat-core、conference-core、notification-core、
big-model-input、session-conference、activity-core の既存 6 本が成功した。
接続番号の再利用、設定の版比較、保存失敗時の公開発言、履歴とミュート、送信間隔を含む。
C 3 ファイルの `-fanalyzer` と変更したヘッダを含む整形検査も通過した。
端末の実際のチャット、接続者メモ、GATHER、管理操作の通し試験は同じ変更を含む Hosted CI で確認する。

## Web の一括操作

`b0fa969a`、整形 `2d184f74`。ログイン、保管庫の有効状態、共通フィールドを確認した後、
選択の変更、パターン照合、コピーをそれぞれ専用の処理に渡す。選択の変更はその場で完了し、
照合はワーカーに依頼する。コピーでは不正な指定、再開時に全件処理済み、処理の続行を区別する。
引数、応答、対象の保持と権限確認に変更はない。

Windows UCRT64 で変更前、構造変更後、整形後に batch-core、connector-protocol、connector-core、
preference-core、traversal-core、bounded-text、chat-core、session-core と `web_request_test` が成功した。
一括処理の既存試験には完了済みの組み合わせ 65,536 通りとコピー再開を含む。
`session_web_update.c` の GCC 16.2 `-fanalyzer` と整形検査が成功した。
`test_web_update.c` は単独でコンパイルし、実行は Session 全体をリンクする Hosted CI の
`test-adapters` で確認する。

## 管理操作の上限と Web の更新要求

- `7d14362b`、整形 `d592a6c5`。BOARDSET の 1023 バイト上限を RTBBS、MMM 系、Web で、
  FILEBOARDSET の 255 バイトと停止予告の 86400 秒を RTBBS と Web で共有する。
  空欄を許すかは各入力経路で判定する。Web のグループ番号には既存の共通検査を使う。
  対象番号と追加の番号が必須の操作に限り 1〜100 を確認し、移行の最終判断は Core に残す。
- `95084fae`。Web フォームの対象番号と追加引数を確認してから操作ごとの要求に変換する。
  掲示板のゲスト設定とメール通知はどちらも ON/OFF を受けるが、格納先と値は異なる。
  記事とメールの下書きの版番号も元の別々の項目に渡す。
- `c3fc6808`、整形 `89d3e1a7`。添付と保管庫のアップロード取消では確認フラグを必須とし、
  処理先は区別する。接続内の設定変更はログインを先に確認し、読み込みと保存は従来の要求を通す。
  一行会議と TOPIC は本文を伴う操作と位置指定を伴う操作を分ける。TOPIC に部屋番号は付けない。
  `conference.seen` の部屋番号は通信境界で 0 も受け付ける。権限と既読の更新は Core が担当する。

Windows UCRT64 で前節の 8 本と `web_request_test` を各変更前後に実行した。
上限の変更では管理操作の 7 本、mmm-input、mmm-numbers、member-fields、bounded-text、
一行会議の変更では session-conference と conference-core も前後に成功した。
変更した C 3 ファイルの GCC 16.2 `-fanalyzer`、ヘッダを含む整形検査も成功した。
Web の更新については `test_web_update.c` のコンパイルまでを確認し、アダプターの実行は Hosted CI で照合する。

## エディタからの会話とチャット内の宛先選択

- `7fa9facb`。エディタは本文入力と会話の切り替えを担当し、会話コマンドの解釈と送信は
  チャット側で行う。接続者メモはメニュー、チャット、エディタで同じ 80 バイトの検査を通す。
  入力内容の拒否とキューの拒否を区別し、取消と入力エラーの表示は各画面で維持する。
- 宛先番号は共通の十進入力処理で 1 から `ULONG_MAX` までを受け付ける。
  末尾に文字が残る場合は宛先を書き換えない。直接指定はその時点の接続世代を使い、
  返信には最後に受け取った個別トークの世代を使う。
- `acdef2bb`、整形 `4c5e8123`。チャット内で T と t は一回、/TALK は継続。
  受信設定の /TALK ON と /TALK OFF は先に受け付ける。宛先なしなら選択へ進み、
  空白の後が空なら宛先エラーとする。無効な宛先の後に個別の文面を公開発言に流さない。
  /SAY は最初の空白の後を本文として扱い、/KICK と /LANG も同じ区切りを使う。

Windows UCRT64 で変更前後にチャットの 6 本と connector-protocol、editor-interface、ktbbs-input、
vs-input、message-flow-core の計 11 本が成功した。対象の C 2 ファイルは GCC 16.2 の
`-fanalyzer` と `-O2 -Wall -Wextra -Werror`、ヘッダを含む整形検査を通過した。
エディタとチャットをまたぐ実行は Hosted CI のアダプター試験で照合する。

## 一行会議と絵理香K版・WWIV のコマンド受付

- `b643f31d`。MMM 系の一行会議で、部屋番号の解釈と引数なしの閲覧操作を分けた。
  入室後の接頭辞なしの文は従来どおり発言として扱う。未読巡回中も退室と終了を先に受け付ける。
  続きと既読確認はそれぞれ元の範囲と位置を使い、送信を拒否されても別の操作として扱わない。
- `e1fa702f`。絵理香K版の `MKILL`、`FKILL`、`BKILL` は正の番号を確認した後だけ削除確認に進む。
  メールとファイルはそれぞれの画面に移り、記事では現在の画面を保つ。確認時の引数なしの
  `Y`、取消時の対象解除、各操作の認可と実行は従来の経路を使う。
- `a9bcf07f`。絵理香K版と WWIV の両方で受け付けていた 4 コマンドを共通化した。
  `UI` と `DRAFT` は元の引数、`LOGOUT` と `TALK` は区切りを残した行を渡す。
  どの画面で受け付けるか、他のコマンドとの優先順位は各 UI が決める。
- `0a66c4bc`。WWIV の PDS でディレクトリ、ファイル、検索と基準日の指定をまとめた。
  `MORE` は現在の一覧の続きだけを使う。もう片方に位置が残っていても切り替えない。
  バッチ操作の優先、転送方式の選択と削除確認の手順は変更していない。

Windows UCRT64 で各変更の前後に関連する既存試験を実施し、最後に次の 14 本を再実行して成功した。
mmm-input、mmm-numbers、wwiv-input、erika-k-input、session-core、editor-core、chat-core、
session-conference、activity-core、conference-core、batch-core、list-navigation-core、
transfer-connector-unit、mail-navigation-core。変更した C 6 ファイルでは GCC 16.2 の
`-fanalyzer` と `-O2 -Wall -Wextra -Werror`、ヘッダを含む 8 ファイルでは整形検査に成功した。
画面を通した確認は Hosted CI の test-adapters と各 UI の接続試験で行う。

## RTBBS の会員指定、入力と読書位置

- `e8dbea35`、`305f8bae`（整形 `25f86a2f`）。会員管理でコマンド名と引数を分ける。
  区切りなしと空の引数を区別し、退会の不正な接尾辞も従来の処理に渡す。
  会員一覧の開始番号、個別指定、現在の記事を省略時に使う操作を表で区別した。
  ボードの有効性を確認する順序、番号の上限、要求を受けた側での権限確認を維持した。
- `a8fe3c56`。入力確定後はコマンドと第 1 引数の範囲ごとにエコーと同じ規則を使う。
  文字ごとに行頭から調べ直す処理を除いた。連続空白を詰めず、本文、秘密入力、
  `//` と取消、後続のコマンド固有フィールドの扱いを維持した。
- `64a4aabd`（整形 `6b7c877d`）。新規読書と継続読書で相対移動の数値と位置計算を共有する。
  符号だけなら 1 件、ゼロや末尾に余分な文字がある場合は再入力とする。
  メールはメール専用の位置を使う。自動読書の停止、終端表示、継続時の方向更新は呼出元で扱う。
- `4927d18c`。掲示板に戻るコマンドの判別を独立させた。`BOARDS` は単独、
  `NOTES` は引数任意、`BOARD` などは空白区切りがある場合だけ画面を切り替える。
  転送方式、エディタ、メニュー設定の英字変換は共通処理を使う。

Windows UCRT64 で変更の前後に既存試験を実行した。会員管理は board-member-pages、
member-fields、session-core、activity-core、preference-core、list-navigation-core、
message-flow-core、form-flow-core、bounded-text の 9 本。入力は terminal-policy、
terminal-codec、editor-interface、editor-core、session-core、chat-core、message-flow-core、
ktbbs-input、list-navigation-core、traversal-core、batch-core の 11 本。
読書は terminal-policy、terminal-codec、traversal-core、mail-navigation-core、session-core、
board-mail-pages、list-navigation-core、message-flow-core の 8 本。画面判別は入力の 11 本に
mail-navigation-core を加えた 12 本。いずれも成功した。変更した C ファイル 5 本で
GCC 16.2 の最適化ビルドと `-fanalyzer`、ヘッダを含む整形検査に成功した。
これらは接続した端末からの一連の操作を検証する試験とは区別する。

## KTBBS と WANI-BBS の読書、一覧と巡回

### 入力と表示位置

- `f17bac92`。KTBBS は本文のページ送りを優先する。残りの本文がないときだけ、
  題名を選んで Enter で本文へ移る処理と、記事の移動を使う。
  N と P は読書方向を基準にし、+ と - は番号の増減方向へ 10 件移動する。
- `a0f07136`。MMM、KTBBS、BIG-Model で最初のフィールドと引数の境界を共通化した。
  先頭の空白を読み飛ばすか、タブを区切りとするかは各構文が決める。
  BIG-Model の入力は書き換えない。KTBBS の拡張名が長すぎる場合も途中で切って実行せず、
  先頭の区切りを従来どおり空白に戻す。Makefile にはヘッダ依存だけを加えた。
- `37eb373d`。KTBBS の記事一覧、新着、保管庫で表示番号が現在の件数内にあることを
  確かめてから配列の位置に変換する。記事一覧の `#` は記事 ID の直接指定として区別する。
- `93f9dbb2`。KTBBS のメールで Enter と次ページ到着時の先頭行に同じ読書処理を使う。
  要求を出す前に位置を進め、受付失敗をページ末尾として扱わない。
  行の保存領域がページ全体を収容できることをコンパイル時に確認する。
  容量を超えた内部応答は過去の行を選択できないようにし、既存の共通表示処理がエラーを伝える。

### WANI-BBS の要求と状態

- `0984bbda`。通常一覧、ノート索引、ページ一覧、新着の四つに共通の名前を付け、
  要求を作る側と受け取る側で既存の番号 0～3 を共有した。ページ一覧だけが親の番号を使う。
- `6100b279`（整形 `9c1ffdc2`）。`read` と `open` の構文を入力層で分けた。
  `-f` と対象指定は併用不可。新着、索引、新着がなければ索引を表示する指定は
  `open` だけで一つ選べる。要求が受理されてから巡回状態を変える。購読限定、対象指定、
  索引だけの巡回は完走しても全体の基準を進めない。
- `3ac28776`。読書中は元の一覧を基準に番号の意味と続きを決める。`more` は通常検索、
  ノートのページ、索引を区別する。表紙での Enter と B、本文の相対移動、
  `=` と `*` の開始位置を分け、既読処理、Q/q と Z/z の違いは維持した。

### 確認範囲

[掲示板とメール](../../manual/ui-ktbbs.md)、[MMM](../../manual/ui-mmm.md)、
[BIG-Model](../../manual/ui-big-model.md)、[WANI-BBS](../../manual/ui-wani-bbs.md)
の操作説明と照合した。会員設定、操作キー、保存形式、権限確認は変更していない。

Windows UCRT64 で以下の既存試験を変更前後に実行した。各組に重複を含む。

- KTBBS 読書 10 本。ktbbs-input、mmm-input、mmm-numbers、session-core、terminal-policy、traversal-core、mail-navigation-core、list-navigation-core、message-flow-core、board-mail-pages。
- フィールド解析 14 本。ktbbs-input、mmm-input、mmm-numbers、big-model-input、wani-bbs-input、net-cock-input、wwiv-input、erika-k-input、terminal-policy、session-core、list-navigation-core、editor-interface、chat-core、board-wani。
- WANI-BBS 10 本。wani-bbs-input、board-wani、board-subscriptions、mmm-input、mmm-numbers、traversal-core、session-core、list-navigation-core、message-flow-core、editor-interface。
- KTBBS の行選択とメールは読書の 10 本に transfer-connector-unit、batch-core、ui-format、display-template を追加した。

各組が成功し、変更した C 7 ファイルで GCC 16.2 の最適化ビルドと `-fanalyzer`、
ヘッダを含む整形検査も通過した。既存の board-wani は 4 種類の一覧を検査する。
端末からの一連の操作は Hosted CI で別に確認する。不正な内部メール件数を直接渡す試験は
今回追加していない。

## KTBBS の記事操作と MMM 系のログイン

- `1efb6527` では記事に対する回答、検索の続き、記事行と本文ページ、読書中のキーを
  `session_ktbbs_reader.c` にまとめた。題名だけの先読みと通常の一覧を区別し、
  検索結果の種類が違う場合も、別の画面に渡さず処理を終える。
  runtime と test-adapters のソース一覧、手引の参照元 2 箇所、表示台帳の 3 行を更新した。
- `050e1b70` では KTBBS の名前付きコマンドから拡張操作とページ停止設定を分離した。
  引数なしのログインでは MMM 系と KTBBS で同じ ID 質問に進む。
  ID 付きログインと登録は従来の認証処理へ渡し、入会時の自動採番と管理権限の確認を維持した。

Windows UCRT64 で次の既存試験を各変更の前後に実行し、全件成功した。

- 記事操作 14 本。ktbbs-input、mmm-input、mmm-numbers、session-core、terminal-policy、traversal-core、mail-navigation-core、list-navigation-core、message-flow-core、board-mail-pages、transfer-connector-unit、batch-core、ui-format、display-template。
- コマンドと認証 11 本。authentication-core、form-flow-core、member-fields、ktbbs-input、mmm-input、mmm-numbers、preference-core、terminal-policy、session-core、message-flow-core、board-member-pages。

変更した実装の GCC 16.2 最適化ビルド、`-fanalyzer`、整形、表示台帳の照合が成功した。
KTBBS の分割前後でオブジェクトの外部シンボルを比較し、追加は内部連携用の
`ktbbs_continue_index` と `ktbbs_reader_answer` だけだった。
端末を接続した統合試験は Hosted CI で確認する。

## BIG-Model の新着とサービス別入力、絵理香K版の番号選択

- `f11adf3b` では BIG-Model の日付指定と通常の巡回で、戻り先や対象ボードの初期化を
  共通化した。通常は期間取得の要求が受理された後に設定し、日付指定では個人探索表を使わない。
  一覧の続きと本文中の操作を分け、新着の番号指定では表示中の行にある記事だけを選ぶ。
- `cf02d172` では BIG-Model のメール、ファイル、設定に入力解析済みの
  `BigModelCommand` を渡す。メールの R は引数で受信箱と本文を区別し、保管庫の R は再開。
  短縮キーで受け付けた操作が失敗しても、名前付きコマンドとして再実行しない。
- `50f7e0f5` では絵理香K版でログイン後の主メニュー番号を引数なしのときだけ認識する
  条件をまとめた。フォーラム内の 3 はメールを開かず、電報画面の 9 は切断しない。
  GUIDE は主画面に戻った後に表示抑制を解除する。共通拡張の前にナビゲーションを処理する。

Windows UCRT64 で各変更前後の既存試験がすべて成功した。

- BIG-Model 読書 12 本。big-model-input、mmm-input、mmm-numbers、board-subscriptions、session-core、traversal-core、list-navigation-core、message-flow-core、terminal-policy、ui-format、display-template、chat-core。
- BIG-Model サービス 13 本。big-model-input、mmm-input、mmm-numbers、mail-navigation-core、board-mail-pages、transfer-connector-unit、batch-core、preference-core、terminal-policy、session-core、list-navigation-core、message-flow-core、member-fields。
- 絵理香K版 13 本。erika-k-input、mmm-input、mmm-numbers、chat-core、activity-core、terminal-policy、session-core、message-flow-core、mail-navigation-core、transfer-connector-unit、preference-core、list-navigation-core、member-fields。

両実装の GCC 16.2 最適化ビルド、`-fanalyzer`、整形と表示台帳を確認した。
手引と既存の端末試験を照合し、実接続の確認は Hosted CI に分けた。

## WWIV の設定・記事読書・メール・PDS

- `35f6ea5e` では、保存済みメニュー設定の下位 2 ビットを `wwiv_core.h` で定義した。
  X で表示量を切り替えるときは ANSI の値を、ANSI の変更時は表示量を維持する。
  Board 側の範囲検査と読み戻しも同じ定義を使い、応答の成功後に設定を反映する。
- `6924f342` では `session_wwiv_reader.c` に、記事検索、読書、巡回とその結果処理を集めた。
  S の質問と ST の即時一覧を分け、Enter は記事の続き、題名一覧の続きの順で扱う。
  巡回先と権限を得た掲示板の区別、本文の最終ページを経て出力待ちを解消した後の既読要求、
  ボード単位と全体巡回での失敗時の戻り先を維持した。表示台帳の参照元 7 行と手引の参照元を更新した。
- `6be00bb9` では会員検索、呼び出し、接続履歴を主画面から分けた。
  メールの入口と再一覧で受信箱と送信済みの選択を共有し、受信メールの削除と送信取消で
  それぞれの確認に使う ID を選ぶ。確定要求の発行は従来の確認入力を経由する。
- `ddb796bb` では PDS の MORE を、直近の一覧種別に対応する続きだけに送る。
  ファイル一覧の要求が受理されたときと、移動先の結果が返ったときのページ初期化を共通化した。
  新着基準日の応答には元の結果ビューを渡す。

Windows UCRT64 で各変更の前後に次の既存試験を実行し、各組とも全件成功した。

- 設定 12 本。wwiv-input、mmm-input、mmm-numbers、traversal-core、preference-core、terminal-policy、session-core、chat-core、activity-core、list-navigation-core、mail-navigation-core、message-flow-core。
- 読書 17 本。設定の 12 本に ui-format、display-template、editor-interface、transfer-connector-unit、board-mail-pages を加えた。
- 会員操作とメール 17 本。設定の 12 本に board-mail-pages、transfer-connector-unit、member-fields、batch-core、form-flow-core を加えた。
- PDS 11 本。wwiv-input、mmm-input、mmm-numbers、session-core、terminal-policy、list-navigation-core、transfer-connector-unit、batch-core、traversal-core、ui-format、display-template。

GCC 16.2 の最適化ビルド、`-fanalyzer`、整形、表示台帳の照合も成功した。
読書分離前後で部分リンクしたオブジェクトの外部シンボルは 86 から 91 に増え、
差分は読書連携用の関数 5 個の追加だけだった。
上記の transfer-connector-unit は既存の転送試験を `transfer_line.c` とリンクした単体実行。
別途試した Makefile の `test-transfer-connector` と同じ構成は、変更前後とも
`storage_sqlite.c` の POSIX ファイルロック等を UCRT64 でビルドできなかった。
SQLite を含む構成、test-adapters、実接続は Hosted CI で確認する。

## 行エディタのコマンドと範囲

`447a89eb` で、許可するキーの列挙と解析後の操作選択を一つの分岐にまとめた。
行番号の選択、引数を取らない N・U・A、行範囲を取る S・L・E・I・D・Q を区別する。
範囲の終端には検索だけが空白を許し、その後の検索語は元の入力を参照する。
空文書の L、最終行の次への挿入、現在行の補正、検索範囲を指定しない場合の扱いは従来通り。
`session_editor.c` の確認・入力モード・編集処理と `docs/manual/editor.md` の操作は変更しない。

Windows UCRT64 で変更前後の既存 12 本
（editor-interface、editor-core、mmm-input、mmm-numbers、wwiv-input、erika-k-input、terminal-policy、message-flow-core、mail-navigation-core、session-core、form-flow-core、member-fields）が成功した。
editor-interface は省略範囲、検索語の大文字小文字と先頭空白、行末と挿入位置、
空文書、不正な行番号・範囲を含む。GCC 16.2 の最適化ビルド、`-fanalyzer` と整形検査も通過した。

## UI 選択・入力エコーと標準画面（2026-12-30）

比較元は `fec67df1`。起動時の設定値、登録順、コマンド、端末の出力仕様に変更はない。

- `91230d96` では、起動時の既定 UI と許可一覧、接続中の選択、数字だけの
  識別子の完全一致に同じ登録名検索を使う。未登録名には登録数を返す。
  空項目、重複、未登録名を含む許可一覧は受理せず、既定 UI が許可対象に
  含まれることも確認してから設定全体を差し替える。数字だけの登録名は
  メニューの表示番号より優先し、番号に読み替えて許可判定をやり直すことはない。
- `636a3887` では、事前判定で切替可能と確定したときだけ、選択先の添字を
  引き渡す。接続方式、許可範囲、会員・入力状態、同じ UI かどうかの確認順を
  保つ。切替時に名前を再検索せず、旧画面の状態取得、切替先の領域確保、
  退出、入場、メール通知の順に処理する。領域確保に失敗した場合は退出しない。
- `4c185636` では、RTBBS の通常入力と会話・編集時のスラッシュコマンドで、
  受信済みのバイト範囲から動詞と第 1 引数の大文字化を判定する処理を共有した。
  引数も対象になる動詞の一覧は別に保つ。区切りは半角空白で、2 個目以降は
  対象外。秘密入力、本文、`//` の扱いは従来どおり。
- `63f12e61` では表示条件の開始と分岐・終了を独立させた。非表示の枝でも
  変数の型、入れ子の上限、重複する ELSE を検査する。`da09252e` では ANSI の
  固定制御列ごとに属性と桁位置への作用を定義した。表示可否と端末能力を
  確認してから作用を適用する。CLEAR は桁位置を戻し、ERASE_LINE は保つ。
  色指定と終了時のリセットは従来どおり。`dcb4a5b4` は表の整形のみ。
- `a4aa295d` は RTBBS の標準画面選択で、単独指定 67 項目と両端を含む
  17 範囲を分けた。重複を除いた画面数を表す値ではない。共通画面の優先順、
  局別ディレクトリ指定時の動作、画面定義ファイルは変更していない。

Windows UCRT64、GCC 16.2、C11 で対象ごとに変更前後の既存試験を実行した。
最終状態で再実行したのは `test-session-ui-lifecycle` と下記 18 本で、全て成功した。
ライフサイクル試験の実行ファイルは build 配下に置き、標準リソースを
Makefile と同じ位置から解決するため、リポジトリ直下でプログラム名
（`argv[0]`）を `./test-session-ui-lifecycle` にして起動した。
build 配下のパスで直接起動すると、変更前から標準リソースを参照できず
登録上限の試験で失敗する。カタログ試験での不正バナーの診断は既存の拒否例。

`test-session-core`、`test-terminal-policy`、`test-preference-core`、
`test-connector-core`、`test-display-template`、`test-display-catalog`、
`test-authentication-core`、`test-message-flow-core`、`test-form-flow-core`、
`test-member-fields`、`test-list-navigation-core`、`test-activity-core`、
`test-editor-interface`、`test-editor-core`、`test-terminal-codec`、
`test-notification-core`、`test-chat-core`、`test-ui-format`。

試験コードは変更していない。変更した C 4 本で警告をエラーにした
`-O2` コンパイル、GCC `-fanalyzer`、clang-format の照合も成功した。

## 表示リソースの行とメッセージの読込み（2026-12-30）

- `3bcf9108` では言語・配色・メニューパネル・メッセージの 4 箇所で
  行の先頭と長さの取得、次の行への移動を共通化した。CR・LF・CRLF と
  改行のない最終行を扱い、空行やコメントの解釈は各書式に任せる。
- `a38b7fcc` では `messages.txt` と RTBBS の `errors.txt` の行を解析する
  処理をファイルの読み取りから分けた。最初の等号で区切り、ID の照合、
  標準読込み時の一部エラーの除外、重複の検出、テンプレートの検査と格納の順を
  維持した。異常時の行番号と差し替え失敗時の既存カタログの保持も変更していない。
- `da7d1972` は条件式の折り返しのみ。Windows UCRT64・GCC 16.2 で各変更の前後と整形後に
  表示テンプレート、カタログ、UI 書式、端末入力規則、端末文字コードの
  既存 5 試験、`-O2` コンパイル、`-fanalyzer` が成功した。

## RTBBS のコマンド引数と画面ごとの入力（2026-12-30）

比較元は `76c9af23`。[会員登録](../../manual/accounts.md) と
[個人設定](../../manual/personal-settings.md) の操作を維持した。

- `a6168a59` で UI と LANG に `command_exact_argument` を使用した。
  単独入力は引数なし、コマンド直後に半角空白がある場合は空の文字列も含めて
  その後ろ全体を扱う。切替前の表示言語と対話状態を先に取得する順序は同じ。
- `e85f5427` でログイン・登録開始とログアウトをアカウントコマンドの識別から
  分離した。LOGIN は区切りが必要。REGISTER 単独は自動採番時、または
  メニュー有効で登録停止中の案内を出す場合に受け付ける。従来の ID 付き登録も
  ID の検査を維持する。待ち時間、詳細フォームと秘密入力への移行は変更しない。
- `cbaf8937` で LOGOUT と QUIT に先立つ設定保存の要求を共有した。保存を
  試みたときは要求がキューに入らなかった場合も一度処理を止める。再開は
  保存成功時だけ。ログアウトと通信の切断は従来どおり別々に処理する。
- `e7fa3617` で残りの表示と中断を分けた。連続読書とページ停止解除では
  残りを出力してからページを消去する。HELP を閉じるときは巡回状態を保つ。
- `3bcb6f4c` で入力処理中の画面とメニューの近道を分けた。UI 選択に続き、
  チャット、ページ停止、GATHER、読書、パスワード・編集・申請の順に扱う。
  読書を抜けて通常入力へ渡す行は再利用し、項目入力中は LANG と GAME の
  近道で入力を奪わない。認可は引き続き Core で行う。

Windows UCRT64 の GCC 16.2、C11 で変更前後に次の既存 15 試験が成功した。

`test-session-policy-core`、`test-terminal-policy`、`test-session-core`、
`test-authentication-core`、`test-form-flow-core`、`test-member-fields`、
`test-message-flow-core`、`test-list-navigation-core`、`test-preference-core`、
`test-display-template`、`test-display-catalog`、`test-connector-core`、
`test-mail-navigation-core`、`test-ui-format`、`test-terminal-codec`。

対象 C 3 本の最適化ビルドと静的解析、ヘッダを含む整形検査、表示台帳を
照合した。上記は個別機能の試験で、実際のメニュー操作と登録の一連の試験は
Hosted CI の `test-adapters` と実 BBS の試験を別途参照する。テスト変更なし。

## WANI-BBS・絵理香K版・MMM/MASH の読書操作と応答（2026-12-30）

`e4caa987` から、入力時の対象選択と非同期の結果処理を次の単位で整理した。

- WANI-BBS（`7d6183d0`、`59cc83c6`）では、改題・撤回の先頭番号を
  MMM の数値処理で読む。先頭ゼロを含む 11 桁の上限と、番号が成立しない
  ときに引数を消費しない規則を保つ。撤回は引き続き `confirm` が必要。
  一覧では単一番号、索引範囲、再表示の順で判断する。表紙のページ一覧や
  本文からのメール返信は、一覧の操作より先に受け付ける。
- 絵理香K版（`c5e06afd`）では、アペンド一覧・本文・既読応答の対象を
  自動進行と結果処理で共用する。中断後の応答は失敗も含めて消費し、
  表示前に本文の可視状態、ボード、ルートと本文の有無を確認する。
  巡回索引の失敗による次の探索と、ボード一覧の失敗による停止は区別する。
- MMM/MASH（`96fe4d65`、`c850413f`）では、索引と本文で異なる投稿先、
  再表示、未読の開始位置を各画面で決める。索引からは新規投稿、
  本文からは MMM がルート、MASH が表示中の記事への返信となる。
  絞り込みで空のページは続きがあれば先に読む。返信の番号は表示対象の
  行数で数え、検索終了時には別ノートへ進めない。BIG-Model と KTBBS の
  専用表示への引き渡しは従来どおり優先する。

Windows UCRT64、GCC 16.2、C11 で変更前後に次の既存 13 試験を実行した。

`test-wani-bbs-input`、
`test-erika-k-input`、
`test-mmm-input`、
`test-mmm-numbers`、
`test-board-wani`、
`test-board-subscriptions`、
`test-traversal-core`、
`test-list-navigation-core`、
`test-mail-navigation-core`、
`test-editor-interface`、
`test-bounded-text`、
`test-session-core`、
`test-session-policy-core`。

対象 4 本の最適化ビルド、GCC 静的解析、整形検査と表示台帳を確認した。
MMM の変更前後には `test-session-ui-lifecycle` も通過した。
既存テストは変更していない。これらは入力・Core・状態の寿命の確認で、
端末からの一連の操作は対象コミットの Hosted CI で別に確認する。

## 4 UI の本文入力と編集待ち、絵理香K版の質問（2026-12-30）

`bcd7cf5c` を基準に、`705b1b58` で KTBBS、NET-COCK、WWIV、絵理香K版の
本文入力と編集コマンドのプロンプトを `mmm_editor_prompt` にまとめた。
この関数はそれ以外の入力を扱わず、既存の共有入力に委ねる。各 UI の
テンプレートは従来のままで、表示台帳では 2 行の直接参照元だけが変わる。

- KTBBS の題名確認、NET-COCK の題名入力と編集確定の確認は各 UI が先に扱う。
  WWIV は読書結果の処理待ちを優先し、題名は共有入力で扱う。
- 絵理香K版（`425add48`）はログインと入会 ID を区別し、入力中の行を優先する。
  電報・チャット・読書・パスワード変更・削除確認の質問を画面 ID に対応させた。
  設定復元中は表示を抑え、自動読書中も明示的な質問は表示する。
  フォーラム選択には従来どおり親ボード番号を渡す。

Windows UCRT64、GCC 16.2、C11 で変更前後に以下の既存試験を実行した。

`test-ui-format`、
`test-display-template`、
`test-display-catalog`、
`test-preference-core`、
`test-terminal-policy`、
`test-session-core`、
`test-session-policy-core`、
`test-mmm-input`、
`test-erika-k-input`、
`test-net-cock-input`、
`test-ktbbs-input`、
`test-wwiv-input`、
`test-editor-interface`、
`test-session-ui-lifecycle`。

表示台帳の初回照合で参照元の差を検出し、既存の生成処理で更新後に再照合した。
対象 C 5 本の最適化ビルドと静的解析、ヘッダを含む整形検査に合格した。
テストコードは変更していない。端末上の操作確認は Hosted CI の
`test-adapters` と実 BBS の試験で区別して確認する。

## RTBBS と MMM 系の言語設定、プロフィール操作（2026-12-30）

`1f405b2a` からの変更。設定の操作と各 UI の表示を次のように分担する。

- `a6132292` で言語一覧、保存要求、言語選択の解釈を
  `session_display_language_command` にまとめた。引数の省略と空文字列は区別する。
  メニューが有効なときだけ全大文字または全小文字の LIST と SAVE を特別扱いする。
  RESET を新しい操作として解釈しない。
- 一覧・保存は未ログインや即時の要求失敗も含め、呼び出し側から
  選択結果を重ねて表示しない。保存の成否は従来の処理で通知する。
  RTBBS 固有の互換応答とプロンプト、MMM 系の表示資源を維持した。
- `d1f7669c` でプロフィール照会、検索条件、フィールドの更新を端末設定から分けた。
  検索語の上限は終端を除いた保存欄の 80 バイト。項目の可視性や更新権限の
  確認は引き続きワーカーが担う。整形は `f1025299`。

Windows UCRT64、GCC 16.2、C11 で次の既存試験を変更前後に実行した。

`test-session-policy-core`、
`test-terminal-policy`、
`test-session-core`、
`test-authentication-core`、
`test-form-flow-core`、
`test-member-fields`、
`test-message-flow-core`、
`test-list-navigation-core`、
`test-preference-core`、
`test-display-template`、
`test-display-catalog`、
`test-connector-core`、
`test-mail-navigation-core`、
`test-ui-format`、
`test-terminal-codec`、
`test-mmm-input`、
`test-mmm-numbers`、
`test-session-ui-lifecycle`。

C 4 本の最適化ビルドと静的解析、ヘッダを含む整形と表示台帳の照合が成功した。
既存の設定引数、言語復元、保存時の要求・接続状態の検査を利用し、
試験コードの追加や変更はしていない。端末経由の確認は Hosted CI で行う。

## WANI-BBS の購読と記事操作、仮想ディレクトリ移動（2026-12-30）

- `bebce223` ではマルチノーツの購読・解除を読書終了の判定より先に処理する。
  大文字 S は本文表示中には従来どおり一時ファイルへ保存する。
  記事変更、投稿、検索は読書コマンドが受理しなかった場合に限って調べる。
- `63c745b5` では仮想ディレクトリ移動が成立しない場合、ノーツ画面で引数が
  あれば現在の親の下からボードを探す。保管庫内の cd は保管庫側で扱う。
  system、pool、board の一文字の別名は主画面だけで使える。ゲームの g は独立して扱う。

Windows UCRT64 で変更前後に既存の以下の 13 対象を実行し、すべて成功した。

- `test-wani-bbs-input`
- `test-erika-k-input`
- `test-mmm-input`
- `test-mmm-numbers`
- `test-board-wani`
- `test-board-subscriptions`
- `test-traversal-core`
- `test-list-navigation-core`
- `test-mail-navigation-core`
- `test-editor-interface`
- `test-bounded-text`
- `test-session-core`
- `test-session-policy-core`

変更前後の対象 2 ファイルで GCC の C11 最適化コンパイルと静的解析が成功した。
clang-format による追加差分はなかった。入力・購読・巡回などの単体試験と分岐順の
照合を実施した。実際の端末からの連続操作はこのローカル検証には含まない。

## VS の読書と移動、RTBBS の記事番号と管理操作（2026-12-30）

- `22c1a0d6` は VS の R に続く番号と開始位置の入力で昇順読書を共有する。
  空行での降順開始と開始位置入力中の Q は後者だけの操作。読書中の Q は
  巡回、関連読書、通常読書の順に帰着先を判定し、巡回中の T と B は巡回履歴を使う。
- `fd82185a` は全体巡回の判定後に B・NF・F・M の入口を選ぶ。NF は日付と
  新着条件の設定が成功した場合にパスを、F は選択ファイルを初期化する。
- `2a65f312` は MOVE・MOVEBRANCH・AUTHOR の第 2 番号と確認語の検査、
  通常削除・一括削除の確認画面の出力条件をそれぞれ共有する。
  引数区切りのない構造操作は次の処理へ渡す。空引数は構文エラーとする。
  一括削除には従来どおり ` CASCADE CONFIRM` が必要で、案内表示だけでは送信しない。
- `f829f686` は WITHDRAW・RETITLE・READGLOBAL・INFO の対象番号と後続引数を検査する。
  番号なしの INFO と末尾に空白がある INFO を区別し、改題の空白を保持する。
- `533fccfb` は監査の ACTOR と ACTORID の相互排他を維持し、ARTICLE と独立して解析する。

Windows UCRT64 で各変更の前後に既存の次の対象を実行し、成功を確認した。

- VS 関連 13 件　`test-vs-input`、`test-erika-k-input`、`test-mmm-input`、`test-mmm-numbers`、`test-board-vs`、`test-board-subscriptions`、`test-traversal-core`、`test-list-navigation-core`、`test-mail-navigation-core`、`test-editor-interface`、`test-bounded-text`、`test-session-core`、`test-session-policy-core`
- RTBBS 関連 13 件　`test-article-core`、`test-board-management`、`test-board-topology-core`、`test-board-deletions`、`test-catalog-core`、`test-catalog-policy-core`、`test-catalog-group-core`、`test-bounded-text`、`test-mmm-numbers`、`test-traversal-core`、`test-list-navigation-core`、`test-session-core`、`test-session-policy-core`
- 管理操作の前後に `test-terminal-policy` も成功。対象 4 ファイルの GCC C11 最適化
  コンパイルと静的解析が成功。clang-format で差分が出た構造操作の表は別コミットとし、
  整形後に RTBBS 関連 13 件と端末ポリシーを再確認した。

これらは入力や Core の単体試験を含む。端末とワーカーを通す操作、
`test-adapters` に含まれる拡張コマンド試験、監査フィルターの実接続は Hosted CI で確認する。

## RTBBS の通知とサービス入力、接続中の配色設定（2026-12-30）

- `b0a5ee54` は個別トークの相手が離れたかを描画前と出力後に別々に評価する。
  送信先の世代取得は受信行の描画成功後のまま。再生中と一回限りの送信では
  入力案内を再表示しない。通常の入力案内を復帰させてから通知中フラグを解除する。
- `7aeb6be8` はメールの GET と SCAN を削除確認より先に解釈する。
  作成中はこれらをショートカットとして扱わない。
- `6894a0fe` はメールと保管庫に共通する 0・EXIT の画面復帰をまとめた。
  この操作は各サービスに引き渡す。メールの入力中と削除確認中は画面を戻さない。
- `8ee710f8` は接続限りの ANSI 抑止と会員の配色保存・解除を分けた。
  コネクタ・入力状態・メニューの検査を先に行い、保存時はログイン確認と
  ワーカー受付失敗時の案内を維持する。保存形式と既定の配色は変更しない。

変更前後に Windows UCRT64 で対象 4 ファイルの GCC C11 最適化ビルドと
静的解析、既存の次の 13 対象を実行して成功した。clang-format による差分なし。

- `test-chat-core`
- `test-notification-core`
- `test-connection-core`
- `test-mail-core`
- `test-mail-navigation-core`
- `test-board-mail-pages`
- `test-bounded-text`
- `test-session-core`
- `test-session-policy-core`
- `test-terminal-policy`
- `test-preference-core`
- `test-display-template`
- `test-session-ui-lifecycle`

変更前に UI 寿命試験を build 配下のファイル名で直接実行した際は、標準リソースが
見つからず登録上限の検査で停止した。上記の既知の配置条件に合わせ、変更前後とも
リポジトリ直下で Makefile と同じプログラム名で実行した。試験コードは変更していない。
実際の接続での個別トーク切断、配色の保存と復元、メールと保管庫の入力順は
Hosted CI の対象とし、上記の単体試験とは区別する。

## WWIV の PDS 転送受付と BIG-Model の会話入力（2026-12-30）

- `08cbd54a` では WWIV の D・U・X・RESUME を PDS の一覧操作と分けた。
  D の番号省略時の質問、U のフィールド検査、RESUME が受理されない場合の
  コマンドエラーを保持する。一括転送の一覧を開く X には転送ヘルパーを要求せず、
  実際に方式を選択する時点や転送を要求する時点で確認する。
- `dbe5c778` は BIG-Model の会話入力を通常のキー解析より先に処理する。
  入力途中の質問、UI 選択、ログイン、HELP の優先順を維持する。
  チャット本文は先頭の空白を保持し、接続者表示の画面条件を変更しない。
  一行会議での 0 は共通の復帰処理へ渡す。

Windows UCRT64 で変更前後に次の既存 14 対象、GCC C11 最適化ビルドと静的解析、
`tests/display_menu_inventory.py --check` が成功した。clang-format による追加差分なし。

- `test-wwiv-input`
- `test-big-model-input`
- `test-mmm-input`
- `test-mmm-numbers`
- `test-transfer-connector-unit`
- `test-batch-core`
- `test-vault-query-core`
- `test-terminal-policy`
- `test-session-core`
- `test-session-policy-core`
- `test-list-navigation-core`
- `test-traversal-core`
- `test-chat-core`
- `test-bounded-text`

転送コネクタの単体試験にはテスト用のバックエンドを使用した。実際のファイル転送や
複数接続での会話はこのローカル試験の対象に含まれない。

## 申請情報・読書・一括転送の入力処理（2026-12-30）

比較元 `f315428b`。RTBBS で画面遷移や送信と、入力の解釈を分けた。

- `41307ccc` の更新要求の組み立てはセッションを参照しない。
  APPLICATIONSET は入力されたキーと大文字・小文字を保ち、既知の項目だけを
  プロフィール更新へ渡す。MEMBERPROFILE は項目名だけを大文字に変換する。
  キーと値の上限、項目不明と構文エラーの区別、照会時の表示経路を維持した。
- `e0d37874` では P と L の読書位置変更を独立させた。先頭で戻れない場合も
  読書を終了しない。自動読書の中断時に残りの表示を破棄し、空行と STOP は
  通常の中止案内を出さずにプロンプトへ戻る。その他のコマンドの引き渡しも保つ。
- `b1eb41c7` ではバッチメニューの 1 文字選択と追加入力を分けた。
  空行や複数文字は再選択になる。クリアの確認と送信方式の選択を省略しない。

Windows UCRT64 で変更前後に以下の既存 13 本と UI 寿命試験、表示台帳が成功した。
3 ファイルは GCC C11 最適化ビルド、静的解析と書式を確認した。書式差分はない。
`test-adapters` で呼ばれる session_extended、session_menu、session_classic の
入力試験は Hosted CI で確認する。単体試験の成功に実ファイル転送は含めない。

- `test-member-fields`
- `test-form-flow-core`
- `test-board-member-pages`
- `test-terminal-policy`
- `test-message-flow-core`
- `test-preference-core`
- `test-session-core`
- `test-session-policy-core`
- `test-bounded-text`
- `test-traversal-core`
- `test-batch-core`
- `test-vault-query-core`
- `test-list-navigation-core`

## WANI-BBS の親階層と NET-COCK の読書キー（2026-12-30）

基準 `3e98ff09`、整形 `cb22d9f8`。

- `457616fa` で WANI-BBS の親階層を決める処理を仮想ディレクトリ指定から分離。
  子ボード一覧の親履歴、読書からの一覧復帰、メール・管理からの設定復帰を維持した。
  ボード一覧では表示中の行番号を先に調べ、名前は現在の親の下で探す。
  pool とパス指定で保管庫に入るときの画面切り替えを共通化した。
- `2748ba2e` で NET-COCK の読書画面でコマンド名だけを見る操作をまとめた。
  GROUP の引数確認を先に行う。V は本文要求の前に連続読書を有効にする。
  Enter と R は現在の設定を保ち、一覧、投稿、親記事と履歴、削除・購読の優先順も保つ。

Windows UCRT64 で変更前後と整形後に以下の既存 14 本、表示台帳、
対象 C の GCC C11 最適化ビルドと静的解析、書式を確認。端末での連続操作は
Hosted CI で確認する。

- `test-wani-bbs-input`
- `test-net-cock-input`
- `test-mmm-input`
- `test-mmm-numbers`
- `test-board-wani`
- `test-board-subscriptions`
- `test-traversal-core`
- `test-list-navigation-core`
- `test-mail-navigation-core`
- `test-bounded-text`
- `test-session-core`
- `test-session-policy-core`
- `test-article-core`
- `test-vault-query-core`

## WANI-BBS の一時ファイル、VS の直接入力、RTBBS の定期処理（2026-12-30）

`36c20dce` を基準に、次の三つの処理を整理した。

- `b958a418` では WANI-BBS のエディタで一時ファイルを扱う S、K、F、R、Y を
  分離した。取り消し確認と HELP の優先順を維持し、対象外の入力は従来の
  キー変換を経て共通エディタに渡す。小文字の扱いは変えない。
- `b067cbf8` では VS の直接入力を一度だけ解析する。行頭の空白とタブは
  `vs_direct` が読み飛ばす。ジャンプは主画面と掲示板以外でも受け付ける。
  直接投稿と区切り記号を含む不正な連続入力の判定は主画面と掲示板に限る。
- `fb81157c` では RTBBS の自動読書、本文受信の期限、遅延通知を分けた。
  CHECK 完了時は早期に戻る。通常は読書、現在時刻の更新、受信期限の処理、
  一斉告知、メール通知、待機解除の順を保つ。一斉告知の書き込みに失敗した
  場合に備えて、メール通知前に接続状態を改めて確認する。

Windows UCRT64 で変更前後に既存 19 本と表示台帳を確認。対象 C は GCC 16.2.0 の
C11 最適化ビルドと静的解析、clang-format の書式検査に通った。今回の整形差分は
ない。端末を通した操作は Hosted CI で確認する。

- `test-ui-format`
- `test-display-template`
- `test-display-catalog`
- `test-terminal-policy`
- `test-terminal-codec`
- `test-bounded-text`
- `test-session-core`
- `test-session-policy-core`
- `test-preference-core`
- `test-notification-core`
- `test-message-flow-core`
- `test-editor-interface`
- `test-wani-bbs-input`
- `test-vs-input`
- `test-editor-core`
- `test-traversal-core`
- `test-board-vs`
- `test-board-wani`
- `test-session-ui-lifecycle`

## 保管庫の引数、会員設定と接続中のページ停止（2026-12-30）

`67284caa` を基準に、二つの入力経路を整理した。

- `ca842016` は保管庫の履歴・件数の指定、パス、通常ファイル番号と後続の
  引数を別々に扱う。履歴・件数では省略と ALL は対象番号 0、続きの位置は
  数値と十進の文字列で渡す。FILEBOARDINFO の空文字と階層移動の空文字は区別する。
  通常のファイル番号上限を拡張設定やメタデータの引数に適用しない。
- `b06eddf5` は会員の PREFS 照会・保存・読み込みを、接続中の PAGER の操作から
  分離。共通の大文字小文字を区別する照合を使い、サイズ指定の数値を固定位置で
  切り出す処理をなくした。PAGER SIZE の直後に区切りがない場合は未処理、
  区切りの後の寸法が空の場合はサイズエラーという違いを保つ。

Windows UCRT64 で変更前後に以下の既存 10 本、表示台帳、対象 C の GCC 16.2.0
最適化ビルド・静的解析、clang-format の書式検査を実施した。整形差分はない。
ローカルでは関連 Core と入力規則を検証した。端末からの一連の操作は別途
Hosted CI のアダプター試験と接続試験で確認する。

- `test-terminal-policy`
- `test-preference-core`
- `test-session-core`
- `test-session-policy-core`
- `test-list-navigation-core`
- `test-vault-query-core`
- `test-vault-management-core`
- `test-vault-bridge`
- `test-download-core`
- `test-bounded-text`

## RTBBS のプロフィール対話と直接コマンド（2026-12-30）

基準 `94c41737`、構造変更 `a7a82cf9`、整形 `74414e44`。

- プロフィールの対象指定、続行、項目選択、値入力を既存の入力状態から直接呼ぶ。
  対象の空欄、項目選択の 0、続行時の 0 と N、共通の /CANCEL の意味を維持する。
  検索を開始する前に巡回状態を設定し、会員指定と本人の変更は従来の要求に渡す。
- 引数なしの入会・ログインと投稿・返信の入口を分離した。入会時の自動採番と
  登録停止の扱い、返信元未選択時のエラー、未ログイン時の投稿可否の問い合わせを
  維持する。これらの入口と検索は最後にプロンプトを出し、SEEN NEXT は従来の
  コマンド実行側に表示を任せる。

Windows UCRT64 で変更前後と整形後に以下の既存 12 本、表示台帳、対象 C の
GCC 16.2.0 最適化ビルドと静的解析、clang-format の書式を確認した。
ローカルの関連試験と、Hosted CI で行う端末アダプターの操作試験を区別する。

- `test-authentication-core`
- `test-article-core`
- `test-catalog-core`
- `test-form-flow-core`
- `test-session-core`
- `test-session-policy-core`
- `test-terminal-policy`
- `test-member-fields`
- `test-bounded-text`
- `test-preference-core`
- `test-board-member-pages`
- `test-list-navigation-core`

## セッションの要求受付と UI 選択の復元（2026-12-30）

基準は `5e560e26`。公開 API、テスト、要求と応答の型は変えていない。

- `c2bf9816` では認証必須の局でログイン前に受け付ける照合・入会と、
  試行間隔の制限を受ける操作の関係を明示した。受付後、通常要求には
  セッションの本人情報、保管庫とボードの許可情報、応答形式を反映する。
  転送要求にボードの許可情報は追加しない。キュー投入に成功した後でだけ
  処理待ち状態と試行時刻を更新する。
- `aa341991` では保存済み UI の記録と復元を切り出した。接続の照合、
  失効処理、Core の完了判定、本人情報や通知、個人設定の処理順を維持した。
  現在の UI に結果を届けた後、成功時にだけ保存済みの選択を反映する。
  明示的な選択がある場合は、ログインしても自動で切り替えない。

Windows UCRT64 で変更前後に以下の既存 8 本を実行。接続番号の再利用、
認証要求の抑制、本人情報の失効、UI の切り替えと解放を確認した。
GCC 16.2.0 で対象 C の最適化ビルドと静的解析を実施し、clang-format の
書式差分がないことを確認した。SSH の実接続を含む統合試験とは区別する。

- `test-session-core`
- `test-session-policy-core`
- `test-notification-core`
- `test-authentication-core`
- `test-connector-core`
- `test-connection-core`
- `test-bounded-text`
- `test-session-ui-lifecycle`

## 言語・配色・文字コードの保存応答（2026-12-30）

基準 `216a55b5`、構造変更 `061eef1e`。

- `session_ui.c` で設定ごとの返信を分離した。複数の結果フラグが同時に立つ場合は文字コード、配色、言語の順で最初の一つを選び、入力プロンプトは一度だけ出す。
- 文字コードの保存失敗時に限り、RAW・コネクタにも局所化した保管エラーと改行を返す。配色解除の成功時は表示経路の選択前に既定配色を初期化する。言語の画面表示は成功と失敗の明示結果に限り、その他は従来の応答を使う。
- 失効した応答を除外する順番、設定の永続化、UI の復元、各アダプターへの通常結果の配送は変更していない。

Windows UCRT64 で変更前後に既存の次の 13 本、表示台帳、対象 C の GCC 16.2.0 C11 最適化ビルドと静的解析を確認した。
UI 寿命試験では接続世代の不一致、複数フラグ時の文字コードエラー優先とプロンプト回数を確認した。clang-format 21.1.8 の差分はなかった。

- `test-ui-format`
- `test-display-template`
- `test-display-catalog`
- `test-terminal-policy`
- `test-terminal-codec`
- `test-bounded-text`
- `test-session-core`
- `test-session-policy-core`
- `test-preference-core`
- `test-notification-core`
- `test-message-flow-core`
- `test-editor-interface`
- `test-session-ui-lifecycle`

## 登録枠の検査と共通画面の読込範囲（2026-12-30）

基準 `de6bb7be`、構造変更 `d4051b52`、整形 `4afc7794`。

- 登録された UI の数を、局設定の読み込みとセッションの初期化で共通の条件により検査する。登録枠へのアクセスや許可ビットのシフトより先に 1 ～ 16 枠であることを確認する。
- アダプターごとに必須の処理と、局設定の既定 UI・許可リスト・名前の重複に関する条件を分けた。許可リストに入っていない登録枠の検査も維持する。単キー入力と個人用ファイルの処理は引き続き任意。
- 自動検出する標準画面では、共通領域を直接読み込む条件を UI 別の条件から分離した。管理結果は共通領域と WANI-BBS に対応する。UI 固有のファイルが欠けた場合の補完条件、明示指定されたディレクトリの扱い、UI 登録順は変更しない。

Windows UCRT64 で変更前後と整形後に以下の既存 11 本が成功した。対象 C は GCC 16.2.0 の C11 最適化ビルド・静的解析と clang-format 21.1.8 の書式検査を通過した。各段階で表示台帳も照合した。無効な表示定義への警告は拒否試験の期待結果。

- `test-display-catalog`
- `test-display-template`
- `test-ui-format`
- `test-connector-core`
- `test-terminal-codec`
- `test-terminal-policy`
- `test-form-flow-core`
- `test-authentication-core`
- `test-connection-core`
- `test-activity-core`
- `test-session-ui-lifecycle`

## 端末メニューの配置と UI 選択の境界（2026-12-30）

- `701d9c7a` で `session_ui.c` のメニュー表示処理を `session_menu_layout.c` に移した。
  アダプターの登録、選択候補の許可判定、切替先の確定、操作結果の配送は従来の場所で行う。
  新しいファイルは掲示板やチャットの内部ヘッダーに依存しない。
- `9f80cd56` で通常の一覧とグループ表示が使うキー幅・説明幅の測定を共通化した。
  端末幅の上限、両形式で異なる余白と列の決め方、空のグループや狭い画面での折り返しは維持した。
- `931e781f` で `session_io.h` にパネル定義の書き換え、文字列の寿命、出力失敗時の扱いを明記した。
  MMM 系では既存の選択肢の後ろへ項目を足せる。KTBBS と BIG-Model も同じパネル解析を使う。
  解析失敗時は一部だけ埋まった行を表示しない。

Windows UCRT64 GCC の C11 で、分離前、分離後、幅測定の共通化後、宣言の整理後に
`test-session-ui-lifecycle` とセッション境界 66 項目が成功した。前者は日英の
40・60・80・100・120 桁の一覧、20・80 桁のグループ、改行とパネル解析、UI 切替を含む。
初回は試験用実行ファイルの隣に標準リソースがなく UI 選択行の検査で停止したため、
変更前に `resources/default` を隣接配置し、以後は同じ条件で比較した。
GCC の静的解析、clang-format の検査、全 UI の表示台帳照合も成功した。
実端末への接続や他 OS の動作はこの単体試験に含まない。
