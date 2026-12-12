# 外部表示リソースの設計

この文書は開発ブランチの外部テンプレートと言語設定を対象とする。原典の根拠は [端末表示リソースの原典調査](DISPLAY_REFERENCE.md) を参照。

## ファイルの解決

`runtime --display-dir DIR --display-local-dir DIR --menu --telnet PORT` で、同じ構造の標準と局固有のリソースを起動時に読む。個別に指定できる。各ディレクトリは信頼できるSYSOPが管理し、局固有分は配布先と分ける。明示指定したディレクトリが存在しない場合、検証は失敗する。ソースツリーの `resources/default` に全10端末UIの日英主メニューと、UI別の標準サブメニュー、RTBBSの日英HELP索引、LANGメッセージがある。まず `--display-dir resources/default` を指定して確認できる。配布先とサービスでの有効化は下記を参照。

```text
common/ja/banner.txt
common/en/banner.txt
ui/rtbbs/ja/welcome.txt
ui/rtbbs/ja/systemnews.txt
ui/rtbbs/ja/birthday.txt
ui/rtbbs/ja/goodbye.txt
ui/rtbbs/ja/sysinfo.txt
ui/rtbbs/ja/menus/main.txt
```

検索順は、同じ言語の局固有UI・標準UI・局固有共通・標準共通。その言語に定義がない場合は親言語、英語を同じ順で探し、どこにもなければ既存の表示を使用する。通常起動で標準と局固有の両方を指定し、読み込みや検証に失敗したときは、標準だけで再試行する。読み込めない場合は診断を出し、各画面の配布標準や従来ファイルを使う。既存の `--menu-dir`、`--help-dir`、`--banner`、`--login-text-dir`、`--goodbye`、`--sysinfo` は引き続き受け付ける。旧テキストには新構文を適用しない。

`runtime --check-display-resources --display-dir DIR --display-local-dir DIR` は、起動と同じ検査を実行し、問題があればファイル、行番号、理由を標準エラーへ出して終了コード2を返す。リスナーやデータベースは開かない。反映には再起動が必要。元に戻すには新しい引数を外すか、事前に保存した局固有ディレクトリへ戻して再起動する。

## 時間帯別挨拶

RTBBSのログイン成功後、表示言語を復元してからニュース、挨拶、該当者への誕生日メッセージの順に描画する。局の `--timezone` での現在時（00〜23）を `DISPLAY_GREETING_00` からのオフセットに変換し、`session_display_station` で通常の表示制限と変数展開を適用する。時刻から任意のパスを組み立てたり、ログインのたびにファイルを開いたりしない。

- 明示した表示ディレクトリで、同一言語の局UI・標準UI・局共通・標準共通の順に時間割を探し、その後に親言語・英語へ進む。
- 各時間割の中で現在時から1時間ずつ最大24枠を遡る。空ファイルとBOMだけのファイルは飛ばす。最初に見つかった定義だけを描画する。たとえば局共通で07時と20時だけを定義すると、06時は前日20時、12時は当日07時の表示になる。標準の12時を割り込ませない。
- 配布標準は `common/{ja,en}/greeting-HH.txt` の06・12・18時。従来の無表示設定を保つため、暗黙の標準読み込みでは挨拶を追加しない。指定先に利用可能な時間割がなければ `--login-text-dir` の従来形式を展開せずに使う。従来形式も全て空なら何も送らない。

## パッケージとサービスでの設定

| 配布形式 | パッケージ管理の標準ディレクトリ | 局固有ディレクトリの例 | 設定先 |
| --- | --- | --- | --- |
| FreeBSD Ports・pkg | `/usr/local/share/liner-notes/display` | `/usr/local/etc/liner-notes/display-local` | `/etc/rc.conf` |
| Linux DEB・RPM | `/usr/share/liner-notes/display` | `/etc/liner-notes/display-local` | `/etc/liner-notes/liner-notes.env` |
| Linux ソースインストール | `/usr/local/share/liner-notes/display` | `/etc/liner-notes/display-local` | `/etc/liner-notes/liner-notes.env` |
| Solaris IPS・ステージ | `/opt/liner-notes/share/liner-notes/display` | `/etc/liner-notes/display-local` | `/etc/liner-notes/solaris.json` |

パッケージ更新で標準ファイルは置き換わる。局固有ディレクトリは必要な場合に管理者が作成し、変更したファイルだけを同じ相対パスに置く。サービスアカウントには読み取り権限が必要で、書き込みは管理者に限定する。既存局では明示的に有効化するまで従来のメニューやHELPを使う。旧メニューを残しながら一部だけ新しい形式にする場合は、局固有ディレクトリだけを指定できる。

FreeBSD は `/etc/rc.conf` に追加する。局固有分を使う場合だけ2行目を設定する。

```sh
liner_notes_display_dir="/usr/local/share/liner-notes/display"
# liner_notes_display_local_dir="/usr/local/etc/liner-notes/display-local"
# liner_notes_display_ansi="YES"
# liner_notes_display_theme="contrast"
# liner_notes_charset="CP932"
# liner_notes_language="de-AT"  # 登録済みの言語に変更する場合
```

Linux は `LINER_NOTES_OPTIONS` のポート番号より前に `--display-dir /usr/share/liner-notes/display` を挿入する。ソースインストールでは `/usr/local/share` を使う。Solaris は `solaris.json` の `arguments` 配列で、ポート番号の前に `"--display-dir", "/opt/liner-notes/share/liner-notes/display"` を挿入する。局固有分を使う場合は、同じ形式で `--display-local-dir` とそのパスを追加する。ANSI、通信文字コード、表示言語はそれぞれ `--display-ansi`、`--charset`、`--lang` で独立して設定する。

設定後はサービスと同じ実行アカウントから `--check-display-resources` で検証する。以下はLinuxパッケージの例で、局固有分が存在する場合のコマンド。

```sh
sudo -u liner_notes /usr/sbin/liner-notes --check-display-resources \
  --display-dir /usr/share/liner-notes/display \
  --display-local-dir /etc/liner-notes/display-local --lang en
```

Linuxの標準AppArmorプロファイルは、DEB・RPMの標準ディレクトリと上記の局固有ディレクトリを読み取りできる。独自パスでは既存のローカルポリシーとファイル権限を確認する。移行前に起動設定と局固有ディレクトリを別途バックアップする。切り戻し時は追加した起動設定を外す。追加言語を既定に設定していた場合は既存の既定言語に戻してから再起動する。

## テンプレート

直接入力する文字はUTF-8。UTF-8 BOMは先頭で省略できる。CR・LF・CRLFは端末へのCRLFに正規化する。末尾の改行も明示的に書く。装飾以外の文字はそのまま出力する。

| 書式 | 意味 |
| --- | --- |
| `${BBS_NAME}`、`${USER_NAME}` | 局名（先行適用では `Liner Notes BBS`）と、認証済み会員の名前。未認証時の名前は空。 |
| `${CONNECTION_NO}` | 現在の接続番号。 |
| `${LANGUAGE}` | 表示設定で選択した言語タグ。親言語のファイルが使われた場合も、選択タグを表示する。 |
| `${USER_NAME:L20}`、`${USER_NAME:R20}`、`${USER_NAME:C20}` | 最大20セルまでの文字列を左・右・中央寄せ。セル幅は現行端末UIに準じる。 |
| `${CONNECTION_NO:04}` | 数値を最小4桁までゼロ埋め。数字の上位桁を切り捨てない。 |
| `@IF IS_MEMBER@…@ELSE@…@ENDIF@` | 会員向けの表示を分ける。`IS_ADMIN`、`IS_SIGOP` も指定できる。`ELSE` は省略可。 |
| `${FILE_PATH}`、`HAS_FILE_PATH` | WANI-BBSと絵理香K版の保管庫画面で、閲覧中の仮想フォルダを表示する。値は文字列として挿入し、マクロを展開しない。 |
| `MAIL_READING`、`MAIL_SENT`、`HAS_BINARY_TRANSFER` | VSのメール本文、WWIVの送信済みメール、現在の接続でのバイナリ転送の可否に応じて表示を切り替える。 |
| `@COL 34@` | 次の項目を行頭から34セルの位置に揃える。端末幅が68セルを下回るか、その位置に達していた場合は改行する。`@COL 52:78@` のように、段組みを有効にする最小幅も指定できる。位置は1〜120、最小幅は位置より大きい240以下。 |
| `@RULE@` | その行の残りを半角ハイフンで埋める。最大99セル。端末幅が分からないときは79セルを基準にする。改行はテンプレートに記述する。 |
| `@FG:CYAN@`、`@BG:+BLACK@` | 8色から前景・背景を選ぶ。`+` で高輝度。色名はBLACK、RED、GREEN、YELLOW、BLUE、MAGENTA、CYAN、WHITE。 |
| `@BOLD@`、`@UNDERLINE@`、`@BLINK@`、`@REVERSE@`、`@RESET@` | 装飾とリセット。装飾を使用した出力の末尾で必要に応じてリセットする。 |
| `@CLEAR@`、`@ERASE_LINE@` | 画面・行の消去。 |
| `@@`、`$$` | `@`、`$` を文字として表示する。例えば `$${USER_NAME}` を書くと `${USER_NAME}` 自体を表示する。 |

`--display-ansi` は局指定と自動検出の両方で制御マクロのANSI出力を許可する。指定がない場合もWWIV・絵理香K版の利用者設定による主見出しの太字は従来どおり使える。テキストは無装飾でも表示される。入力値は単一行として挿入され、制御文字と不正なUTF-8は `?` に置換される。入力値に含まれる記号は再展開しない。ベルは描画エンジン内で別能力として扱い、先行適用の端末経路では無効。任意の実ESC、OSC、DCS、ファイル参照は受け付けない。上限は1ファイル16 KiB、全読込1 MiB、条件8段、展開結果は終端を含め32 KiB。

主メニューでは `ui/<UI識別子>/<言語>/menus/main.txt` を使う。他UIのファイルにはフォールバックしない。各既存UIのコマンドと認可はそのまま使う。静的な案内を作る場合は、通常の操作キーに合わせ、無効な機能を掲載しない。`HAS_MAIL`、`HAS_CHAT`、`HAS_VAULT` は局の機能設定に基づく表示フラグ。`UI` と共通拡張の入口は従来の表示条件を維持する。

サブメニューは `menus/boards.txt`、`board.txt`、`reader.txt`、`mail.txt`、`files.txt`、`chat.txt`、`settings.txt`、`profile.txt`、`admin.txt`、`sigop.txt`、`games.txt`、`news.txt`、`talk.txt`、`file-batch.txt` を使用する。呼び出す画面はUIによって異なる。`mail.txt`、`files.txt`、`settings.txt` の標準日英ファイルはRTBBS以外の9 UIで利用できる。NET-COCKの `settings.txt` は番号方式の会員メニュー、VSではユーザー設定を表示する。WWIVではバッチ待ち行列に `file-batch.txt` を使う。RTBBSのメール・保管庫は既存のコマンド案内を使う。RTBBSのHELP索引は `help/index.txt`。HELPのページ送りが有効な間は、制御コードを除いたテキストを既存ページャーに渡す。外部画面のテキストは端末幅に収まるよう、Unicode文字をまたがずに折り返す。

Door一覧には `menus/game-row.txt` と `menus/game-empty.txt` を使う。一覧行には `${DOOR_ID}`、`${DOOR_TITLE}`、`${DOOR_SECONDS}` が渡される。これらは現在の会員に許可されたカタログから取得する。起動パスや引数はテンプレートに渡さない。RTBBSのゲーム入力は `menus/game-prompt.txt` を参照し、入力位置にカーソルを残すため末尾を改行せずに書く。RAW・Webコネクタの機械向け出力契約は従来のものを使う。

## RTBBSのHELPとUI固有の下位画面

トピック別HELPは `ui/rtbbs/<言語>/help/<トピック>.txt` で差し替える。ファイル名は小文字で、管理HELPの各分野には `admin-members.txt` のようにハイフンを使う。 `HELP TALK` とチャット中の `/HELP` は `chat.txt`、エディタ中の `/?` は `editor.txt` を使う。トピック別HELPの認可とRAWの `END HELP` は従来どおり。

`--help-dir` で指定した旧形式のトピックがある場合は、局固有テンプレート、指定した旧HELP、組み込みの障害時案内の順で使う。旧HELPはリテラルとして扱うため、マクロの記号を含む既存の文面をそのまま利用できる。旧形式を明示指定しない場合は通常のテンプレート探索を行い、該当テンプレートがなければ従来の配布HELPを使う。

NET-COCKのコマンド方式は `help/command-mode.txt` を使う。VSは `menus/direct-write.txt`、`help/direct-write.txt`、`menus/board-preferences.txt`、`menus/file-finder.txt`、`menus/file-batch.txt` を使う。コマンドの意味と処理は各UIの既存の操作層が管理する。

一行会議は `menus/talk.txt` の `IN_CONFERENCE_ROOM` と `CONFERENCE_ROOM` で部屋選択と入室中の表示を切り替える。 `lists/conference-room-row.txt` と `lists/conference-line-row.txt` には認可済みの行が渡る。部屋行の `ITEM_ID` は部屋番号、発言行の `ITEM_ID` は発言番号で、`ROW_DATE` は従来表示と同じ秒単位の時刻、`ITEM_TITLE` は部屋名または本文。本文のマクロ記号は文字として表示される。空一覧・続きは `lists/conference-*.txt`、投稿・既読位置・既読操作の案内は `notices/conference-*.txt` で変更できる。

RTBBSの行エディタでは `menus/editor-clear-buffer.txt` と `menus/editor-clear-choice.txt` でテキスト受信前の選択を、`menus/editor-search-prompt.txt` で検索入力を変更できる。検索結果の件数は `notices/editor-search-matches.txt` の `${LIST_ROW_COUNT}` で表示する。受信中と終了の案内は `notices/editor-receive-*.txt` を使用する。受信タイムアウトと Y・N による置換・追記は既存の操作どおり。

MASHのオンライン操作は `menus/online.txt` と `menus/online-prompt.txt` を使う。VSのダイレクト書き込みは `menus/direct-write-prompt.txt`、`menus/direct-board-prompt.txt`、`menus/direct-reply-prompt.txt` で段階別に差し替えられる。設定、巡回ポインタ、ファイル検索・バッチのプロンプトは対応する下位メニューに `-prompt` を付けたファイルを使う。ユーザー設定のプロンプトは `menus/user-prompt.txt`。

一行会議の `menus/talk-prompt.txt` にも `IN_CONFERENCE_ROOM` と `CONFERENCE_ROOM` が渡る。入力長、巡回待ち、権限、存在しない部屋、入力不正、保存失敗の表示は `notices/conference-*.txt` から差し替えられる。プロンプトは改行なしで記述する。

## RTBBSのメールと会員管理

メールの操作プロンプトは `menus/mail-prompt.txt`、宛先・題名・日付・削除確認はそれぞれ `mail-recipient.txt`、`mail-subject.txt`、`mail-date.txt`、`mail-delete-confirm.txt` を使う。削除確認と送信・削除の結果で `${ITEM_ID}` を使える。メール本文は従来のエディタで入力する。下書き・通知設定・利用不可・保存失敗の表示は `notices/mail-*.txt` で変えられる。通知設定は `MAIL_NOTIFY_ON` を使う。

権限表示は `notices/member-rights.txt` に `${ITEM_ID}`、`${MEMBER_LEVEL}`、`${ROW_GROUP}` と、承認待ち・利用停止の状態 `MEMBER_PENDING`・`MEMBER_SUSPENDED` を渡す。入会申請一覧の書式は `lists/applications-heading.txt`、`lists/application-row.txt`、`lists/applications-footer.txt`。一覧は管理者にだけ描画し、会員操作の結果は従来の認可を通ったものだけ表示する。変更の確定やRAW応答は既存の操作に従う。

下書きの詳細は `reader/mail-draft-detail.txt` を使う。`${ITEM_ID}` は下書きの版、`${ROW_PARENT_ID}` は返信元、`${ROW_RECIPIENT}` は宛先、`${ITEM_TITLE}` は件名。添付行は `reader/mail-draft-attachment.txt` を使い、利用できない添付は `reader/mail-attachment-missing.txt` を使う。下書きの照会と再開で同じ詳細書式を使う。下書き本文は従来どおり編集画面で確認する。設定・解除・削除の結果は `notices/mail-attached.txt`、`mail-detached.txt`、`mail-attachment-dropped.txt` を使う。

入会申請の詳細は `reader/application-heading.txt`、`application-field.txt`、`application-end.txt` を使う。項目行に渡す `${ROW_ACTION_LABEL}` は項目名、`${ROW_DESCRIPTION}` は認可済みの値。 `notices/application-updated.txt` と `admin-profile-saved.txt` で編集結果を変更できる。 `reader/board-settings.txt` では `${ROW_BEFORE}` と `${ROW_AFTER}` が閲覧ACLと投稿ACL、`${ROW_PARENT_ID}` が親ボード番号を示す。ボード更新・担当者指定・グループ設定は `notices/board-updated.txt`、`sigop-updated.txt`、`sigop-group-saved.txt`、`board-group-moved.txt` を使う。

## 移行済みメニューの配布ファイル

MASHのオンライン操作、NET-COCKのコマンド方式HELP・番号方式の全カテゴリ・掲示板・読書・メール・ファイル・チャット・一括転送・書き込み確認、VSの主画面・各機能メニュー、WANI-BBSの掲示板・読書・巡回・TOPIC・編集案内、WWIVの読書・メール・編集案内、一行会議の部屋選択と入室中のメニューは外部ファイルから描画する。VSの `WIDE_MENU` は80桁以上で三列表示を選ぶ条件。局で指定した表示セットに画面がない場合、この範囲だけ実行ファイルに隣接するインストール用データ、ソースツリーの `resources/default`、OSの標準データディレクトリを探す。起動時に検査する。配布ファイルも欠落・破損した場合は短い障害案内を表示し、既存のキー入力と画面からの復帰は利用できる。

NET-COCKの番号方式の主画面は `menus/main.txt`、会員カテゴリは `menus/settings.txt`、掲示板・メール・チャット・入会カテゴリは `menus/category-*.txt` を使う。`${NET_CHAT}` など `NET_` とコマンド名を組み合わせた数値は、現在のカテゴリと会員権限で使う既存の番号。対象のカテゴリにないコマンドは0を返す。表示順の変更は運用中のキー割当を変えない。主画面で同じ操作の表示条件を編集する際は `IS_ADMIN`、`HAS_MAIL`、`HAS_CHAT` などのフラグを使う。

RTBBSの `reports/board-history-{heading,row,footer}.txt` は `BOARDLOG` の表示を定義する。行には履歴番号 `ITEM_ID`、操作者 `ROW_PARENT_ID`、既定タイムゾーンで書式化した日時 `ROW_DATE`、設定記録 `ROW_DESCRIPTION` を渡す。末尾には継続位置 `LIST_NEXT` と `LIST_HAS_MORE` を渡す。参照範囲や継続位置は従来の操作で決まる。行番号表示の切替通知は `notices/editor-numbering.txt` で変更でき、`EDITOR_NUMBERS` が切替後の状態を表す。

`common/<lang>/reports/userlog-{heading,row}.txt` と `userstats.txt` は、RTBBS・KTBBS・VS・NET-COCKの認可済みの接続履歴・統計を描画する。RTBBSの接続一覧は `reports/usertable-{heading,row}.txt` を使用する。履歴番号、接続番号、会員番号、日時、利用秒数、ログイン回数は `REPORT_*` として渡す。履歴と一覧の継続表示は `reports/connection-footer.txt` を使う。現在も接続中の場合、`REPORT_ONLINE` が真になる。日時と項目名は日英のテンプレートで調整できる。

WANI-BBSのログイン前の案内は `menus/sign-in.txt` を使う。ルート、ボード選択、保管庫、メール、環境設定、チャット、ゲームは局固有ファイルを指定しない場合も配布メニューを使う。ボードの続きと管理操作の表示は、セッションから渡されるページと権限の情報に従う。

NET-COCKの投稿とメールの題名・本文・確認・再編集は `menus/editor-*-prompt.txt`、`menus/editor-prompt.txt`、`menus/article-title.txt` を使う。バッチ一覧では `lists/batch-status.txt` が `LIST_HAS_ROWS` を、`lists/batch-status-row.txt` が `ITEM_ID` と `ROW_TRANSFER_DONE` を参照できる。`menus/file-batch-prompt.txt` は選択中の入力待ち、`menus/extensions.txt` は `EXCOM` の案内を変更する。

NET-COCKの `reader/article-heading.txt` は、本文表示前の題名・日時・著者・バイト数・返信元を扱う。`reader/news-board.txt` では巡回位置・全件数・ボードIDを参照できる。WANI-BBSでは `reader/sequence-position.txt` が `SEQUENCE_AT` を受け取る。一時ファイルの容量表示は `notices/personal-file-size.txt` を使い、詳細表示時は `ITEM_SIZE` と `LIST_SIZE_LIMIT` を参照できる。購読一覧の行は各UIの `lists/subscription-row.txt` を使う。

## 配色

局の既定値は `--display-theme default|contrast|monochrome` で設定する。FreeBSDの `rc.conf` では `liner_notes_display_theme`、Linuxでは `LINER_NOTES_OPTIONS`、Solarisでは `solaris.json` の起動引数を使う。端末では `THEME` が現在値、`THEME LIST` が選択肢、`THEME contrast` などが接続中の変更。UIや言語を切り替えたあとも接続中の設定を維持する。会員は `THEME SAVE` で現在値を保存でき、以後のログイン時に復元される。`THEME RESET` は保存値を削除し、その場で局の既定値に戻す。保存値のない会員と未認証の接続には局の既定値を使う。保存値は会員設定として論理バックアップ・復元の対象に含まれる。

`@STYLE TITLE@`、`@STYLE ACCENT@`、`@STYLE WARNING@` は、選択した配色で前景色を設定する。色を元に戻すには `@RESET@` を使う。標準 `themes/default/palette.txt` と `themes/contrast/palette.txt` は、局固有ディレクトリの同じパスに必要な項目だけ置いて変更できる。各行は `TITLE=36` のように指定し、値は `0`（色の指定なし）、`30..37`、`90..97`。重複や範囲外の値は起動前のリソース検査で検出する。

`THEME ANSI OFF` は接続単位でテンプレートのANSIとNET-COCKの画面消去を抑止する。`THEME ANSI` で確認し、`THEME ANSI RESET` で局とUIの既定動作を復元する。応答は `GUIDE_THEME_ANSI_OFF` と `GUIDE_THEME_ANSI_DEFAULT`。ベル、転送、Door、RAW、旧形式の局ファイルには適用しない。会員の保存配色や認証状態も変更しない。

`monochrome` では配色の役割と `FG`・`BG` が出力する色を抑え、許可済みの太字などはANSI有効時に表示する。ANSIを無効にしている接続では、すべての配色で文字だけが表示される。配色は言語タグや通信文字コードから独立している。

## 掲示板と読書

`menus/boards.txt` はボード選択、`menus/board.txt` は選択済みの掲示板、`menus/article-index.txt` は記事一覧で使う操作案内、`menus/reader.txt` は読書の操作案内。対応画面によって `CURRENT_BOARD`、`HAS_CHILD_BOARDS`、`HAS_MORE_ENTRIES`、`HAS_PARENT` を受け取る。WANI-BBSは通常板、ノート索引、表紙、ページ、巡回の表示を `IS_FLAT`、`IS_READING`、`IS_PAGES`、`IS_TOURING` で切り替える。VSは `IS_RELATED`、WWIVは `IS_TOURING` と `IS_ALL_BOARDS` を使う。

一覧は同じ言語探索規則で次のファイルを使う。

| 用途 | 読み込む相対パス |
| --- | --- |
| ボード一覧 | `lists/boards-heading.txt`、`lists/board-row.txt`、`lists/boards-footer.txt` |
| 記事一覧 | `lists/articles-heading.txt`、`lists/article-row.txt`、`lists/articles-footer.txt` |
| RTBBSの記事ツリー | `lists/tree-heading.txt`、`lists/tree-row.txt`、`lists/tree-footer.txt` |
| MMM、MASH、KTBBSの巡回一覧 | `lists/scan-heading.txt`、`lists/scan-row.txt`、`lists/scan-footer.txt` |
| メール一覧 | `lists/mail-heading.txt`、`lists/mail-row.txt`、`lists/mail-footer.txt` |
| 添付一覧 | `lists/attachments-heading.txt`、`lists/attachment-row.txt`、`lists/attachments-footer.txt` |
| 保管庫のファイル一覧 | `lists/files-heading.txt`、`lists/file-row.txt`、`lists/files-footer.txt` |
| 保管庫のディレクトリ一覧 | `lists/directories-heading.txt`、`lists/directory-row.txt`、`lists/directories-footer.txt` |
| RTBBSのファイルボード一覧 | `lists/file-boards-heading.txt`、`lists/file-boards-row.txt`、`lists/file-boards-footer.txt` |
| RTBBSの保管庫カテゴリ一覧 | `lists/file-categories-heading.txt`、`lists/file-categories-row.txt`、`lists/file-categories-footer.txt` |
| RTBBSの保管庫の操作履歴 | `lists/file-audit-heading.txt`、`lists/file-audit-row.txt`、`lists/file-audit-footer.txt` |

見出しと末尾の案内は `LIST_HAS_ROWS`、`LIST_HAS_MORE`、`HAS_LIST_PARENT`、`LIST_PARENT` を使える。続きのあるページにだけ末尾ファイルを使う。行テンプレートには表示番号 `ROW_NUMBER`、永続ID `ITEM_ID`、題名 `ITEM_TITLE` が渡る。対応する一覧では `ROW_HAS_CHILDREN`、`ROW_HAS_UNREAD_COUNT`、`ROW_UNREAD_COUNT`、`ROW_UNREAD`、`ROW_HAS_PARENT`、`ROW_HAS_AUTHOR`、`ROW_AUTHOR`、`ROW_DATE`、`ROW_REPLIES`、`ROW_OWN`、`ROW_GROUP`、`ROW_INDENT` も利用できる。テンプレートで並べる列や表示文を変えても、選択番号はそのページの元の行を指す。標準の行を編集するときは操作に必要な番号を表示する。

一覧は認可済みの1ページをまとめて描画する。保管庫のディレクトリ一覧は最大15行、他の一覧は最大8行。保存済みの名前や題名は1行のデータとして扱い、マクロを展開しない。描画が失敗した場合は部分的な一覧を出さず、移行中の既存経路に戻る。RTBBSは掲示板一覧と記事ツリーを既存のページャーに渡す。掲示板行では `ROW_WRITABLE`、ツリー行では `ROW_INDENT`、`ROW_DEPTH`、`ROW_DEEP` を使える。RAWとWebコネクタの機械向け応答は従来の形式を使う。

BIG-Modelは通常の索引、読書ヘッダー、新着探索で同じ記事行を使う。 `ROW_NUMBER_TEXT` はゼロ埋めした番号、`ROW_CLOCK` は時刻、`ROW_AUTHOR` と `ITEM_TITLE` は端末幅に合わせた表示用の値。 `ROW_TRUNCATED` で題名の省略を示せる。読書ヘッダーでは `LIST_DETAIL` と `ROW_FULL_AUTHOR` を使える。 `LIST_COMPACT` で狭幅時の二行表示、`LIST_IS_SCAN`、`LIST_IS_UNREAD`、`SCAN_ALL`、`SCAN_SUBTREE`、`SCAN_HAS_PROGRESS`、`SCAN_POSITION`、`SCAN_TOTAL` で探索の案内を調整できる。

絵理香K版は `reader/append-heading.txt` でベース記事とアペンドのメタデータを表示する。 `ROW_IS_APPEND` が返信を示す。 `reader/append-end.txt` は表示状態に応じた終了案内、`reader/append-prompt.txt` は改行を付けない入力プロンプト。既読を記録する範囲は、ページャーが実際に表示した記事で決まる。

メール行には送信者 `ROW_AUTHOR`、宛先 `ROW_RECIPIENT`、未読状態 `ROW_UNREAD` が渡る。`MAIL_SENT` は送信一覧の見出しに使える。メール本文の前の見出しは `reader/mail-heading.txt` で表示する。添付と保管庫の行は `ITEM_SIZE` をバイト数、`ITEM_TITLE` をファイル名、`ROW_DESCRIPTION` を保管庫の説明またはディレクトリの表示名として使用する。`HAS_FILE_LOCATION` と `FILE_PATH` はディレクトリ一覧の現在位置、`ROW_HAS_NUMBER` は選択番号、`LIST_NEXT` はページ送りのカーソル。WWIVのPDSはUI専用ファイルで従来の桁揃えと続きの案内を表示する。

WANI-BBSの `reader/article-heading.txt` は通常記事、ノート表紙、ページを `IS_FLAT` と `IS_PAGES` で区別する。`LIST_PARENT` はノートの識別番号。VSで続けて表示できる記事がないときは `reader/article-end.txt` を使用する。

RTBBSでは、メール一覧の `LIST_UNREAD_COUNT`、添付一覧の `ROW_ACTIVE`、通常のメール読書の `ROW_READ_VALUE` と `ROW_PARENT_ID` が使える。`reader/mail-attachment.txt` は閲覧許可のある添付情報、`reader/mail-end.txt` は本文の末尾案内。本文は既存のテキスト出力を使う。テンプレートの値や命令として再評価しない。RTBBSの連続読書と自動表示でも同じメッセージと添付の書式を使い、終了案内には `reader/mail-scan-end.txt` を使う。既読化と次のメールの決定は既存の処理が行う。

RTBBSの保管庫一覧は `LIST_SEARCH`、`LIST_SCOPED`、`LIST_NEWS` で検索・パス指定・新着を区別し、`LIST_QUERY` に受理された検索条件またはパスを渡す。ファイル行では `ROW_ASCII`、`ROW_DOWNLOADS`、`ROW_DESCRIPTION` を使える。共通の `files/detail.txt` には `ROW_SHA256`、`ROW_CATEGORY`、`ROW_PROTOCOL` と空欄かどうかを示す `ROW_HAS_PROTOCOL` も渡る。RTBBSの標準ファイルは従来のハッシュ、カテゴリ、転送方式の案内を表示する。RAW・Webコネクタの応答、一覧の続き、表示番号による選択は既存の経路を維持する。

RTBBSのファイルボード一覧は `ROW_WRITABLE` と `ROW_HAS_DESCRIPTION`、カテゴリ一覧は `ROW_FILE_COUNT` を使える。保管庫の操作履歴では `ROW_NUMBER` が監査の通し番号、`ITEM_ID` がファイル番号、`ROW_ACTION_LABEL` が従来の日英の操作名。 `ROW_BEFORE` と `ROW_AFTER` に値が渡るのは、`ROW_CATEGORY_CHANGED` または `ROW_PROTOCOL_CHANGED` に対応する履歴だけ。読める履歴はCoreが決定し、書式を編集しても閲覧範囲は広がらない。

## RTBBSの回線管理と保管庫設定・転送

`help/admin-connections.txt` と `help/admin-files.txt` は、管理メニューとトピック別HELPが共用する。確認語を省いた `DISCONNECT 番号` と `SHUTDOWN NOW` では、`menus/admin-disconnect-confirm.txt` と `menus/admin-shutdown-confirm.txt` が確定に必要なコマンドを案内する。回線切断と即時停止は、従来どおりCoreの認可と `CONFIRM` を必要とする。実行後の表示は `menus/admin-control-result.txt` で変更できる。条件は `ADMIN_DISCONNECTED`、`ADMIN_SHUTDOWN_SCHEDULED`、`ADMIN_SHUTDOWN_CANCELLED`。 `ADMIN_TARGET` は切断する回線番号または停止予定の秒数を表す。

保管庫のボード設定は `menus/vault-board-settings.txt` と `menus/vault-board-options.txt`。 `VAULT_BOARD_PATH`、`VAULT_BOARD_READ`、`VAULT_BOARD_UPLOAD`、`VAULT_BOARD_NAME`、`VAULT_BOARD_SIGOP`、`VAULT_BOARD_ORDER`、`VAULT_BOARD_KEEP` と、`VAULT_BOARD_EXTENDED`、`VAULT_BOARD_IS_MENU`、`VAULT_BOARD_LOCKED` を使える。ボード案内の本文は2つのテンプレートの間に表示する。局固有の案内文をマクロとして処理しない。設定保存は `menus/vault-board-updated.txt`、保管庫のパスワード入力案内は `menus/vault-password.txt` と `menus/vault-new-password.txt` を使う。パスワード入力案内は装飾なしで表示し、テンプレートに入力値を渡さない。

保管庫の基本案内と日付・取得・登録の入力は `menus/vault-{prompt,date,download,upload}.txt`。 `menus/transfer-{protocol,filename,size}.txt` も入力位置にカーソルを残すため改行を付けない。一括転送の選択数とIDは `lists/batch-status.txt`、各対象の状態は `lists/batch-status-row.txt`。 `LIST_ROW_COUNT`、`LIST_QUERY`、`ITEM_ID`、`ROW_TRANSFER_DONE`、`ROW_COPY_DONE` を使う。転送開始直前の案内は `menus/transfer-ready.txt`、`menus/transfer-zmodem-ready.txt`、`menus/transfer-batch-send-ready.txt`、`menus/transfer-batch-receive-ready.txt`。ここではANSIを無効にし、転送エンジンの開始と完了は従来の処理に従う。

## 転送通知

`common/<言語>/notices/transfer-*.txt` の標準通知を全UIで共用し、局やUIごとの差分は同じリソース名で上書きできる。送受信、一括転送、メール添付、パーソナルファイル、失敗・中断、登録結果不明、再開対象なし、再開条件不一致、受信プログラムの検証記録不足、タイムアウトを個別のファイルで編集できる。転送開始案内は従来の `menus/transfer-*-ready.txt` を参照する。パーソナルファイルの開始案内は `notices/transfer-personal-ready.txt`。プロトコル指定時の制限、転送不可、一括転送の構文と全件転送済みも `notices/` で変更する。

結果通知の `TRANSFER_NUMBER` は対象のファイルID、または一括転送の場合の件数。 `TRANSFER_BYTES` はバイト数、`TRANSFER_PROTOCOL` は選択された方式を表示する結果通知で使う。登録中の `notices/transfer-progress.txt` では `TRANSFER_PERCENT`、`TRANSFER_BYTES`、`TRANSFER_TOTAL_BYTES` を使う。RTBBSは従来の登録中の文言をUI固有ファイルで保持する。

転送通知ではANSIとベルを無効にする。登録進捗は既存の転送経路がワイヤーの排出を確認した時点の通知を置き換える。結果通知は既存の転送終了処理から表示し、ヘルパーとの制御通信、ファイル内容、登録成否、受領記録、RAW・Webコネクタの応答は従来の処理に従う。リソースなしで運用している場合と、通知を出力枠内に描画できない場合は既存文言を使う。

## 接続者と電報の宛先

RTBBSの保管庫では `menus/file-action.txt`、`menus/file-description.txt`、`menus/file-delete.txt` が選択したファイルの操作と確認を描画する。一括転送は `menus/file-batch.txt` と `menus/batch-{file-id,match,clear,copy}.txt`。各プロンプトはカーソル位置を維持するため末尾を改行しない。ファイルボード案内の編集開始には `menus/file-board-guide-edit.txt` を使う。ファイル操作と確認のキーは既存の入力処理に従う。

RTBBSの管理者用 `CONNECTIONS` は `lists/admin-connections-heading.txt`、`lists/admin-connection-row.txt`、`lists/admin-connections-footer.txt` を使う。認可された管理用スナップショットには `ADMIN_CONNECTION_ID`、`ADMIN_CONNECTION_LOGIN`、`ADMIN_CONNECTION_STATE`、`ADMIN_CONNECTION_TRANSPORT`、`ADMIN_CONNECTION_PEER`、`ADMIN_CONNECTION_SECONDS`、`ADMIN_CONNECTION_IDLE`、`ADMIN_CONNECTION_RX`、`ADMIN_CONNECTION_TX`、`ADMIN_CONNECTION_QUEUED`、`ADMIN_CONNECTION_COLUMNS`、`ADMIN_CONNECTION_ROWS` を渡す。他の画面ではこのデータは渡さない。RAWおよびWebコネクタでは既存の応答書式を使う。

RTBBSの `ONLINE` や共通機能からの接続者一覧は `lists/online-row.txt` で表示する。UI・局固有の `lists/online-heading.txt` と `lists/online-end.txt` で前後の案内を設定できる。行へ渡す項目は `PEER_CONNECTION`（接続番号）、`PEER_LOGIN`（会員ID）、`PEER_NAME`（表示名）、`PEER_MEMO`（接続時のメモ）。`PEER_HAS_MEMO` でメモの有無を判定できる。

BIG-Model・絵理香K版・VS・NET-COCKの回線一覧は `lists/peers-heading.txt`、`lists/peer-row.txt`、`lists/peers-footer.txt` を使う。この一覧では `PEER_ACCEPTS_TELEGRAM` と `PEER_IN_CHAT` も使用できる。BIG-Modelの `PEER_NUMBER` は選択できる相手に振る番号。絵理香K版の `PEER_LOGIN_PAD` は会員IDが12セルに満たないときの空白を供給する。`HAS_PEER_CHOICES` は閲覧者から電報を受け取れる相手がいるかを示す。絵理香K版の電報とチャット室選択の案内は `menus/telegram.txt` と `menus/chat-room.txt` に置く。

回線一覧はChat Coreが供給する最大320件のスナップショットを使い、描画全体を96 KiBに制限する。接続の世代番号はテンプレートに渡さない。配送時の検証と、RAW・Webコネクタの応答契約は既存の処理を使う。

全階層への適用状況と残りの画面は [端末メニューの棚卸し](DISPLAY_MENU_INVENTORY.md) を参照。

## 言語の追加と保存

標準または局固有ディレクトリの直下に `languages.txt` を置き、1行に1言語を書く。日本語と英語は登録不要。追加言語は `de-AT`、`zh-Hant` のように、言語・任意のスクリプト・任意の地域の形式で指定する。空行と先頭が `#` のコメントを受け付ける。同じファイル内に大小文字だけが違うタグを重ねて書けない。ディレクトリは正規表記に揃える。親言語のファイルをフォールバックに使うだけなら、親言語のタグを一覧に登録する必要はない。登録済みタグと親言語の合計上限は32件。

`LANG LIST` で選択可能なタグを表示し、`LANG de-AT` で接続中の言語を変更する。RTBBSのメニューか、対応UIの端末設定画面で操作する。会員は `LANG SAVE` でタグを保存できる。保存したタグはUIの種類に依存せず、次回認証後に復元される。未登録になった保存タグは記録を残し、局の既定言語で表示する。既存の接続・表示設定のja/en値も引き続き読める。局の既定値は `--lang de-AT` のように指定する。追加言語を既定値にしている局で外部ファイルが破損した場合は、組み込みの日本語または英語で起動し、診断を残す。

`messages.txt` は1行に `MESSAGE_ID=テンプレート` を書く。言語操作は `LANGUAGE_CHANGED`、`LANGUAGE_ERROR`、`LANGUAGE_LIST`、`LANGUAGE_SAVED`、`LANGUAGE_SAVE_ERROR`、`LANGUAGE_LOGIN`。変数は `LANGUAGE`、`LANGUAGE_LIST`、`SAVED_LANGUAGE`。配色操作は `THEME_SELECTED`、`THEME_LIST`、`THEME_ERROR`、`THEME_SAVED`、`THEME_RESET`、`THEME_SAVE_ERROR` と変数 `THEME`。RTBBSの共通エラーは `ERROR_COMMAND`、`ERROR_LOGIN`、`ERROR_ADMIN`、`ERROR_FEATURE`。重複IDや未定義のIDは検証エラー。CRLFとLFの両方に対応し、挿入値の再展開は行わない。

### Adding a language

Add a tag to `languages.txt` and place templates under `common/TAG/` or `ui/UI/TAG/`. Use the canonical spelling, such as `de-AT`. Restart the service after checking the files with `runtime --check-display-resources`. Use `LANG LIST` to list choices, `LANG TAG` to select one, and `LANG SAVE` to save the selection for the signed-in member. `messages.txt` accepts one `ID=template` per line; missing translations fall back to a parent locale and then English.

端末の既定値はUTF-8。Telnetと内蔵SSHの接続単位の設定は[表示言語と通信文字コードの設計](DISPLAY_I18N_DESIGN.md#利用できる設定)を参照。チャット案内は各UIの日英 `menus/chat.txt` で編集する。RTBBSは `menus/chat-prompt.txt`、`menus/private-talk-*.txt`、`notices/chat-exit.txt`、`notices/private-talk-*.txt` で入力・通知を変更できる。個別トークの相手番号は `TALK_TARGET` で表示する。

管理者・SIGOPの下位メニューには `menus/management.txt` を使う。編集画面は `menus/editor*.txt` を使い、画面で利用できる操作を `EDITOR_CAN_DRAFT`、`EDITOR_CAN_IMPORT`、`EDITOR_HAS_ATTACHMENTS` で表示できる。VSの巡回ポインタは `menus/news-pointer.txt` で、対象を限定しているときは `READ_HAS_SCOPE` と `READ_SCOPE_BOARD` を使って番号を表示できる。RTBBSの連続読書の操作案内は `menus/scan-continue.txt` を使う。入力プロンプトには改行を付けない。RTBBSの記事編集・取り消し画面は `menus/article-*.txt` で、対象番号は `ITEM_ID` で表示する。管理者専用の削除確認案内は `menus/admin-*.txt` で、対象番号は `ADMIN_TARGET` で表示する。確認案内は既存の実行コマンドを表示する画面で、操作の確定には従来どおり確認付きのコマンド入力が必要。起動時に局固有リソースの検証が失敗した場合は、ファイル名と行番号を診断に出し、局固有一式を外して配布標準だけを再検証する。その場合、選択言語が局固有のセットにしかなければ、通常の親言語・英語のフォールバックを用いる。配布標準も使用できない場合は、従来の表示・テキストファイルに戻る。`--check-display-resources` は指定されたセットを厳密に検証するので、局固有ファイルの誤記を終了コードで検出できる。RTBBSの掲示板・記事読書・設定・プロフィール・管理者・SIGOPの画面では、外部テンプレート、指定した旧形式のメニューディレクトリ、起動ディレクトリの旧標準 `menus/` の順に探し、該当ファイルがなければ対応するHELPを開く。

RTBBSの主メニューは外部テンプレートと従来のメニューファイルから描画する。どちらも使えない場合は該当するHELPを案内する。認証時の固定文言は `menus/password-prompt.txt` と `notices/password-*.txt` を使う。秘密入力中のテンプレートに接続番号、会員名、入力内容を渡さない。色と画面制御を無効にし、RAWとWebの接続には従来のプロトコル応答を返す。

移行途中のサブメニューと文言は[端末メニューの棚卸し](DISPLAY_MENU_INVENTORY.md)に記録する。

## 更新と切り戻し

更新前に起動設定と局固有ツリーをバックアップし、実際のサービス実行ユーザーで新しい実行ファイルの `--check-display-resources --display-dir <標準ディレクトリ> --display-local-dir <局固有ディレクトリ> --lang <局の言語>` を実行する。成功後に対話接続で、局メニューと認証プロンプトを表示し、旧コマンドで操作できることを確認する。更新時は標準ツリーを配布物で置き換え、局固有ツリーのファイルを残す。局固有ファイルの検証失敗は診断に記録され、稼働時は標準に戻る。切り戻すときは実行ファイル・標準リソースを同じ旧版のセットに戻し、その版で使っていた起動設定と局固有ファイルを復元する。

### Upgrade and rollback

Back up the service configuration and the site resource directory. Run the new binary's `--check-display-resources` as the service account with the same standard directory, site directory, and language that the service will use. Verify the site menu and password prompt over an interactive connection. A package update replaces the shipped files while preserving the separate site directory. Startup reports invalid site resources and switches to the standard set. To roll back, restore the binary and standard resources from the same previous package and reinstate that version's service configuration and site resources.

### 接続詳細・ディレクトリ入力・ダウンロード履歴

下記のパスは局固有または配布標準のリソースディレクトリを起点とする。言語ごとに必要なファイルだけを局固有ディレクトリに置く。

| 対象 | ファイル | 描画する値・条件 |
| --- | --- | --- |
| NET-COCK | `ui/net-cock/<lang>/notices/login-detail.txt` | 認証済みの `USER_NAME`、`PREVIOUS_LOGIN`、`CURRENT_LOGIN`、`MEMBER_LEVEL`、`HAS_UNREAD_MAIL` |
| NET-COCK転送 | `common/<lang>/notices/transfer-*.txt` | 転送処理が確定した結果に対応するファイルを使う。成功時は `TRANSFER_NUMBER`、`TRANSFER_BYTES`。このUIだけを変更するときは `ui/net-cock/<lang>/notices/` に同名ファイルを置く。 |
| WANI-BBS | `ui/wani-bbs/<lang>/menus/directory-prompt.txt` | `DIRECTORY_PATH` と `IS_READING`、`IS_PAGES`、`IS_DIRECTORY_INDEX`。入力待ちを同じ行に置くには末尾に改行を入れない。 |
| WANI-BBS管理 | `common/<lang>/menus/management.txt`、`common/<lang>/reports/management-line.txt`（各UIで上書き可。KTBBS・VS・NET-COCK等の認可済みレポートでも使用） | メニューは管理者・SIGOP向け。専用の `menus/admin.txt`・`menus/sigop.txt` も使用可能。認可済みの応答を `MANAGEMENT_LINE` に渡す。長い行を分割した場合は行末でのみ `MANAGEMENT_LINE_END` が有効になる。拒否・失敗の文言は `notices/management-denied.txt`・`notices/management-failed.txt`。 |
| RTBBS | `ui/rtbbs/<lang>/reports/download-{history,stats}-{heading,row}.txt`、`download-footer.txt` | `FILEHISTORY` は許可された履歴番号 `DOWNLOAD_SEQUENCE`、ファイル番号 `ITEM_ID`、取得者・日時・サイズ・プロトコルを描画する。`FILESTATS` は同じファイル番号と `ROW_DOWNLOADS` を使う。`LIST_NEXT` と `LIST_HAS_MORE` は次ページを表す。 |

### Editing the same screens in English

To change a single terminal UI, copy the relevant English file into the same path under the site directory. NET-COCK selects its receipt from the transfer result; displaying a receipt never completes a transfer. WANI-BBS passes its virtual path and reader mode to the prompt. Password and editor input have separate prompts. Management report values are treated as plain text. RTBBS history is restricted by the vault service; ordinary members can query counts for accessible files. Both reports use the existing `+` command to continue. RAW clients retain their wire format.

### WANI-BBSの索引とページ選択

`ui/wani-bbs/<lang>/lists/articles-heading.txt`、`article-row.txt`、`articles-footer.txt` は通常掲示板、ノート索引、ノート内のページ一覧で共用する。`LIST_IS_FLAT` と `HAS_LIST_PARENT` で表示を分ける。ノート内で利用者が入力する番号は `ROW_NUMBER`、保存された記事の番号は `ITEM_ID`、表紙の番号は `LIST_PARENT` である。本文の前の見出しは `reader/article-heading.txt`、続きがないときの案内は `reader/index-end.txt`、返信時の題名候補は `reader/reply-title.txt` で編集できる。

For a WANI-BBS notebook, keep `ROW_NUMBER` visible as the page selection key. `ITEM_ID` identifies the stored article and may differ from that key. Changing a caption or moving either number within a row preserves the underlying selection. Use `reader/traversal-end.txt` for end-of-tour messages and `reader/change-usage.txt` for retitle and withdrawal instructions.

### Password prompts, signatures and board access reports

WANI-BBS and NET-COCK use notices/password-current.txt, password-new.txt and password-confirm.txt during password changes. Credential prompts receive the UI, language and terminal width only. WANI-BBS signature status and insertion notices are separate from the stored signature text. NET-COCK TOPIC rows use lists/topic-row.txt. RTBBS reports/board-access-heading.txt and board-access-row.txt receive the authorized page only. ROW_NUMBER is the log sequence, ITEM_ID the article, ROW_PARENT_ID the member and ROW_ACTIVE identifies a post. In notices/file-copied.txt, ROW_PARENT_ID is the source file and ITEM_ID is the new file.

局独自の文言は表示リソースの ui/<UI>/<言語>/ 以下に同名ファイルを置いて設定する。パスワード変更の入力画面では会員名・入力値を展開しない。BOARDACCESSの閲覧権限とコピー元・先の操作権限は従来どおりCoreで確認する。

### KTBBS and BIG-Model prompts

Under ui/ktbbs/<language>/menus/, enter.txt describes the writing submenu and enter-prompt.txt is its input prompt. article-board.txt selects the board. transfer-direction.txt describes the upload/download choice. Within each UI, extensions.txt and extensions-prompt.txt control the extension screen reached with KTBBS ! or BIG-Model +. The board ACL, keys and return destination remain in the existing command handlers.

BIG-Model uses menus/telegram-destination.txt and telegram-text.txt for its two input steps. The numbers in lists/peer-row.txt correspond to this session’s selectable recipients. lists/subscription-row.txt displays one authorized exploration target using ITEM_ID and ITEM_TITLE. menus/news-date.txt prompts for the baseline. Replace these files in the local display directory and restart to apply.

KTBBSの書き込みメニュー・下位プロンプトやBIG-Modelの電報・探索表は局独自ディレクトリで同じ相対パスに置いて変更する。大文字・小文字や記号を含む既存の操作キーと、選択に使う番号は案内に残す。

### Native lower menus and prompts

Stock and local resources share the same UI and language paths. Use the existing command keys when editing the labels in a framed panel. The first line is its heading. The following lines contain one or two key/label pairs separated by a tilde. A single hyphen leaves a gap. KTBBS starts a group with a hyphen key and group label. Conditional text may use boolean flags. Member names and other runtime strings cannot provide panel cells. The site may also supply a free-form menu at the same scope.

RTBBS uses prompts/rt-location.txt for the normal command line. PROMPT_AREA, PROMPT_USER, PROMPT_BOARD_ID, PROMPT_BOARD_NAME and PROMPT_ARTICLE_ID describe the current session. HAS_PROMPT_USER and HAS_PROMPT_BOARD control the optional fields. Registration, search, new post, reply and password input each select a separate template. Credential prompts have no member or location context.
