# 設定ファイルと配布設定値

全rc.conf変数とLinuxの対応は[FreeBSD・Linux設定対応表](configuration-os-map.md)を参照してください。

<a id="config-reference"></a>

設定を変える前に、実際の起動引数・実行ユーザー・保存先を確認します。FreeBSDはOS起動時と手動起動時の両方で、配布 `liner_notes.conf` の値より `/etc/rc.conf` やサービス固有の `rc.conf.d/liner_notes` の指定を優先します。LinuxのLINER_NOTES_OPTIONSはsystemdの環境値であり、シェルのコマンド置換は使えません。オプションは本体のポート番号より前へ置きます。

値が必要な起動オプションは、その直後の引数を値として使います。値を省くと次のオプションが値として扱われることがあります。起動時にエラーが出たら、表示された項目とその直前の指定を確認してください。`--check-display-resources` は表示資源の確認が済むと終了します。掲示板データや待受ポートの確認には、別途通常起動時のログを使ってください。

事前検査には `--display-dir` と `--display-local-dir` の少なくとも一方を指定し、ポート番号を付けません。
通常起動時に標準の表示だけで復旧できる場合でも、事前検査は指定した構成をそのまま検査します。
局固有の表示資源の読み込みや指定言語の確認に失敗すると終了値は 2 です。
成功時は `display resources: OK` を表示して終了値 0 で終了します。

For `--check-display-resources`, supply at least one of `--display-dir` and
`--display-local-dir` and omit the port. The check validates the requested
configuration even when normal startup could recover using standard resources.
A catalog load failure or an unregistered language returns 2. Success prints
`display resources: OK` and returns 0.

たとえば `zh-Hant-TW` だけを追加登録すると、欠けた画面を `zh-Hant`、`zh`、英語の順で探します。
このとき `LANG zh-Hant` で選択するには `zh-Hant` 自体の登録が必要です。
通常起動時に指定の表示資源を読み込めず復旧する場合に限り、指定言語を選べなければ
選択可能な親言語、最後に英語を使います。不正な形式の言語タグは復旧対象外です。

Registering `zh-Hant-TW` lets missing screens inherit from `zh-Hant`, then `zh`,
then English. Register `zh-Hant` separately to select it with `LANG`.
Only startup recovery after a catalog load failure can substitute a selectable
parent or English for an unavailable default language. Malformed tags still fail.

以下は0.78リリース候補の設定例です。**設定例の値と、省略時にコードが採用する既定値は別**の場合があります。パス・ホスト名・会員番号・共有IDを実環境へ置き換えます。秘密情報を公開ファイルへ入れないでください。

## 局共通のログインID

既定の `free` は本人がIDを指定します。全端末UIとWebで同じ設定・会員を使い、UIの選択や方式の変更では既存会員を改名しません。変更前に起動設定と会員データをバックアップし、テスト局で[入会と再ログイン](accounts.md)を確認してからサービス再起動で反映します。

FreeBSD の `/etc/rc.conf` での例です。

```sh
liner_notes_id_mode="auto"
liner_notes_id_prefix="ln"
liner_notes_id_digits="5"
```

Linux はサービスが読む環境ファイルの既存 `LINER_NOTES_OPTIONS` のポート番号より前に `--id-mode auto --id-prefix ln --id-digits 5` を加えます。Solaris は `/etc/liner-notes/solaris.json` の `arguments` 配列の同じ位置に `"--id-mode", "auto", "--id-prefix", "ln", "--id-digits", "5"` を入れます。[SMF設定検査](install-solaris.md)も行ってください。重複するオプションは置き換えます。

先頭の識別子は英小文字・数字・`_`・`-` の24文字以内です。桁数は1〜8桁の最小幅で、5なら `ln00001` から始まり、`ln99999` の次は `ln100000` です。初回のみ別名にするには空の会員データで `liner_notes_id_first="operator"` または `--id-first operator` を指定します。管理権限は別途設定します。この場合、次の候補は `ln00002` です。

承認待ち・退会済みの番号も数え、使用済みの名前を飛ばします。欠番は生じ得ます。会員数の上限は999999件で局の制限が優先します。受付方式（`--registration open|approval|closed`）と詳細申請（`--registration-form detailed`）は採番と独立しています。自由IDに戻すときは `free` に戻し、既存の会員データを維持します。

例えば登録履歴が2件あり、以前の自由ID `ln00003` が退会済みなら、接頭辞 `ln`、最小幅5桁の次の候補は `ln00004` です。申請中の会員は、再起動後も承認されるまでログインできません。

With two accounts on record, a retired login named `ln00003` still reserves that name. Automatic numbering with the prefix `ln` and five digits will try `ln00004` next. Pending applications still require approval after a restart.

本体の起動引数で自動採番を選び、接頭辞と桁数を省略すると、接頭辞は `u`、桁数は6です。`--id-digits` には `1` から `8` までの数字を1文字で指定します。`05` のような指定はできません。

When automatic IDs are enabled without explicit format options, the runtime uses the prefix `u` and a minimum width of six digits. Supply a single digit from `1` through `8` for `--id-digits`. Use `5` instead of `05`.

起動引数の例では `--registration approval --registration-form detailed --id-mode auto` で詳細申請・承認制・自動採番を組み合わせます。値は小文字で正確に指定します。指定順に検査するため、誤った値の後に正しい値を追加しても起動できません。誤った指定を修正してください。

For detailed applications with approval and automatic IDs, use `--registration approval --registration-form detailed --id-mode auto`. Values are case-sensitive. Startup stops at the first invalid value. Correct the original option instead of appending a second one.

## 日時・外部文書・機能選択

本体のtimezone既定はUTC、設定例でAsia/Tokyoを選択できます。日付検索は設定TZの午前0時、時間帯挨拶と誕生日もそのTZです。Webの時間帯メッセージはweb.timezone（既定Asia/Tokyo）で独立します。保存の時刻値をローカル時刻に書き換える操作ではありません。

従来の接続用banner.txt、welcome.txt、systemnews.txt、birthday.txt、greeting-00.txt〜greeting-23.txt、sysinfo.txt、goodbye.txtはUTF-8の外部ファイルです。欠落・空のバナーは通常起動を妨げません。時間帯挨拶は現在時刻以前で直近の非空ファイルを日付をまたいで選び、全て空なら表示しません。ログイン用文書は1ファイル4096バイトまでで本体再起動時に読み直します。

従来の `--menu-dir` は日英の主メニューをそれぞれ4096バイトまで読み込みます。下位メニュー（例 `board-ja.txt`）を省略すると、作業ディレクトリの `menus/` に同名のファイルがあればそちらを使います。従来の `--help-dir` は1項目16384バイトまでです。メニューとHELPに空のファイルやBOMだけのファイルを置くと読み込みに失敗します。

バナー・歓迎・ニュース・誕生日・切断・局案内には、配布ツリーの `common/ja/` と `common/en/` に同名の標準テンプレートがあります。明示した `--display-local-dir`・`--display-dir` の解決規則を先に適用し、該当する定義がなければ従来の局ファイル、そのファイルがなければ配布標準を使います。従来ファイルのマクロ記号はそのまま表示します。空のバナー・歓迎・ニュース・切断ファイルは表示を抑止し、空の誕生日・局案内ファイルは標準表示を選びます。誕生日の祝辞は該当会員のログイン時だけ表示します。

従来の `welcome.txt`・`systemnews.txt`・`birthday.txt` を空にするときは0バイトで保存してください。UTF-8のBOMだけが残るとこの3ファイルは読み込みに失敗します。従来の `banner.txt` はBOMだけでも空として扱います。

Save empty legacy welcome, news and birthday files as zero bytes. A file containing only a UTF-8 BOM fails to load for these three messages. The legacy banner treats a BOM alone as empty.

**自動検出した標準画面の適用範囲**

標準画面を自動検出する場合、共通ファイルがあっても、その案内を使うUIだけが読み込みます。例えば個人用ファイルの使用量はMMM・MASHに適用されます。対象UIに専用の定義があればそちらが優先され、定義がないときだけ共通ファイルで補われます。専用の定義に誤りがあると読み込みに失敗するので、表示を変更するときは `--display-dir` と `--display-local-dir` を実際の配置に合わせて `--check-display-resources` で確認してください。

**RTBBSの時間帯別挨拶**

ログイン後、ニュースに続いて局の時刻（`--timezone`）に合う挨拶を1件表示します。`--display-dir` に配布標準を指定すると、日本語・英語ともに06時から朝、12時から昼、18時から翌朝06時まで夜の挨拶になります。

局独自の時間割を使うには、`--display-local-dir` で指定したディレクトリに、表示を切り替える時刻ごとにファイルを置きます。たとえば次の2件を置くと、昼も朝の挨拶が続きます。

| ファイル | 本文の例 | 表示する時間帯 |
|---|---|---|
| `common/ja/greeting-07.txt` | `おはようございます、${USER_NAME} さん。` | 07時から19時台 |
| `common/ja/greeting-20.txt` | `こんばんは、${USER_NAME} さん。` | 20時から翌朝06時台 |

1件だけなら終日その挨拶です。RTBBS専用の `ui/rtbbs/ja/` に時間割があれば共通の時間割より優先します。英語は `ja` を `en` に置き換えます。変更後は `--check-display-resources` で検査し、本体を再起動してください。

表示幅を指定するには、たとえば `${USER_NAME:L12}` と書きます。幅は端末上の1〜240桁です。
`L` は左寄せ、`R` は右寄せ、`C` は中央寄せです。幅を超える文字列は表示可能な部分まで切り詰めます。
数値は指定幅を超えても桁を落としません。ゼロ埋めは数値専用です。非表示の分岐も書式検査の対象です。

テンプレート自体はUTF-8で保存してください。文字の途中で切れたファイルは検査に失敗します。
一方、会員名などの差し込み値に不正なバイトがあれば、表示時に `?` で置き換えます。
この置換で会員情報は書き換わりません。

時刻は `00` から `23` の2桁です。空またはBOMだけのファイルは飛ばします。指定先の時間割が言語フォールバックでも見つからない場合は、従来の `--login-text-dir` の挨拶をそのまま使います。表示ディレクトリを指定しない局では、これまでどおり従来の挨拶がなければ何も表示しません。

RTBBSの記事と未保存プレビューは、各言語の `ui/rtbbs/<言語>/reader/` にある `article-heading.txt`・`article-actions.txt`、`preview-heading.txt`・`preview-actions.txt` で本文の前後を編集できます。本文は自動で挿入されます。一覧末尾の `lists/actions-*.txt` では `@IF LIST_HAS_MORE@…@ENDIF@` で次ページがある場合だけ操作を案内できます。権限案内の `guides/role-admin.txt` と下書き操作の `editor/draft-guide.txt` も同じ優先順位で上書きできます。

メニューはmenus、操作HELPはhelp/ja・help/enです。独自変更を保持して.sampleと比較します。WebのメッセージJSON・テンプレートは別設定で、[Web構成](web-server.md)を参照してください。

チャット・メール・保管庫などの機能単位の無効化、登録方式、接続時間、記事件数は起動設定に従います。disabled機能をWebが独自に許可することはありません。設定値0の意味は項目ごとに異なるため、[上限](limits.md)を確認してください。


## FreeBSDサービス設定

```text
# Shell configuration, loaded before rc.conf; only administrators may edit.
# Keep the service disabled until its data and administrator account are ready.
liner_notes_enable="NO"
# Working directory defaults to liner_notes_data_dir.
liner_notes_program="/usr/local/sbin/liner-notes"
liner_notes_data_dir="/var/db/liner-notes"
liner_notes_run_user="liner_notes"
liner_notes_menu_dir="/usr/local/share/liner-notes/menus"
liner_notes_help_dir="/usr/local/share/liner-notes/help"
liner_notes_banner="/usr/local/share/liner-notes/banner.txt"
liner_notes_bind="127.0.0.1"
liner_notes_port="2222"
liner_notes_language="ja"
liner_notes_registration="open"
liner_notes_id_mode="free"
liner_notes_registration_form="simple"
# Set after registering the first BBS account (one numeric member ID per line):
# liner_notes_admins="/usr/local/etc/liner-notes/admins.conf"
# Initialize this vault as liner_notes before enabling it:
# liner_notes_vault_dir="/var/db/liner-notes/vault"
# Requires a verified lrzsz engine and a private spool owned by liner_notes:
# liner_notes_zmodem_helper="/usr/local/bin/liner-notes-zmodem"

# Optional native games; leave unset to disable.
# liner_notes_doors="/usr/local/etc/liner-notes/doors.conf"
# Optional shared-board connector account allowlist (board ID and member ID):
# liner_notes_link_accounts="/usr/local/etc/liner-notes/link-accounts.conf"

# rc.conf may override these; derived log filenames follow liner_notes_log_dir.
liner_notes_log_dir="/var/log/liner-notes"
# liner_notes_logfile="/var/log/liner-notes/daemon.log"
# liner_notes_user_log="/var/log/liner-notes/user.log"
# liner_notes_chat_log="/var/log/liner-notes/chat.log"
liner_notes_pidfile="/var/run/liner-notes.pid"
liner_notes_child_pidfile="/var/run/liner-notes.child.pid"

# Authoritative SQLite. Existing installations: stop and use db-migrate first.
# Explicit opt-in avoids silently changing an existing installation.
# liner_notes_database="/var/db/liner-notes/liner.sqlite"
liner_notes_timezone="UTC"
liner_notes_limits="/usr/local/etc/liner-notes/limits.conf"
liner_notes_sysinfo="/usr/local/share/liner-notes/sysinfo.txt"
liner_notes_goodbye="/usr/local/share/liner-notes/goodbye.txt"

# Optional RTBBS member policy; saved private profile settings are retained.
liner_notes_rtbbs_member_policy="NO"
liner_notes_id_prefix="u"
liner_notes_id_digits="6"
# liner_notes_id_first="sysop"
liner_notes_login_text_dir="/usr/local/share/liner-notes"

# Optional for a NEW instance only. Existing schema-1 databases are not converted.
# liner_notes_database="/var/db/liner-notes/liner.sqlite"
# liner_notes_database_mode="structured"
```


## FreeBSD rc.conf追加例

```text
# Copy the required settings to /etc/rc.conf. Paths must be absolute.
liner_notes_enable="YES"
liner_notes_home="/usr/local/libexec/liner-notes"
liner_notes_run_user="liner_notes"
liner_notes_data_dir="/var/db/liner_notes"
liner_notes_bind="127.0.0.1"
liner_notes_port="2222"
liner_notes_language="ja"

# Override to retain existing data in a different directory.
# liner_notes_board="/absolute/path/notes.dat"
# liner_notes_members="/absolute/path/members.dat"
# liner_notes_menu_dir="/absolute/path/menus"
# liner_notes_admins="/absolute/path/admins.conf"
# liner_notes_catalog="/absolute/path/boards.conf"

# Defaults: /var/run/liner_notes.pid, /var/run/liner_notes.child.pid,
# /var/log/liner_notes.log. The daemon supervisor owns the PID files and log.
# liner_notes_pidfile="/var/run/liner_notes.pid"
# liner_notes_child_pidfile="/var/run/liner_notes.child.pid"
# liner_notes_logfile="/var/log/liner_notes.log"

# Optional initialized, independent file vault directory:
# liner_notes_vault_dir="/var/db/liner_notes-vault"

# Optional configured ZMODEM launcher (requires vault_dir and lrzsz):
# liner_notes_zmodem_helper="/usr/local/libexec/liner-notes/zmodem-helper"

# open, approval, closed
liner_notes_registration="open"
# YES or NO; chat includes private talk
liner_notes_chat="YES"
liner_notes_mail="YES"
liner_notes_vault="YES"

# cumulative quotas; 0 means no configured quota.
liner_notes_max_articles="0"
liner_notes_max_mail="0"
liner_notes_max_user_posts="0"
# Optional UTF-8 banner; missing/empty is allowed.
liner_notes_banner="/usr/local/libexec/liner-notes/banner.txt"

# Gather: retained messages (0 disables); chat log: blank uses members file + .chatlog, - disables.
liner_notes_gather_count="16"
liner_notes_chat_log=""

# Empty: MEMBERS_FILE.userlog (or BOARD_FILE.userlog without members). -: disable.
liner_notes_user_log=""

# Seconds without input; 0 disables. Transfers use their own timeout.
liner_notes_idle_seconds="600" # global admins are exempt

# default HELP is home/help; set a complete custom tree if desired.
# liner_notes_help_dir="/absolute/path/help"
liner_notes_userlog_keep="1000"
liner_notes_userlog_public="NO"
liner_notes_time_warning="60"
liner_notes_time_grace="30"
# Seconds per TCP connection at the current level; 0 means unlimited.
liner_notes_level0_seconds="0"
liner_notes_level1_seconds="0"
liner_notes_level2_seconds="0"
liner_notes_level3_seconds="0"
liner_notes_level4_seconds="0"
liner_notes_level5_seconds="0"

# free|auto login IDs and simple|detailed application form.
liner_notes_id_mode="free"
liner_notes_registration_form="simple"

# Optional native games; leave unset to disable.
# liner_notes_doors="/usr/local/etc/liner-notes/doors.conf"

# Optional RTBBS member policy; saved private profile settings are retained.
liner_notes_rtbbs_member_policy="NO"
liner_notes_id_prefix="u"
liner_notes_id_digits="6"
# liner_notes_id_first="sysop"
liner_notes_login_text_dir="/usr/local/share/liner-notes"

# Optional for a NEW instance only. Existing schema-1 databases are not converted.
# liner_notes_database="/var/db/liner-notes/liner.sqlite"
# liner_notes_database_mode="structured"
```


## 実行時上限

```text
# Operational quotas. Existing records remain readable when a quota is lowered.
# Zero is invalid for these resource limits; article/mail quotas use separate flags.
members=999999
boards=1024
input_bytes=4096
body_bytes=262144
file_bytes=1073741824
batch_files=16
batch_bytes=17179869184
connections=128
transfers=24
```

同時接続数が「connections」に達すると、新しい接続だけを閉じます。
既存の利用者はそのまま操作できます。空きができたら、もう一度接続してください。

At the `connections` limit the server closes new connections.
Current users can continue working. Reconnect when a slot becomes available.

「file_bytes」は保管庫への取り込み、複製、アップロード開始時の1ファイルの上限です。
値を下げても既存ファイルの情報は参照できます。一括選択の件数は「batch_files」で制限します。
ワイルドカードでまとめて選ぶときは、1ファイルの上限と合計容量「batch_bytes」も確認します。
上限と同じ値は有効です。いずれかを超えると、その検索の一部だけを選択することはありません。

The file_bytes limit applies to imports, copies and new uploads. Lowering it
keeps existing file details available. The batch_files limit caps the number
of selected files. Wildcard matches also check each file and the batch_bytes
total. Exact limits are allowed. An over-limit match returns no partial list.


## 保管庫・添付quota

保管庫ごとの `limits.conf` では、コメントの `#` を行頭に置きます。空行は無視します。コメントを含め、改行を除く本文は LF の場合に1行158バイト以内に収めてください。長すぎる行や同じ項目の重複があると保管庫を開けません。

`max_files` は次に発行できるファイル番号の上限です。欠番は詰めません。索引にない番号付きの `.bin` や `.part` も採番に影響するので、空き件数だけで判断しないでください。ファイル名の数字は最低8桁で、9桁以上の番号もそのまま使います。

```text
# Copy to PUBLIC_VAULT/limits.conf and/or MEMBERS_FILE.mailfiles/limits.conf.
# Read at store open; restart the BBS after changes. Omitted keys use defaults.
# disables that quota. IDs still have a format ceiling of 2147483646.
max_files=2000
max_events=10000
max_bytes=17179869184
```


<a id="board-acl"></a>
## ボードACL

`all`（ゲスト閲覧可）、`member`（会員）、`none`（拒否）、`u2,u5`（最大32会員ID）、`l3`（レベル3以上）、`l2+g1+g4`（レベル2以上かつグループ1と4）を指定します。グループは1〜100。ゲスト投稿は別途BOARDGUEST ONが必要です。保管庫はallでも会員向けです。親閲覧条件を満たしてから対象の投稿・登録条件を確認します。

オンライン変更は元のcatalog設定より優先されます。元ファイルの編集だけでオンライン設定を戻さず、BOARDINFO / FILEBOARDINFOとオンライン変更命令で確認・修正します。

例えば、親の保管庫の閲覧条件が `g32+g33`、子が `g100` の場合、一般会員が子を開くにはグループ32・33・100のすべてに所属している必要があります。親にパスワードを設定したときは親の解錠も必要です。メニューの表示順を変更しても、その位置に移った別の保管庫に解錠状態が引き継がれることはありません。

For example, if a parent vault requires `g32+g33` and its child requires `g100`, an ordinary member needs all three groups to read the child. A password on the parent also requires unlocking it. Changing the menu order does not transfer access to a different vault.


```text
# UTF-8 without BOM. id|parent|read|write|title
# Named permissions must reference accounts already registered: u1 or u1,u2.
1|0|all|member|General
2|1|member|member|Members
3|2|all|member|Projects
4|1|all|none|Announcements
5|1|none|none|Private (configure after registration)

# Optional sixth field: id|parent|read|write|title|description (UTF-8, max 320 bytes)
# 1|0|all|member|General|Welcome. Use HELP for command information.
```


## Door

```text
# id|minimum-level|seconds|absolute-executable|absolute-work-directory|title
# 1|0|600|/usr/local/libexec/liner-notes/scripts/door_guess.py|/var/db/liner_notes/games|Number guessing
```


## Web

```toml
[web]
listen = "127.0.0.1"
port = 8088
origin = "https://bbs.example.org"
base_path = "/notes/"
secure_cookies = true
max_sessions = 64
browser_idle_seconds = 1800
messages = "messages"
templates = "templates"
timezone = "Asia/Tokyo"
# A private directory owned by the Web service account; never under the document root.
spool = "/var/db/liner-notes-web/spool"
max_upload_bytes = 1073741824
max_spool_bytes = 17179869184
# Optional, administrator-only local link management. Grant this Web account
# access to the link daemon's control socket group, not its private keys/DB.
# link_control_socket = "/run/liner-notes-link/control.sock"

[bbs]
host = "127.0.0.1"
port = 23
telnet = true
timeout = 30
# Final hash verification may take longer on slower storage.
transfer_timeout = 120
```


## 共有リンク

```toml
# Replace sample identities and boards; no service is enabled on installation.
[node]
identity = "/var/db/liner-notes-link/identity"
database = "/var/db/liner-notes-link/link.sqlite"
listen = "127.0.0.1"
port = 9044
interval = 5
# Protocol 2 peers only. The pinned signing identity stays unchanged.
rotate_tls = true
scan_budget = 512
pull_batches = 64
# Optional local management socket; directory/group permissions limit access.
# control_socket = "/var/run/liner-notes-link/control.sock"
max_events = 1000000
max_bytes = 1073741824

[bbs]
host = "127.0.0.1"
port = 23
login = "bbslink"
password_file = "/var/db/liner-notes-link/bbs-password"

[[boards]]
id = "0000000000000000000000000000000000000000000000000000000000000001"
local = 2

# Every origin (including nodes reached through a relay) needs explicit trust.
[[origins]]
certificate = "/usr/local/etc/liner-notes/link-peers/peer.crt"
boards = ["0000000000000000000000000000000000000000000000000000000000000001"]

# Only direct neighbors need endpoint entries; certificates are public.
[[peers]]
certificate = "/usr/local/etc/liner-notes/link-peers/peer.crt"
host = "192.0.2.1"
port = 9044
boards = ["0000000000000000000000000000000000000000000000000000000000000001"]
```


## リンク専用会員

```text
# LOCAL_BOARD_ID CONNECTOR_MEMBER_ID
# Registered non-administrator account; no implicit parent-board permission.
# Enable explicitly with --link-accounts FILE / liner_notes_link_accounts.
# 10
```


## Linux環境

```text
# systemd EnvironmentFile syntax; this is not a shell script.
# Keep the listener on localhost until the first administrator is configured.
# Edit the complete options string. Options must precede PORT and data paths.
LINER_NOTES_OPTIONS="--telnet --menu --lang ja --bind 127.0.0.1 --timezone Asia/Tokyo --limits /etc/liner-notes/limits.conf --menu-dir @PREFIX@/share/liner-notes/menus --help-dir @PREFIX@/share/liner-notes/help --banner @PREFIX@/share/liner-notes/banner.txt --login-text-dir @PREFIX@/share/liner-notes --sysinfo @PREFIX@/share/liner-notes/sysinfo.txt --goodbye @PREFIX@/share/liner-notes/goodbye.txt --database /var/lib/liner-notes/liner.sqlite --user-log /var/log/liner-notes/user.log --chat-log /var/log/liner-notes/chat.log 2222 /var/lib/liner-notes/notes.dat /var/lib/liner-notes/members.dat"
# Enable transfers only after initializing the vault and verifying real resume.
# LINER_NOTES_LRZ=/usr/local/bin/lrz
# LINER_NOTES_LSZ=/usr/local/bin/lsz
# LINER_NOTES_RESUME_RECEIPT=/var/lib/liner-notes/lrz-resume.json
# Optional shared boards: add --link-accounts /etc/liner-notes/link-accounts.conf
# before the port in LINER_NOTES_OPTIONS. See BBS_LINKS.md; disabled by default.
```


### 操作結果と下位画面の変更

局固有の表示ディレクトリに、変更する言語と画面に対応するファイルを作成します。例えばVSの英語の操作説明は `ui/vs/en/help/ui-commands.txt`、UI選択の共通見出しは `common/ja/menus/ui-selection.txt` です。見出しでは `${UI_NAME}`、`${UI_POLICY}`、`${DEFAULT_UI}` を利用できます。

MMMの枠付き画面の項目は例えば `ui/mmm/ja/panels/mail.txt` で編集します。1行目は見出し、以降は `キー~説明` の1組または2組です。2列の例は `inbox~受信一覧~send USER~新規送信` です。単独の `-` は項目グループを区切ります。細い端末用のメール画面は `mail-compact.txt` を使います。項目の表示条件には `@IF IS_ADMIN@` などを指定できます。会員名や自由入力を参照する変数はこの形式には使用できません。

記事や電報を局の書式で表示する場合は、次のファイルを局固有ディレクトリに置きます。言語ごとに ja または en を選びます。

| 画面 | 局固有ファイルの例 | 利用できる値 |
| --- | --- | --- |
| WWIVの記事本文ヘッダー | ui/wwiv/ja/reader/article-header.txt | READ_SCOPE_BOARD、ITEM_ID、ROW_AUTHOR、ITEM_TITLE |
| VSの新着巡回開始 | ui/vs/ja/notices/scan-start.txt | CURRENT_BOARD、連続巡回中に真になる SCAN_AUTOMATIC |
| 絵理香K版の電報受信 | ui/erika-k/ja/notices/incoming-telegram.txt | PEER_CONNECTION、PEER_NAME、TELEGRAM_TEXT。@BELL@ は受信者がベルを有効にしたときだけ鳴ります |

チャットを使うMMM系UIでは、共通の chat/ 以下にある wire-in.txt（電報受信）、wire-out.txt（送信控え）、sysop-call.txt、speech.txt、joined.txt、left.txt を局用に編集できます。PEER_CONNECTION、PEER_NAME、PEER_LOGIN は相手の情報、TELEGRAM_TEXT は電文または発言です。絵理香K版の受信電報には上表の専用ファイルを使います。

VSでは reader/article-header.txt に記事番号・投稿者・題名を、lists/news-target.txt に巡回対象の番号・名前を渡します。notices/news-order-saved.txt の IS_RELATED は関連記事順、notices/news-pointer.txt の SEQUENCE_AT は巡回位置、lists/batch-file.txt の ROW_TRANSFER_DONE はそのファイルの転送完了を表します。

RTBBSの詳細入会フォームは prompts/registration-field.txt の ITEM_TITLE に項目名を渡します。設定画面の D は menus/settings-summary.txt を表示します。LANGUAGE、LINE_EDITOR、MENU_MODE、PAGER_ENABLED、TERM_COLUMNS、TERM_ROWS、REPORT_TIMEZONE、TRANSFER_PROTOCOL、EDITOR_NUMBERS で現在の設定を表示できます。

RTBBS の GATHER 編集案内、ファイル変更結果、SIGOP 割当行、一括コピー完了通知は、局固有の `ui/rtbbs/<言語>/messages.txt` で変更できます。例えば `GUIDE_RT_GATHER_EDIT` が入力開始、`GUIDE_RT_GATHER_INVALID` が入力エラー、`GUIDE_RT_FILE_DESCRIPTION` が説明変更の結果です。会員一覧と個別照会は `reports/member-row.txt` を共有します。`reports/audit-{heading,row,footer}.txt` は管理操作履歴、`reports/role-{admin,member,guest}.txt` は `ADMIN` の案内です。履歴には許可された行だけが渡されます。

WWIVと絵理香K版は、各UIの言語ディレクトリにある reports/usertable-row.txt で接続履歴の1行を設定します。WWIVの L は当日の接続時刻（REPORT_DATE）、会員番号（REPORT_MEMBER）、接続方式（REPORT_TRANSPORT）、接続秒数（REPORT_SECONDS）を表示します。絵理香K版の V は回線番号（REPORT_CONNECTION）、接続・終了日時（REPORT_DATE、REPORT_LOGOUT）、接続方式を表示します。接続中は REPORT_ONLINE が真になり、終了日時の標準表示は「-」です。ログイン時の前回アクセスは notices/previous-access.txt の PREVIOUS_LOGIN、局のお知らせは systemnews.txt で変更できます。

RTBBS の局別設定では、各言語の `ui/rtbbs/<言語>/chat/` に `wire-in.txt`（私信受信）、`wire-out.txt`（送信控え）、`sysop-call.txt`、`speech.txt`、`joined.txt`、`left.txt` を置けます。相手の回線番号・名前・ログイン名は `PEER_CONNECTION`、`PEER_NAME`、`PEER_LOGIN`、本文は `TELEGRAM_TEXT` です。受信設定とミュート一覧は `private-reception.txt`、`muted.txt`、`settings-end.txt` で編集できます。呼び出し・強制退出の結果は `call-result.txt` と `removal-result.txt` の `LIST_ROW_COUNT` が対象接続数です。メモ入力は `memo-prompt.txt`、相手切断時の通知は言語別 `messages.txt` の `GUIDE_RT_TALK_GONE` で設定できます。

RTBBS の標準起動でも、局別の `ui/rtbbs/<言語>/menus/` に同名ファイルを置くと入力案内を変更できます。記事編集は `article-edit.txt`、`article-owner.txt`、`article-title.txt`、取消確認は `article-withdraw.txt`、切断確認は `exit-confirm.txt` です。新着の日付入力は掲示板の `news-date.txt` とメールの `mail-date.txt` で個別に設定できます。設定の停止行数は `page-rows.txt`、設定の `2` とメインの `X` の案内は言語別 `messages.txt` の `GUIDE_RT_ESC_GUIDE` と `GUIDE_RT_GATEWAY_GUIDE` です。

RTBBS のページ停止時に表示する Enter・Q・OFF の案内は `menus/article-more.txt` です。一覧や編集中のプレビューでも同じファイルを使います。

RTBBS メインの `V` は `notices/runtime-version.txt` の `ITEM_TITLE` に本体の版名を渡します。ラインエディタの `E1` などで置き換え前に表示する行は `editor/existing-line.txt` の `ROW_NUMBER` と `ROW_DESCRIPTION` で編集できます。行本文や電文内のマクロ記号は文字として表示します。

絵理香K版のボード選択直後の表示は `notices/board-selected.txt`、ASET の巡回対象一覧の各行は `lists/scan-order-row.txt` で設定します。どちらも `ITEM_ID` がボード番号、`ITEM_TITLE` がボード名です。

MMM系の共通表示には `notices/signed-in.txt`（会員名）、`notices/post-saved.txt`（保存した記事番号）、`notices/mail-suggested-title.txt`（題名候補）、`notices/protocol-selected.txt`（転送方式）、`menus/terminal-summary.txt`（言語と端末サイズ）があります。巡回基準の表示は `notices/scan-sequence.txt` で設定します。KTBBS は読書中の `#` の件数を `notices/visible-articles.txt`、メインの `Y` の版表示を `notices/runtime-version.txt` から読み込みます。

MMM・MASHの pfile が表示する使用量と上限は、共通の notices/personal-file-usage.txt の ITEM_SIZE と LIST_SIZE_LIMIT です。NET-COCKの VERSION とVSの I・_ は、各UIの notices/runtime-version.txt で表示を変更できます。ITEM_TITLE で実行中の本体の版名を表示できます。

MASH の `v` と `version`、WWIV の BBS メニューの `I` でも、各UIの `notices/runtime-version.txt` に `${ITEM_TITLE}` を指定します。WWIV は版名の後に `menus/terminal-summary.txt` で端末設定を表示します。

巡回対象のボードを表示する行は、BIG-Model、NET-COCK、WANI-BBS では `lists/subscription-row.txt`、VS では `lists/news-target.txt` で変更できます。UI・言語ごとのファイルに `${ITEM_ID}` と書くとボード番号、`${ITEM_TITLE}` と書くとボード名が表示されます。VS ではツリーで `*` を入力すると確認できます。

一行の操作結果は `messages.txt` に `GUIDE_識別子=表示文` の形式で記述します。配布ディレクトリの同じ言語のファイルから必要な行だけをコピーしてください。例えばWWIVの新着巡回対象を保存したときの文言は `ui/wwiv/ja/messages.txt` の `GUIDE_WWIV_SCAN_SAVED` です。変更後は表示リソースを検証し、本体を再起動して実際の画面を確認します。

## FreeBSD rc.dの省略時既定値

以下はサービス起動スクリプトの既定値です。配布設定ファイルやrc.confに値があればそれが優先されます。空欄は未指定です。`%%PREFIX%%` は通常 `/usr/local`、`%%DATADIR%%` は通常 `/usr/local/share/liner-notes` です。

| 変数 | 省略時の値 |
|---|---|
| `liner_notes_enable` | `NO` |
| `liner_notes_data_dir` | `/var/db/liner-notes` |
| `liner_notes_home` | `${liner_notes_data_dir}` |
| `liner_notes_program` | `%%PREFIX%%/sbin/liner-notes` |
| `liner_notes_menu_dir` | `%%DATADIR%%/menus` |
| `liner_notes_log_dir` | `/var/log/liner-notes` |
| `liner_notes_board` | `${liner_notes_data_dir}/notes.dat` |
| `liner_notes_members` | `${liner_notes_data_dir}/members.dat` |
| `liner_notes_run_user` | `liner_notes` |
| `liner_notes_bind` | `127.0.0.1` |
| `liner_notes_port` | `2222` |
| `liner_notes_language` | `ja` |
| `liner_notes_database` | 未指定 |
| `liner_notes_database_mode` | `blocks` |
| `liner_notes_limits` | 未指定 |
| `liner_notes_timezone` | `UTC` |
| `liner_notes_sysinfo` | `%%DATADIR%%/sysinfo.txt` |
| `liner_notes_goodbye` | `%%DATADIR%%/goodbye.txt` |
| `liner_notes_pidfile` | `/var/run/liner-notes.pid` |
| `liner_notes_child_pidfile` | `/var/run/liner-notes.child.pid` |
| `liner_notes_logfile` | `${liner_notes_log_dir}/daemon.log` |
| `liner_notes_doors` | 未指定 |
| `liner_notes_link_accounts` | 未指定 |
| `liner_notes_admins` | 未指定 |
| `liner_notes_catalog` | 未指定 |
| `liner_notes_vault_dir` | 未指定 |
| `liner_notes_zmodem_helper` | 未指定 |
| `liner_notes_registration` | `open` |
| `liner_notes_id_mode` | `free` |
| `liner_notes_id_prefix` | `u` |
| `liner_notes_id_digits` | `6` |
| `liner_notes_id_first` | 未指定 |
| `liner_notes_rtbbs_member_policy` | `NO` |
| `liner_notes_login_text_dir` | `%%DATADIR%%` |
| `liner_notes_registration_form` | `simple` |
| `liner_notes_max_articles` | `0` |
| `liner_notes_max_mail` | `0` |
| `liner_notes_max_user_posts` | `0` |
| `liner_notes_banner` | `%%DATADIR%%/banner.txt` |
| `liner_notes_chat` | `YES` |
| `liner_notes_mail` | `YES` |
| `liner_notes_vault` | `YES` |
| `liner_notes_help_dir` | `%%DATADIR%%/help` |
| `liner_notes_userlog_keep` | `1000` |
| `liner_notes_userlog_public` | `NO` |
| `liner_notes_time_warning` | `60` |
| `liner_notes_time_grace` | `30` |
| `liner_notes_level0_seconds` | `0` |
| `liner_notes_level1_seconds` | `0` |
| `liner_notes_level2_seconds` | `0` |
| `liner_notes_level3_seconds` | `0` |
| `liner_notes_level4_seconds` | `0` |
| `liner_notes_level5_seconds` | `0` |
| `liner_notes_idle_seconds` | `600` |
| `liner_notes_gather_count` | `16` |
| `liner_notes_chat_log` | `${liner_notes_log_dir}/chat.log` |
| `liner_notes_user_log` | `${liner_notes_log_dir}/user.log` |

## 本体の起動オプション一覧

`runtime [オプション] PORT [BOARD_FILE [MEMBERS_FILE [CATALOG_FILE]]]` の順です。`liner-notes` はインストール時の実行名です。全オプションはポートより前へ置きます。

ポートの後に指定できるファイルは最大3つです。ファイル数が多すぎる場合や待受先のIPv4アドレスに誤りがある場合は、局のデータベースを開く前に起動を中止します。

Up to three file arguments may follow the port. The server rejects excess arguments or an invalid IPv4 bind address before opening the site database.

`--admins`、`--link-accounts`、`--vault-dir` または内蔵SSHの待ち受けを使う局では、ポートに続けて掲示板ファイルと会員ファイルの両方を指定してください。カタログファイルを指定する場合はその後に置きます。

When using `--admins`, `--link-accounts`, `--vault-dir` or the built-in SSH listener, supply both the board file and the member file after the port. The optional catalog file comes last.

端末UIも起動引数で設定できます。端末UIの登録枠は16、識別子は最大31文字、許可一覧の上限はカンマを含め511バイトです。起動引数には導入済みの識別子を指定します。選択範囲は `--ui-policy FIXED|MEMBERS|ALL`、接続時の既定は `--ui-default NAME`、許可一覧は `--ui-allow NAME,...` です。例は `--ui-policy MEMBERS --ui-default rtbbs --ui-allow rtbbs,mmm,mash,ktbbs,big-model,wani-bbs,net-cock,vs,wwiv,erika-k`。[KTBBS風UI](personal-settings.md#ktbbs-ui)、[WANI-BBS風UI](personal-settings.md#wani-bbs-ui)、[NET-COCK風UI](personal-settings.md#net-cock-ui)、[VS風UI](personal-settings.md#vs-ui)、[WWIV風UI](ui-wwiv.md)、[絵理香K版風UI](ui-erika-k.md)を参照してください。

WANI-BBS風UIの対応版では `layout 掲示板番号 flat|mnotes|inherit` で表示形式を設定します。ボード管理権限が必要です。管理者は `layout default flat|mnotes` で局の既定値を変更できます。初期値はマルチノーツです。

`--admins`, `--banner`, `--bind`, `--chat-log`, `--database`, `--database-structured`, `--disable`, `--doors`, `--gather-count`, `--goodbye`, `--help-dir`, `--id-digits`, `--id-first`, `--id-mode`, `--id-prefix`, `--idle-seconds`, `--lang`, `--level-seconds`, `--limits`, `--link-accounts`, `--login-text-dir`, `--max-articles`, `--max-mail`, `--max-user-posts`, `--menu`, `--menu-dir`, `--registration`, `--registration-form`, `--rtbbs-member-policy`, `--sysinfo`, `--telnet`, `--time-grace`, `--time-warning`, `--timezone`, `--user-log`, `--userlog-keep`, `--userlog-public`, `--vault-dir`, `--zmodem-helper`

`--disable chat` / `--disable mail` / `--disable vault` は繰り返し指定できます。機能名は小文字で指定します。不正な値があると、その項目で起動処理が止まります。
メール添付のバイナリ転送開始を止めるには `--disable mail`、保管庫のバイナリ転送開始を止めるには `--disable vault` を指定します。
個人用のバイナリ転送開始はこの二つの設定に連動しません。いずれの場合も本人確認は必要です。

Use lowercase feature names with `--disable`. You can repeat the option. An invalid value stops startup at that option.

`--max-articles` / `--max-mail` / `--max-user-posts` は0でquotaなし。各値は0〜2147483646の十進数で指定します。先頭のゼロは使えます。符号や空白は含めません。`--idle-seconds` は0〜86400で0は無入力切断なし。`--level-seconds LEVEL:SECONDS` は0〜5のレベルごと、0秒は時間制限なし。警告と猶予は `--time-warning` / `--time-grace`。`--gather-count` は0〜1000で0は無効です。`--userlog-keep` の0は保持件数無制限。`--user-log -` / `--chat-log -` は該当ログを無効にします。

掲示板ファイルを指定して直接起動する場合、`--user-log` の省略時は会員ファイル名に
`.userlog` を付けます。会員ファイルがなければ掲示板ファイル名に付けます。
`--chat-log` の省略時は会員ファイル名に `.chatlog` を付けます。
会員ファイルの指定がない場合、チャットの保存先は自動では決まりません。
サービス設定からログ名が渡される場合はそちらが優先されます。
起動時にログを開けない場合は、元ファイルを保全してからパス、権限、他のプロセスによる使用状況を確認してください。

When starting with a board file, the default user log is the member filename plus
`.userlog`, or the board filename plus `.userlog` if no member file was specified.
Only a member filename supplies a default chat log (`.chatlog`). Explicit log paths
from the service take precedence. If a log fails to open, preserve it and check
the path, permissions and whether another process holds the file.

サーバーが処理結果を待つ間とバイナリ転送・ZMODEM転送中は、無入力による切断を保留します。会員レベル別の接続時間制限は延長されません。

While a server request is pending or a binary or ZMODEM transfer is active, the idle timeout is suspended. The session time limit for the member’s level still applies.

Doorの利用中、転送中、パスワードなどの秘密入力中は接続時間の警告と猶予の案内が表示されません。案内が出なくても、猶予が終わると切断されます。

Session warnings and grace notices are suppressed during a Door session, a transfer or a secret prompt. The connection still closes when the grace period ends.

大量の出力を受け取る間、サーバーは新しい入力の読み取りを一時的に控えます。端末側で受信を止めている場合は、コマンドを繰り返す前に受信を再開してください。

The server may pause new input while output is queued. If you paused reception on your terminal, resume it before repeating a command.

無入力とレベル別の時間には、それぞれ0〜86400秒を指定できます。例えば
`--idle-seconds 600 --level-seconds 5:86400` は無入力10分、レベル5の接続時間24時間です。
どちらかを0にしても、もう一方の制限は変わりません。

Both limits accept 0 to 86400 seconds. For example, `--idle-seconds 600 --level-seconds 5:86400`
sets a ten-minute idle timeout and a 24-hour session limit for level 5.
Setting either value to zero disables only that limit.

本体を直接起動する場合、記事・メール・会員別投稿の件数上限は0〜2147483646、
時間警告・猶予とUSERLOG保持は0〜1000000の半角数字で指定します。
符号や空白は付けません。引数の読み取りは最初の不正な指定で止まります。
同じ項目を後で正しい値に指定し直しても、その前のエラーは取り消せません。

サービススクリプトと本体の両方の値検査に従います。FreeBSD rc.d経由の時間警告・猶予は86400秒以内、USERLOG保持は本体が1000000件以内、Gatherは1000件以内です。接続制限は管理者免除でも、転送コネクタの無通信制限は免除しません。

## AppArmorのローカル設定

管理者が独自配置を許可するには、`/etc/apparmor.d/local/liner-notes` など、
対象プロファイル名のローカル追加ファイルを使います。パッケージ更新はこのファイルを上書きしません。
独自のBBSデータ、保管庫、ログ、ホスト鍵、リンクの鍵・ソケットは、
関係するプロファイルだけに実パスと必要な権限を追加します。
ファイル転送のspoolを移す場合は本体と転送プロファイルの両方を確認します。
ソース版の `/usr/local` は別配置としてラッパー、Python、設定、データの実パスを確認してください。

Doorの追加例は `/usr/share/liner-notes-apparmor/examples/` にあります。
特権ランチャーでは承認した実行ファイルから、ゲーム専用の名前付きプロファイルへの
`Px` 遷移を指定します。各ゲームの保存先は個別に限定し、別UIDと既存のDoor設定を維持します。
同じOSユーザーで直接起動する従来型Door、任意のゲーム、外部consumerの一律適用は未検証です。

一般Door隔離は、root管理の `door-isolation.json` に `"route": "shared"` と `catalog` を指定して、BBSと起動サービスで同じ `doors.conf` を使用します。`broker_config` は一般Doorの構成に含めません。[設定例とサービス有効化](external-games.md#shared-door-isolation)

局固有の panels/ は同じUI・言語の配布メニューより優先する。同じ局固有ディレクトリに対応する自由形式の menus/ と枠付きの panels/ が両方ある場合は menus/ を使う。MMMのメールと保管庫では60桁未満用のパネルも個別に編集できる。

全端末UIの接続中の案内は、局固有表示ディレクトリの `common/<言語>/notices/` に置けます。無入力の予告と切断は `idle-warning.txt` と `idle-closed.txt`、接続期限の予告と猶予は `time-warning.txt` と `time-grace.txt`、Doorの開始案内は `door-start.txt` です。RTBBS独自の戻り方の説明を変更する例は `ui/rtbbs/ja/notices/door-start.txt` です。これらの案内は色なしのテキストで表示します。MMM系エディタの番号付き追加入力は `common/<言語>/prompts/editor-next-line.txt` で編集できます。`${ROW_NUMBER}` は次の入力行番号です。UI選択結果は言語別の `messages.txt` の `GUIDE_UI_*` 項目で変更できます。

端末のメニューで配色の候補は `THEME LIST`、通信文字コードの候補は `CHARSET LIST` で確認します。コマンド名の英字は大文字・小文字を区別しません。引数との間には半角空白を入れます。

通信文字コードを調べるだけなら、ログイン前でも `CHARSET LIST` を使えます。一覧を見ても接続中の設定は変わりません。`CHARSET SAVE` は今の方式を次回用に保存し、`CHARSET RESET` は次回用の指定を解除します。どちらもログイン後に実行します。

CP932、Shift_JIS、EUC-JPは局が利用できる方式だけを選べます。選んだ方式で表示できない文字は通信時に `?` になる場合があります。元のUTF-8データは変わりません。

Use `CHARSET LIST` to check which Japanese encodings are available. An unrepresentable character may appear as `?` without changing the stored UTF-8 text.

Use `CHARSET LIST` even before login to see available encodings without switching. After login, `CHARSET SAVE` stores the current encoding for future sessions and `CHARSET RESET` clears that saved choice.

ログイン前に `CHARSET UTF-8` と明示すると、現在の方式がすでにUTF-8でも、その接続では保存済みの設定より優先されます。候補の一覧を表示したり、利用できない方式を入力したりしても、この優先順位は変わりません。

Selecting `CHARSET UTF-8` before login overrides your saved choice for that connection even when UTF-8 is already active. Listing codecs or entering an unsupported one leaves this preference unchanged.

`CHARSET` の案内と `CHARSET LIST` の一覧は `common/<言語>/menus/charset-help.txt`、`charset-list.txt` で変更できます。`${CHARSET_NAME}` は現在の通信文字コード、`${CHARSET_LIST}` はその環境で実際に選択できる方式です。切替・保存結果は `messages.txt` の `GUIDE_CHARSET_*` を使います。MMM系のボード選択直後は `menus/board-enter-heading.txt`、NET-COCKの投稿確認の C は `ui/net-cock/<言語>/menus/write-preview-heading.txt` で見出しを変更できます。いずれの見出しにも `${ITEM_TITLE}` が使えます。

RTBBSで待機時間が範囲外のときの案内は `ui/rtbbs/<言語>/errors.txt` の `GUIDE_RT_ERR_WAIT`、画面サイズの設定結果は同じディレクトリの `messages.txt` の `GUIDE_RT_RESULT_PAGER_SIZE` で変更できます。投稿者変更の結果 `GUIDE_RT_RESULT_AUTHOR_CHANGED` では `${ITEM_ID}` が記事番号、`${ROW_PARENT_ID}` が変更先の会員番号です。局独自の文面は局用ディレクトリの同じ相対パスに置きます。既存のエラー項目は同梱ファイルの配置を参照してください。同じ言語・同じ階層の両ファイルに同じ項目を定義すると、検証時に重複となります。

端末で制御記号が見えるときは、通常のコマンド入力で `THEME ANSI OFF` を実行します。全10 UIでこの接続のテンプレートから色、太字、カーソル制御を除き、NET-COCKの画面消去も抑えます。`THEME ANSI` で状態を確認し、`THEME ANSI RESET` で局とUIの設定に戻します。局が許可していない色を有効にする操作はありません。UIや言語を切り替えても停止は続き、再接続すると解除されます。電報ベルや外部ゲームの出力は対象外です。

色だけを消して強調を残すときは `THEME monochrome` を使います。`THEME SAVE` が保存するのは配色だけです。局側の `--display-ansi` は標準リソースの自動検出時にも適用されます。旧形式の局ファイルには従来の表示規則が適用されます。

全端末UIで `THEME LIST` の一覧と配色の入力エラーは `common/<言語>/messages.txt` の `THEME_LIST`、`THEME_ERROR`、表示言語の一覧は `LANGUAGE_LIST` で変更できます。標準起動でもパッケージ付属のカタログを読み込みます。局独自の変更は局用ディレクトリに置いてください。

RTBBSの旧形式メニューでは `[ADMIN_MENU]` の位置に、管理者には `ui/rtbbs/<言語>/menus/login-admin.txt`、担当SIGOPには `menus/sigop-hint.txt` の案内を挿入します。印がない場合は末尾に表示します。旧形式のメニュー本文に書かれたマクロ風の文字列はそのまま表示されます。

RTBBSの管理者用回線一覧は `common/<言語>/lists/admin-connections-heading.txt`、`admin-connection-row.txt`、`admin-connections-footer.txt` で編集できます。ボードの運用設定は `reader/board-options.txt` が担当します。対象番号、並び順、記事数・バイト数上限、ログ保持件数、ボード種別、パスワード設定の有無を表示できます。

管理者用回線一覧と電報の宛先一覧は、見出し・全行・末尾を合わせて96 KiB未満、
各テンプレートの展開結果は32 KiB未満に収めてください。一覧の途中で展開に失敗すると
その一覧は送信されません。行の装飾を増やす際は、接続数が多い状態でも確認してください。

For the administrator's connection list and the telegram roster, keep each rendered
fragment below 32 KiB and the complete list below 96 KiB, including the heading and
footer. If a fragment fails to render, the list is withheld. Test longer rows with a full roster.

Door開始、転送後の登録進捗、接続期限・無入力の通知は各UIの言語設定に従います。局と配布標準の双方から描画できない場合は短い障害通知を表示し、起動済みのゲーム・転送・タイマーの処理を継続します。

共通TOPICの操作エラーは `common/<言語>/messages.txt` の `GUIDE_TOPIC_*` で変更できます。他会員の伝言を削除しようとした場合と、指定した伝言が存在しない場合は同じ `GUIDE_TOPIC_MISSING` を使います。

RTBBSの分野別HELPは `ui/rtbbs/<言語>/help/` に置きます。未知の項目は `unknown.txt` で案内します。既存の `--help-dir` を指定した局では、局固有の新形式HELP、指定した旧HELPの順に使います。旧HELPの本文はそのまま表示します。本文入力中の行番号は `prompts/editor-next-line.txt`、ラインエディタのコマンド案内は `menus/editor-prompt.txt` で変更できます。

MMMのUI選択パネルの候補番号は `ui/mmm/<言語>/panels/selector-key.txt` で編集できます。`${ROW_NUMBER}` が現在の選択番号です。表示は1行、48バイト以内で指定します。

RTBBSのHELP索引末尾は `GUIDE_RT_SIGOP_HELP_LINK`、履歴の空欄・不明な日付・操作者は `GUIDE_RT_HISTORY_EMPTY`、`GUIDE_RT_HISTORY_UNKNOWN_DATE`、`GUIDE_RT_HISTORY_UNKNOWN_ACTOR` で設定できます。保管庫の監査操作名も `ui/rtbbs/<言語>/messages.txt` の `GUIDE_RT_HISTORY_*` にあります。履歴ラベルは短い一行の文字列を指定してください。

MASHの `$` とWWIVの `C` で電文を省略した場合は `GUIDE_SYSOP_CALL_DEFAULT` を使用します。チャットの入力制限に収まる一行の電文を指定してください。MMM系の保管庫の削除結果は `GUIDE_FILE_REMOVED`、設定表示は `GUIDE_FILE_BOARD_SETTINGS` と `GUIDE_FILE_BOARD_OPTIONS` です。共通設定は `common/<言語>/messages.txt`、UI別の上書きは `ui/<UI>/<言語>/messages.txt` に置きます。

RTBBSの管理者ログイン直後のコマンド一覧は `ui/rtbbs/<言語>/menus/login-admin.txt` で編集できます。管理者だけに表示されます。ページ表示中のHELPを `Q` または `/CANCEL` で閉じたときの文面は `GUIDE_RT_HELP_CLOSED`、SYSOP宛メールの編集中に `/SAVE` を選んだときの案内は `GUIDE_RT_SYSOP_MAIL_NO_DRAFT` です。どちらも `ui/rtbbs/<言語>/messages.txt` で上書きできます。

管理者の一斉告知、停止予告、取消、停止開始は `common/<言語>/messages.txt` の `GUIDE_ADMIN_NOTICE`、`GUIDE_SHUTDOWN_NOTICE`、`GUIDE_SHUTDOWN_CANCELLED`、`GUIDE_SHUTDOWN_STOPPING` で設定できます。告知本文は `${NOTICE_TEXT}`、予告秒数は `${NOTICE_SECONDS}` で挿入します。RTBBSの未読・着信件数は `${NOTICE_COUNT}`、未読を含むボード数は `${UNREAD_BOARDS}`、保存下書きの版は `${DRAFT_REVISION}` です。これらの文面、SYSOP宛メールの案内、巡回の終了・中止・次ページなしの案内は `ui/rtbbs/<言語>/messages.txt` にあります。

端末UIの文字コード通知は言語別の `messages.txt` で編集できます。`GUIDE_CHARSET_RESTORED` はログインやログアウトで通信文字コードが切り替わったとき、`GUIDE_CHARSET_RESTORE_FAILED` は復元に失敗したとき、`GUIDE_CHARSET_RETRY` は入力行の変換に失敗して再入力を求めるときの文面です。`${CHARSET_NAME}` は復元先または再入力時の文字コード名です。成功通知は切替後の文字コード、失敗通知は現在の文字コードで送ります。秘密入力中にも表示するため、3通知は色なしで、会員名・入力内容は展開しません。
