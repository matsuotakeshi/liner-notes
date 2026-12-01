# NET-COCK Ver.3.60 Quintetの参照資料

調査日は2026年11月27日。稼働局への接続は行わず、公開された操作説明を調査した。Liner Notesには各資料から確認した操作を独立実装する。原作と互換実装のソース、表示文、素材は取り込まない。

| 確認区分 | 資料と項目 | Liner Notesの対応先 |
|---|---|---|
| 原作確認済み | [T.C.M.networkの操作ガイド](https://tcm.jp/member/guide.html)。ゲスト向け5分類、ログイン時の前回／今回日時、会員レベル、持ち時間の表示。番号と局独自の値は運営例。 | Session / Member / Activity |
| 原作確認済み | [ボードの読み書き](https://tcm.jp/kusanone/tcm02.html)。BREAD、BWRITE、グループA〜O、BSET、RALL、RNALL、PMOVEとバッチ完了時の切断。RNALL Yは明示的なメール削除を伴う。 | Article / Traversal / Vault / Batch |
| 原作確認済み | [リード・サブコマンド](https://tcm.jp/kusanone/tcm05.html)。ヘッダー先行、分単位の時刻、Rで本文、N/B/T/Eで移動、Pは選択中、Fは最後に読んだ記事、U/Iは10階層。X/Y/Sはプログラム用。 | Article Coreの平面一覧、可視性と既読判定。 |
| 原作確認済み | [書き込み](https://tcm.jp/kusanone/tcm06.html)。題名・本文、単独の点、Y/Enterで確定、Cで確認、T/Eで編集、Nで破棄、Qで保持。 | Editor / Draft / Mail |
| 原作確認済み | [メール](https://tcm.jp/kusanone/tcm03.html)。MREAD、MWRITE、MCHECK、MBSET。4宛先と管理者例外は歴史的な仕様。 | 配達・閲覧認可をMail Coreに委譲する。 |
| 原作確認済み | [チャット](https://tcm.jp/kusanone/tcm04.html)と[電報](https://tcm.jp/kusanone/tcm08.html)。CHAT、LLIST、電報・受信設定、回線表示。 | Chat Coreの接続ID・世代・受信設定。 |
| 原作確認済み | [コマンドライン](https://tcm.jp/kusanone/tcm09.html)。B/BW、BA/BS、RA/RN、O等。Mは設定とメールの両方に掲載される。 | 完全名を優先し、重複する短縮の順序を固定する。 |
| 互換実装で確認 | [null-net-cock](https://github.com/GOROman/null-net-cock/tree/ba5d14ed5a29c78927ea58a416f08a2cdba89d29) の `src/session.c`、`cmd_board.c`、`cmd_chat.c`、`cmd_member.c`、`cmd_sys.c`、`docs/usage.md`、`tests`。メニュー9分類、完全名と優先順、読書、投稿、バッチ、ドットコマンドを確認。MIT表示も確認。 | 原作文書に曖昧な箇所の参考。MODEのMを先に解決する。 |
| 互換実装で確認 | [KTC-BBS](https://www.wdic.org/w/TECH/KTC-BBS)と[MPNBBS](https://www.wdic.org/w/TECH/MPNBBS)の資料。KTC-BBSの秒表示、MPNBBSの選択式ヘッダーは派生実装固有の参考。 | 原作仕様の根拠には含めない。 |
| 独自拡張 | 共通一行会議、TOPIC、ZMODEM、下書き、Door、UI選択、既存ACL。 | Liner Notes共通Core |
| 未確認 | 原作マニュアル全巻、回線ごとの表示設定、旧会員番号体系、原作の全権限レベルと全テンプレート。 | 互換を表明しない。 |

原典の局で公開された時刻は分まで。ローカルの表示上のID桁数では内部IDを制限しない。旧式のスラッシュ連結による自動巡回は転送・削除の順序保証が必要なので別検証とする。

## 2026年12月1日の表示再調査

対象は NET-COCK Ver.3.60 Quintet と null-net-cock の同一参照コミット `ba5d14ed5a29c78927ea58a416f08a2cdba89d29`。後者のソースは MIT、著作権表示は GOROman（2026年）。参照は表示順、構成、入力状態に限り、コード、定義ファイル、メッセージ、素材は採用していない。

| 画面 | 確認した箇所 | 表示上の根拠と限界 |
|---|---|---|
| ログイン | null-net-cock `src/session.c` のログイン経路、`docs/usage.md`「ログイン」「テンプレート」 | 接続情報と入力案内を分ける構成を参考にした。Liner Notesの時刻・会員レベルを表示する。利用時間やネットワーク会員番号の表現は局や実装に依存する。 |
| 主メニュー・各番号メニュー | null-net-cock `src/session.c` の `menu_groups`、`group_items`、`show_menu`、`command_loop` | 使用可能な分類を縦に並べる。下位行は番号・コマンド・説明の順で、0で戻る。管理者版の歴史的な9分類を参照し、Liner Notesで既に実装していた権限別割当を採用する。 |
| ボード一覧・グループ | [T.C.M.「ボードの読み書き」](https://tcm.jp/kusanone/tcm02.html) の BREAD と BWRITE、null-net-cock `src/cmd_board.c` | グループの文字とボード番号による選択、グループ内への移動を確認した。Liner Notesの番号・文字・安定IDを併記する書式は独自。 |
| ヘッダー・題名一覧・読書 | null-net-cock `src/cmd_board.c` の `show_header` と読書ループ、`docs/usage.md`「ボードの読み書き」 | 本文の前に記事識別、日時・題名・投稿者、必要な場合は返信元を表示する。固定幅IDや当時の集計値の代わりに、取得済みの安定IDとサイズを使う。 |
| 投稿確認 | [T.C.M.「ライト・サブコマンド」](https://tcm.jp/kusanone/tcm06.html)、null-net-cock `docs/usage.md` のエディタ節 | 本文入力後に単独の点で確認に進む。選択肢を1行ずつ表示する配置は独自。 |
| メール | [T.C.M.「メールのリード・ライト」](https://tcm.jp/kusanone/tcm03.html)、null-net-cock `docs/usage.md` のメール節 | メールの番号メニューを維持し、受信箱で読書操作を案内する。画面はLiner NotesのMail Coreで取得できる項目に従う。 |
| PDS・BATCH | T.C.M.「ボードの読み書き」の BATCH、null-net-cock `docs/usage.md` のプログラムボード節 | ファイルの選択・取得と、その後のバッチ操作を分離する。現行の転送方式と正常終了時切断を明示する。 |
| チャット・回線 | [T.C.M.「チャット関係のコマンド」](https://tcm.jp/kusanone/tcm04.html)、null-net-cock `src/cmd_chat.c` | チャット操作と回線番号付きの一覧への導線を分ける。回線表示は現行の公開項目を使う。 |
| コマンド方式・EXCOM | null-net-cock `src/session.c` の `command_loop` と `docs/usage.md`「コマンド方式」、T.C.M.「ボードの読み書き」の EXCOM | 番号を使わないコマンド案内と、それとは独立した拡張コマンド一覧を用意する。省略の優先順はLiner Notesの既存仕様に従う。 |

再調査時点で、T.C.M.の旧操作ガイド、読書・コマンドラインの解説ページは404で、電報の旧ページも再取得できなかった。2026年11月27日の確認記録と互換実装を補助資料とした。現役局の公開ページは参照したが、局には接続していない。原作の罫線、色、細かな余白は確定できず、改修の実出力では独自のASCII罫線とUTF-8折り返しを採用した。
