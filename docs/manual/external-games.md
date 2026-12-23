# Door・The Clans・外部ゲーム

<a id="doors-setup"></a>

WANI-BBSの `g`、NET-COCKの `GAMES` は番号を省くと一覧を開きます。たとえば登録番号7を選ぶには `g 7` または `GAMES 7` を使います。BIG-Modelではゲーム一覧で番号を入力し、空行で一覧を再表示します。`0` で拡張メニューへ戻ります。

Use `g` in WANI-BBS or `GAMES` in NET-COCK to list games. Add a number to select a game. In the BIG-Model game list, enter a game number, press Enter to refresh the list, or enter `0` to return to extensions.

初回設定と既存StarRoute/Clansを保持した追加手順は [詳細導入マニュアルのゲーム設定](external-games.md#doors-setup)を参照してください。この文書は設定形式・動作・ゲーム別の補足です。

`--doors /絶対パス/doors.conf`、rc.dでは `liner_notes_doors` で設定ファイルを指定します。省略時は登録ゲームなしです。変更は再起動で反映します。

```text
# 番号|最低会員レベル|制限秒数|実行ファイル絶対パス|作業ディレクトリ絶対パス|表示名
1|0|600|/usr/local/share/liner-notes/scripts/door_guess.py|/var/db/liner-notes/games|数当て
```

作業ディレクトリを先に作成し、サービスのユーザーに必要な権限を与えます。付属の数当てゲームは起動確認用です。ゲームごとに実行ファイルと作業ディレクトリを指定してください。設定行は最大32件、番号は1〜86400、最低レベルは0〜5、制限時間は1〜86400秒です。ゲストは起動できません。 ゲーム一覧もログイン後に利用し、現在の会員レベルで利用可能なゲームだけを表示します。一覧に実行ファイルや作業ディレクトリのパスは含めません。

番号の重複、形式の不正、実行できないファイル、存在しない作業ディレクトリがある場合は、設定全体をエラーとして起動を中止します。不正な行だけを読み飛ばして一部のゲームを有効にする動作ではありません。

ゲーム番号は数値で照合するため、たとえば `26` と `026` は重複します。
AREA-PC88ロビーの専用経路は番号に加えて `route=areapc88` の指定が必要です。
専用経路や一般Doorの隔離サービスで起動に失敗した場合は、そのサービスの設定と
稼働状態を確認してください。BBSと同じ権限での再起動は行いません。

メニュー表示中の `GAME` / `GAMES` で専用ゲームメニューに移り、利用可能なゲームを表示します。番号だけで起動し、終了・制限時間・Ctrl-]で同じゲーム一覧へ戻ります。Enter / L / ? は一覧再表示、0 / EXIT / MENU は主画面へ戻ります。ゲーム番号が記事番号として扱われることはありません。満員の場合はその旨を表示します。登録なし・会員レベル不足で一覧が空の場合も案内を表示します。

RTBBSでゲーム一覧を開いても、保管庫や会員一覧の表示設定は変わりません。

In RTBBS, opening the game list leaves the display settings for files and members unchanged.

`DOOR 番号` による直接起動も維持し、この場合は元のBBS画面へ戻ります。RAWとWebコネクタの `GAMES` は従来どおり機械向け一覧だけを返し、ゲームメニューへは移りません。一覧は空き枠の予約を兼ねません。RAWで `ERR game busy` が返ったときは、時間を置いて再度起動してください。Telnetクライアント自身がCtrl-]を捕捉する場合は、そのクライアントの送信機能を使ってください。接続切断や権限剥奪ではゲームのプロセス群を終了します。CONNECTIONSにはDOORと表示します。

実行は登録済みのファイルだけです。利用者の文字列をシェルコマンドへ展開しません。引数が必要なゲームは設置者が固定引数のラッパーを用意してください。rootで動くruntimeからのゲーム起動は拒否します。

従来の起動方式ではゲームはBBSと同じOSユーザーで実行されます。OSの隔離環境ではないため、設置者が信頼するプログラムを使ってください。通信ソケット・BBSデータ用ファイル記述子は子へ渡しません。同時起動枠を設定した場合は、その枠のロックFDだけを追加で子へ継承します。環境変数は以下に限定します。

- `LINER_USER_ID`, `LINER_USER`: 会員番号とログイン名
- `COLUMNS`, `LINES`: 起動時の端末サイズ
- `TERM=xterm`, `LANG=C.UTF-8`, `HOME=作業ディレクトリ`
- `PATH=/usr/local/bin:/usr/bin:/bin`
- `LINER_DOOR_ID`: 設定のゲーム番号
- `LINER_DOOR_NODE`: 取得した起動枠番号（1〜N）。枠の設定がなければ0
- `LINER_DOOR_DROP_DIR`: 起動ごとの非公開ドロップファイル用ディレクトリの絶対パス。ドロップファイルを使わない場合は空

TelnetのNAWS通知によるサイズ変更は、Door実行中もPTYへ反映します。
端末を29列や29行に変更しても、サイズ通知に含まれる数値を復帰キーとして扱うことはありません。

Resizing the terminal to 29 columns or rows does not exit a Door. The size report is separate from the Ctrl-] keystroke.

ゲームへの切り替え時と終了時には、BBSの入力バッファに残った先行入力を破棄します。
次のコマンドは戻り先の画面を確認してから送ってください。後から回線に届く入力は別に処理されます。

At game entry and exit, the BBS discards typeahead in its current input buffer.
Wait for the return screen before sending a command. Bytes arriving later are processed separately.

<a id="shared-door-isolation"></a>

## 一般Doorの共通UID隔離

FreeBSD、Rocky Linux、Debianでは、一般Doorを共通の専用OSアカウント `liner_door` で実行できます。Broker、チケット、ゲーム別のOSアカウントは不要です。ゲームは引き続きGAMEメニューの同じ番号で起動します。FreeBSDは起動ごとのreaper、Linuxはsystemdが委譲したcgroup v2で別セッション化した子孫を含めて回収します。Solarisでは従来の通常Doorを使います。

同じUIDで動く一般Door同士は保存データ、一時ファイル、他方の同一UIDプロセスにアクセスできる場合があります。BBSやリンク、Web、Brokerの設定・DB・鍵は共有領域の外に置き、BBS用グループに `liner_door` を加えないでください。LinuxのSELinux・AppArmorとsystemdの保護も維持します。

### 導入・移行

1. 一般Doorを停止し、`doors.conf`、各ゲームのデータ、サービス設定を所有者・ACLも含めてバックアップします。
2. `liner_door` のUID/GIDとグループ所属を確認します。未作成の場合だけ、FreeBSDでは `pw groupadd liner_door` と `pw useradd liner_door -g liner_door -d /nonexistent -s /usr/sbin/nologin`、Linuxでは `groupadd --system liner_door` と `useradd --system -g liner_door -d /nonexistent -s /usr/sbin/nologin liner_door` を実行します。数値を固定しません。
3. ゲームの作業ディレクトリを `liner_door` 所有にします。既存配置も使えます。保存先を列挙して必要なファイルだけ所有権を移し、既存のセーブ、ランキング、世界DBは保持します。実行ファイル、ラッパーとその親はroot管理にします。
4. BBSと共通の `doors.conf` とその親をroot管理にします。BBSの読み取り権と `liner_door` の変更不可を確認します。通常の6項目ではゲームへの論理ノード通知は0のままで、隔離の内部上限は32です。明示した `none:N`、`dorinfo1:N` の上限とノード番号はそのまま適用します。
5. 配布された `door-isolation-shared.json.sample` を参考に、root所有・0600の `door-isolation.json` を作ります。次の例はFreeBSDです。UID/GIDは実機の `id -u liner_notes` と `id -g liner_notes` に合わせます。

```json
{
  "route": "shared",
  "bbs_uid": 64964,
  "socket_gid": 64964,
  "catalog": "/usr/local/etc/liner-notes/doors.conf",
  "socket": "/var/run/liner-notes-door-isolation/control.sock",
  "state_dir": "/var/db/liner-notes-door-isolation"
}
```

FreeBSDでは `install -d -o root -g wheel -m 0711 /var/db/liner-notes-door-isolation` で状態ディレクトリを作ります。サービスが既定のソケット用ディレクトリを起動時に作成します。先に `service liner_notes_door_isolation onestart` と `onestatus` で確認し、次の設定を反映します。

```sh
sysrc liner_notes_door_isolation_enable=YES
sysrc liner_notes_door_isolation_socket=/var/run/liner-notes-door-isolation/control.sock
```

Linuxは配布サンプルの `/run` と `/var/lib` を使い、設定を `/etc/liner-notes/door-isolation.json` に置きます。付属の `door-services/liner-notes-door-isolation.service` を `/etc/systemd/system/` に設置し、`systemctl daemon-reload`、`systemctl start liner-notes-door-isolation`、`systemctl status liner-notes-door-isolation` の順に確認します。BBSの既存追加引数に `--door-isolation-socket /run/liner-notes-door-isolation/control.sock` を加えます。独自のゲーム保存先は、必要なディレクトリをサービスの `ReadWritePaths=` とローカルMAC設定に個別追加します。

配布ランチャーの `--config FILE --check-config` でポリシー、カタログと実行アカウントを検査でき、起動後は `--check-ready` でソケットのpeerを確認できます。最初のBBS再起動後に、セーブ・再開、合流中の2ゲームで一方だけを終了、テスト用のBBS原本へのアクセス拒否を試します。確認後にLinuxでは `systemctl enable liner-notes-door-isolation` を実行します。切り戻す場合はBBSを止め、隔離サービスが全ゲームを回収したことを確認してから、保存した設定と必要なゲームファイルの所有者・ACLを戻します。

ゲームが実行中に監督プロセスを失った場合や枠の状態を確認できない場合、状態領域の `shared-ゲーム番号-ノード` に残る予約を再利用しません。状態の特定にはFreeBSDのサービスログ、Linuxの `journalctl -u liner-notes-door-isolation`、予約の起動識別子を使います。別ゲームを止めず、該当起動の子孫が終了済みと特定できてから復旧します。ゲームがドロップファイルのディレクトリに追加ファイルを残した場合は、自動で再帰削除せず、対象を確認して設置者が片付けます。

BBSと同じ幅20〜240列・高さ5〜100行を使い、範囲外（0を含む）は各方向を
80列／24行へ戻します。NAWS未通知の場合は現在の会員設定・既定サイズを保持します。
不完全な通知は完結するまで反映せず、長さの不正な通知や交渉されていない通知は無視します。
NAWSの取り消し（WONT）で値が0に戻った場合もBBSと同じ既定サイズへ戻します。
同一サイズへの変更でTIOCSWINSZを繰り返さず、PTYの現在値と異なる場合だけ更新します。
たとえば241列・37行の通知では80列・37行になります。幅と高さのうち範囲内の値はそのまま使います。
内蔵SSHでも、クライアントから端末サイズの変更とキー入力を続けて受信した場合は、変更をPTYに反映してからその入力をゲームに渡します。連続してサイズが変わった場合は、入力に先行する変更を処理するまで、その入力は接続内で保留されます。

`COLUMNS`と`LINES`は起動時の値で、実行中には更新されません。Door側は
`TIOCGWINSZ`、Pythonの`os.get_terminal_size()`などで現在のPTYサイズを取得し、
必要に応じて`SIGWINCH`で再描画してください。StarRoute固有の処理はBBS本体に含みません。
WindowsではネイティブDoorと同様にリサイズも未対応です。

標準入出力・エラー出力はPTYです。即時キー入力が必要なゲームは自身でPTYをrawモードにします。実行時間制限とCPU時間制限を設定します。BBSデータを操作する専用API、DOS実行・FOSSILエミュレーション、DOOR.SYS生成、得点の会員情報への取り込みは含みません。

StarRoute Tradersは[専用連携手順](starroute-integration.md)を参照してください。

## 汎用ドロップファイルと同時起動枠

FreeBSD向けAREA-PC88ロビー追加は、[専用経路の導入手順](#areapc88-lobby)を参照してください。

既存の6項目の設定は変更不要です。必要なゲームだけ7項目目を追加します。

```text
# 旧設定: ドロップファイルなし、ゲーム別の枠制限なし
1|0|3600|/usr/local/libexec/starroute-door|/var/db/starroute-traders|StarRoute Traders
# DORINFO1.DEFを生成し、1人ずつ起動
2|0|3600|/usr/local/share/liner-notes/scripts/door_clans.sh|/var/db/liner-notes/games/clans|The Clans|dorinfo1:1
# ファイル生成なし、最大4人
3|0|600|/usr/local/libexec/another-door|/var/db/liner-notes/games/another|Another game|none:4
```

7項目目は `dorinfo1:N` または `none:N`（N=1〜32）です。未知の指定・0・範囲外は起動時の設定エラーになります。既存StarRouteの6項目設定に追加する必要はありません。

枠は作業ディレクトリ内の `.liner-door-slot-N` を `flock` で管理します。同じOSユーザー・同じローカル作業ディレクトリを使う複数runtimeでも排他します。同じ世界を指す設定は同じ上限に揃えてください。異なる世界は作業ディレクトリを分けます。ロックファイルは通常運用中に削除・置換しません。ファイルが残っていることと使用中であることは異なります。ゲーム自身のメンテナンス・resetを管理者が直接実行する場合、この起動枠は自動適用されません。必ずゲームを止めてから行います。

起動ごとに作業ディレクトリ直下へ `.liner-door-run-XXXXXX`（0700）を作り、`DORINFO1.DEF`（0600、ASCII、CRLF、12行）を保存します。システム名 `Liner notes`、SYSOP名 `SYSOP`、COM0、0 BAUD,N,8,1、予約行0、利用者ID `LN` + 9桁会員番号、空の姓・所在地、ANSI=1、会員レベル0〜5、残り分数相当（設定秒数を切り上げ）を渡します。実時間の制限はBBS側の秒数・会員接続制限が優先です。個人プロフィール・パスワード・管理者認証情報は渡しません。ゲーム内の管理者権限は自動付与しません。

固定IDはハンドル変更や日本語名の切り詰めで別人になることを避けるためです。複数BBSで会員番号が重なる共有世界の本人識別までは提供しません。その場合はStarRouteのようにBBS識別子も扱う専用連携を利用してください。

通常終了・強制復帰・タイムアウト・回線切断時はSIGHUPで端末切断を知らせ、最大250msの猶予後に残るプロセス群をSIGKILLします。BBSのイベントループは待機で停止しません。主プロセスの回収とプロセス群の消滅を確認してからドロップファイル削除・枠解放を行います。子孫が別セッションへ離脱するdaemon型ゲームは対象外です。runtime自体のSIGKILL・OS停止では自動清掃を保証しません。子へ継承したロックはそのFDが閉じられるまで残ります。異常停止後の不要なrunディレクトリは関連プロセスの停止を確認して管理者が整理します。ゲームが追加ファイルを作った場合は再帰削除せず残します。

<a id="areapc88-lobby"></a>

## FreeBSDでAREA-PC88ロビー版を追加する

専用経路を含む版のFreeBSD pkgが必要です。0.76.2の公開版は8項目形式に対応していません。
ロビーは既存のGAME一覧の26番に表示されます。単独版21番と既存の設定行はそのまま使えます。
専用経路は既定で無効です。停止中や設定不一致なら26番の起動がエラーになり、ゲーム一覧で操作を続けられます。
一般Doorの共通UID隔離と併用できます。それぞれ異なるソケット・状態ディレクトリ・OSアカウントを使用します。
従来Doorが侵害されると、BBSが読み書きできる会員情報や記事、BBSを送信元とする認証要求にも影響が及びます。

### 事前確認とバックアップ

以下は既存の専用サービスを流用する例です。作業前に配置先とUID/GIDを確認します。
例ではBBSのUID/GIDは64964、ゲームサーバーは1006、Brokerは65002、実行枠は65004と65005です。
実ゲーム検証は隔離環境のテスト世界で行い、本番の世界は通常の運用バックアップを取得してから変更します。

```sh
service liner_notes status
service areapc88d status
id liner_notes
id areapc88
stat -f '%Su %Sp %N' /var/db/areapc88 /var/db/areapc88/world.sqlite
for n in 65002 65004 65005; do
    pw usershow -u "$n"
    pw groupshow -g "$n"
done
backup=$(mktemp -d /root/liner-area.XXXXXXXX)
cp -p /etc/rc.conf "$backup/"
cp -p /usr/local/etc/liner-notes/doors.conf "$backup/"
cp -p /usr/local/etc/rc.d/areapc88d "$backup/"
sqlite3 /var/db/areapc88/world.sqlite ".backup '$backup/world.sqlite'"
sqlite3 "$backup/world.sqlite" 'PRAGMA quick_check;'
```

空きUID/GIDを確認してから以下を実行します。既存のサービス設定やアカウントと重複する場合は、名前や番号を確定してから設定例全体を揃えてください。

```sh
pw groupadd ln_area_broker -g 65002
pw groupadd ln_area_one -g 65004
pw groupadd ln_area_two -g 65005
pw useradd ln_area_broker -u 65002 -g ln_area_broker -G "$(id -gn areapc88)" -d /nonexistent -s /usr/sbin/nologin
pw useradd ln_area_one -u 65004 -g ln_area_one -d /nonexistent -s /usr/sbin/nologin
pw useradd ln_area_two -u 65005 -g ln_area_two -d /nonexistent -s /usr/sbin/nologin
install -d -o root -g wheel -m 0755 /var/db/liner-notes-area
install -d -o root -g wheel -m 0700 /var/db/liner-notes-area/state
install -d -o ln_area_one -g ln_area_one -m 0700 /var/db/liner-notes-area/one
install -d -o ln_area_two -g ln_area_two -m 0700 /var/db/liner-notes-area/two
install -d -o root -g wheel -m 0755 /usr/local/etc/liner-notes/area
```

### 固定起動ポリシー

設定先のディレクトリ・ファイルとロビー実行ファイルはroot管理とし、グループやその他の利用者に書き込みを許可しません。
`/usr/local/etc/liner-notes/area/run-lobby` を以下の内容で作成し、`chmod 0755 /usr/local/etc/liner-notes/area/run-lobby` を実行します。
ゲームサーバーが再起動後も同じUnixソケットを利用することを確認してください。
ロビーに渡る認証情報は継承FDに格納されます。設定、起動引数、ログにチケットを書き出さないでください。

```sh
#!/bin/sh
exec /usr/local/bin/areapc88lobby --door-env --broker-door \
    --socket /var/run/areapc88/area.sock --broker-server-uid 1006
```

`/usr/local/etc/liner-notes/area/broker.json` を作成します。`bbs` には既存の世界に記録された識別子を指定します。
設定ファイルはroot所有の `0644` とし、既存の識別子を変更・再登録しないでください。

```json
{
  "bbs": "example-bbs",
  "bbs_uid": 64964,
  "broker_uid": 65002,
  "socket": "/var/run/liner-notes-area-broker/broker.sock",
  "socket_gid": 1006,
  "door_uids": [65004, 65005],
  "consumers": {"1006": [26]}
}
```

`/usr/local/etc/liner-notes/area/isolation.json` をroot所有の `0600` で作成します。
実行枠の `level` と `seconds` はカタログ側と揃えます。

```json
{
  "route": "areapc88",
  "bbs_uid": 64964,
  "socket": "/var/run/liner-notes-area/control.sock",
  "socket_gid": 64964,
  "broker_config": "/usr/local/etc/liner-notes/area/broker.json",
  "state_dir": "/var/db/liner-notes-area/state",
  "slots": [
    {"door": 26, "node": 1, "uid": 65004, "gid": 65004, "exe": "/usr/local/etc/liner-notes/area/run-lobby", "cwd": "/var/db/liner-notes-area/one", "level": 0, "seconds": 3600, "drop": false, "auth": true},
    {"door": 26, "node": 2, "uid": 65005, "gid": 65005, "exe": "/usr/local/etc/liner-notes/area/run-lobby", "cwd": "/var/db/liner-notes-area/two", "level": 0, "seconds": 3600, "drop": false, "auth": true}
  ]
}
```

### rc.confとカタログ

メンテナンス時間内に設定を反映します。既存の `areapc88d` のrc.d設定でゲームサーバーを `areapc88` として実行し、
既存のDBとソケットを使う起動引数へ、次のBroker設定を組み込みます。
ローカルrc.dが採用している変数名を確認し、起動引数の重複を避けてください。

```sh
--broker-socket /var/run/liner-notes-area-broker/broker.sock \
    --broker-uid 65002 --broker-bbs example-bbs \
    --broker-door 26 --broker-slot-uids 65004,65005
```

`areapc88d` の既存の起動前処理で `/var/run/areapc88` の再生成を確認します。必要なら下記を既存の起動前処理に組み込みます。
ロビーにはIPCディレクトリの通過権限だけを与えます。世界のディレクトリの `0700` とDBの `0600` は維持します。

```sh
area_rundir=/var/run/areapc88
if [ ! -e "$area_rundir" ] && [ ! -L "$area_rundir" ]; then
    install -d -o areapc88 -g "$(id -gn areapc88)" -m 0711 "$area_rundir" || return 1
fi
[ ! -L "$area_rundir" ] && [ -d "$area_rundir" ] &&
    [ "$(stat -f '%u:%Lp' "$area_rundir")" = '1006:711' ] || return 1
```

Liner Notesは有効化時にBrokerとIsolationの既定ソケットディレクトリを起動時に作ります。
設定を `/etc/rc.conf` に保存して再起動時にも反映します。従来のサービスでロビーを起動していた場合は、先に停止し、専用の `liner_notes_door_area` へ設定を移します。一般Doorと併用する場合は状態ディレクトリを分けます。

```sh
sysrc liner_notes_door_broker_enable=YES
sysrc liner_notes_door_broker_run_user=ln_area_broker
sysrc liner_notes_door_broker_config=/usr/local/etc/liner-notes/area/broker.json
sysrc liner_notes_door_area_enable=YES
sysrc liner_notes_door_area_config=/usr/local/etc/liner-notes/area/isolation.json
sysrc liner_notes_areapc88_enable=YES
sysrc liner_notes_areapc88_isolation_socket=/var/run/liner-notes-area/control.sock
```

26番が未使用であることを確認して `doors.conf` の末尾に次の行を追加します。
実行ファイルと作業ディレクトリの `-` は専用ポリシーを使う予約値です。

```text
26|0|3600|-|-|AREA-PC88 - Multiplayer Lobby|none:2|route=areapc88
```

専用Doorは1〜256の運用枠を指定できます。4人の共同出撃には `none:4`、8人が別々の2ルームを利用する場合は `none:8` が設定例です。1ルームは最大4人で、64ルーム全体の接続上限は256人です。

ロビー専用UID/GIDと作業ディレクトリを用意し、各UIDをIsolation、Brokerの `door_uids`、ゲームサーバーの `--broker-slot-uids` に揃えます。Isolationの固定ノードは1から実行枠数まで連番で登録します。カタログの `none:N` は、Isolationに `max_active` があればその値と、なければ登録した枠の総数と揃えます。上限を下げる場合、既存UIDを残して `max_active` と `none:N` を同じ値に変更できます。

既存の2枠・4枠の構成はそのまま利用できます。32枠を超える構成では、ゲームサーバーも256 UIDに対応した版が必要です。BBS全体の `connections` にはゲーム外の利用者も含めて必要な枠を設定します。[BBSの接続上限](limits.md#実行時上限)

### 確認・停止・切り戻し

Broker、Isolation、ゲームサーバー、BBSの順で起動・確認します。起動順を自動化する場合は、管理者が管理するゲームサーバーのrc.dに `REQUIRE: liner_notes_door_broker` と `BEFORE: liner_notes` を追加し、`rcorder` で順序を確認します。新しい設定は各サービスが停止した状態で反映してください。

```sh
service liner_notes_door_broker start && service liner_notes_door_broker status
service liner_notes_door_area start && service liner_notes_door_area status
service areapc88d start && service areapc88d status
service liner_notes start && service liner_notes status
```

隔離環境で再起動後も状態を確認します。端末から既存の21番を起動・終了し、26番では認証済みのテスト会員2人で同時に接続します。
Telnetでは、GAMEメニューから26番を選ぶか `DOOR 26` を実行すると、AREAの選択表示に続いてCUIのロビーが開きます。選択表示での追加のEnterは不要です。Webは引き続き自動でWeb画面を開きます。
TelnetとSSHでGAMEへの復帰、端末サイズ変更、3人目の拒否、既存テストパイロットの再接続、サービス停止後の21番の動作を確認します。
26番で失敗した場合は、サービスの `status`、`/var/log/liner_notes_door_broker.log`、
`/var/log/liner_notes_door_area.log`、ゲームサーバーのログを確認します。
残留ソケットやBUSYの枠は、所有するサービスと対象UIDのプロセスが停止したことを確認してから復旧します。

26番だけ停止する場合は `service liner_notes_door_area stop` を実行できます。
次回起動でも停止する場合は `sysrc liner_notes_areapc88_enable=NO liner_notes_door_area_enable=NO liner_notes_door_broker_enable=NO` とします。
旧版へ戻す場合は、BBS、ゲームサーバー、Isolation、Brokerの順に停止し、26番の新形式の行を除去します。
バックアップしたrc設定とDoorカタログを差分確認のうえ復元してから、旧版の従来手順で起動します。
切り戻しで世界のDBを初期化・上書きしたり、既存Doorの保存データを復元したりする必要はありません。

## The Clansネイティブ版の導入

以下のビルド例で固定するソースは [SynchronetBBS/sbbs](https://github.com/SynchronetBBS/sbbs/tree/442843d7aae805670e59d103b326757598feb400/src/doors/clans-src) の `442843d7aae805670e59d103b326757598feb400`（Clans 0.97b2）です。[上流の導入説明](https://github.com/SynchronetBBS/sbbs/blob/442843d7aae805670e59d103b326757598feb400/src/doors/clans-src/INSTALL)も参照してください。ゲーム本体はLiner notes配布物に同梱しません。

まず一般ユーザーで新しいビルド領域へ取得・ビルドします（FreeBSDではgmake）。

```sh
git clone --filter=blob:none --sparse https://github.com/SynchronetBBS/sbbs.git clans-source
cd clans-source
git sparse-checkout set src/doors/clans-src src/odoors
git checkout 442843d7aae805670e59d103b326757598feb400
cd src/doors/clans-src
gmake -j4 game
gmake install INSTALLDIR="$HOME/clans-stage"
```

以下は設置者が新規世界へ導入するときの例です。既存世界へ上書き・resetしないでください。BBSをこの新版へ更新する通常のバックアップ・切替手順を先に行い、実際のサービス実行ユーザーが `liner_notes` であることを確認します。

```sh
# root: 未作成の新規ディレクトリを作り、ステージのゲーム一式をコピー
install -d -o liner_notes -g liner_notes -m 750 /var/db/liner-notes/games
mkdir /var/db/liner-notes/games/clans
# /absolute/path/clans-stage は上で作った実際のパスに置き換える
cp -R /absolute/path/clans-stage/. /var/db/liner-notes/games/clans/
chown -R liner_notes:liner_notes /var/db/liner-notes/games/clans
chmod 750 /var/db/liner-notes/games/clans
```

TTYのあるSSH接続等でゲーム専用初期設定を開きます。

```sh
su -m liner_notes -c 'cd /var/db/liner-notes/games/clans && ./config'
su -m liner_notes -c 'cd /var/db/liner-notes/games/clans && ./reset'
```

`config` でSYSOP名・BBS名を設定し、単独運用ならInterBBSを無効にしてSave Config。**新規世界だけ** `reset` で開始日・村名等を決め、Reset local gameを選びます。すでにプレイしている世界へresetを実行するとゲームデータを失います。

更新したports定義は `scripts/door_clans.sh` を `/usr/local/share/liner-notes/scripts/` に配置します。正式配布にはこのラッパーを収録しています。ソース版は `make` でこのruntimeをビルドし、同じスクリプトを実行権限付きで配置します。`doors.conf` に上のThe Clans行を追加し、既存StarRoute行は維持します。`liner_notes_doors` がその設定ファイルを参照していることを確認したうえで、設置者が計画したタイミングでBBSを再起動してください。利用者は `GAME` → `2` で起動できます。番号2は例なので既存の番号と重複させないでください。

ラッパーは `./clans /N枠番号 /D相対パス/DORINFO1.DEF /CP437UTF8` を実行します。OpenDoorsの `info_path[60]` 制限に合わせ、短い相対ファイル名を明示します。UTF-8端末向けにゲームの変換オプションを使います。`/L` はBBS会員情報を読み込まないので使いません。

日次保守 `./clans /M` はゲーム上流の運用仕様です。実行前にプレイ中のゲームを止める手順を組み、導入時に無条件にcronへ追加しないでください。

The Clansは `online.flg` も独自に使うため `dorinfo1:1` で運用します。通常終了・Ctrl-]・回線切断ではゲーム自身のSIGHUP処理による解除を確認しています。OS停止やSIGKILLでその処理ができなかった場合、このファイルが残ることがあります。ゲーム・保守処理が動いていないことを確認してから管理者が回復させます。BBS本体はゲーム固有ファイルを無条件に削除しません。

## 既存の /usr/local/clans を使う場合

既存StarRouteの行を残し、未使用の番号で次をdoors.confへ追加します。

```text
2|0|3600|/usr/local/share/liner-notes/scripts/door_clans.sh|/usr/local/clans|The Clans|dorinfo1:1
```

`clans`が短いシェルスクリプトでも、同じディレクトリの
`clans.freebsd.amd64.opt`を実行する構成なら利用できます。
既存世界で `reset` は実行しません。configはSYSOP/BBS名と単独運用時のInterBBS無効を確認します。
サービス所有者がゲームディレクトリへ一時ファイルを作成でき、既存ゲームデータを更新できる必要があります。
root所有0755のディレクトリやwww所有0644のデータはliner_notesから書き込めません。

次は本番接続で確認した構成の例です。ゲームを停止し、実際の所有者・データを確認したうえで使います。
実行ユーザーが異なる環境や、他サービスと共有している世界へ無条件に適用しないでください。

```sh
cd /usr/local/clans &&
chgrp liner_notes . outbound &&
chmod g+rwx . outbound &&
chgrp liner_notes *.dat scores.ans scores.asc today.asc news.txt &&
chmod g+rw *.dat scores.ans scores.asc today.asc news.txt
```

ゲーム本体・ラッパー・設定を777にする必要はありません。新しいゲームデータはゲームを動かす
サービスユーザーの所有になります。権限変更だけならBBSの再起動は不要ですが、doors.confの
追加はBBS再起動で反映します。GAME→番号→終了→一覧復帰と、既存StarRouteの起動を確認します。

Liner notesはゲームをPTYで起動し、画面・キー入力・端末サイズを転送します。
ゲームの保存形式、日次処理、共有マスターはゲーム側の責任です。
既存のStarRoute TradersとThe Clansのデータを初期化しません。

## 追加前の確認

1. 稼働中の `doors.conf` をバックアップし、既存行を保持します。
2. BBSの実行ユーザーでゲーム起動ファイルを実行できること、親ディレクトリを
   通過できることを確認します。書き込みはゲームが保存する領域だけに与えます。
   インストール先全体を一律にchown/chmodしません。
3. [Door・The Clans・外部ゲーム](external-games.md) の書式で未使用の番号を追加します。
   引数が必要なら専用ラッパーを使用し、会員入力をシェル命令へ展開しません。
   ゲームごとに同時実行上限と時間制限を設定します。
4. DORINFO1.DEFが必要なら汎用dropfile設定を使います。接続ごとの専用ディレクトリを
   使用し、ゲームの共用データディレクトリへ同じ名前で上書きしません。
   Clansは同梱 `door_clans.sh` と [Door・The Clans・外部ゲーム](external-games.md)、StarRouteは
   [StarRoute Tradersとの連携](starroute-integration.md) の設定を参照します。

## 独立環境で確認する順序

- 別のBBSデータ・別ポート・ゲームの検証用保存先を使用する。
- `GAMES` →番号→起動→ゲーム内終了→ゲーム一覧へ復帰。
- 認証済みの別会員で起動し、表示名・会員番号・dropfileが混線しない。
- PTYのサイズ変更（80×24から100×30）に追従し、同じサイズの再通知で不要な
  再描画が起きない。ゲーム自身も現在の端末サイズを取得する必要がある。
- ゲームが異常終了してもBBSへ戻る。時間切れ・回線切断で子プロセスが残らない。
- 排他設定では2人目が拒否され、1人目終了後に利用できる。
- 同時許可時は別PTY・別dropfileになり、別ゲームの起動を妨げない。
- TelnetとWeb端末で日本語、矢印キー、終了操作、リサイズを確認する。



## 本番へ反映するとき

新runtimeと設定を別コピーで検証し、実行パスを確認してから告知・バックアップ・
停止・切替を行います。`liner_notes_program` が旧preview実行パスを指していないか
確認します。起動後は `service liner_notes status`、待受ポート、ログ、
既存StarRouteとClansの再入場を確認します。[バージョンアップと切り戻し](upgrade.md)を参照。

不調時は先に新ゲームの行を外し、既存ゲームの行・保存領域を保持して原因を
切り分けます。ゲームのリセットコマンドを復旧目的で実行しません。
DOS実行環境やWindows ConPTYの追加は別案件です。

## Solaris移植での排他

Solarisでは専用ロック保持プロセスとpipeを使い、BBSが異常終了しても生存するDoorの排他を維持します。FreeBSD/Linuxは従来のflockです。Solarisの実機検証済み範囲とSMFの制約は[Solarisへの導入](install-solaris.md)を確認してください。


## Solarisの排他helper

Solarisでは`liner-notes-door-lock`という小さい非特権実行ファイルが、
Doorの生存中だけPOSIXロックを保持します。本体と同じ配布物を使用し、
本体の隣（ビルド領域）または同じprefixの`libexec/liner-notes-door-lock`へ
0755で配置します。データ領域やPATHへ追加する設定は不要です。
FreeBSD/Linuxは従来のnative flockを使い、このhelperを実行しません。
詳しい対応状況と制約は[必須ファイルとSolarisの導入](install-solaris.md)を参照してください。

## 認証付きDoorの開発状況

0.75には短命の一回限りチケットと、使用後にも失効を確認する任意のBrokerがあります。
有効にする構成では既存ゲームも含めて全DoorをBBSとは別のOSユーザーで起動します。
通常のDoor起動は既定どおりです。候補実装のLinux・FreeBSD隔離環境で、起動・通信・異常終了時の試験が成功しています。
停止時の子孫プロセス回収と、不確実な実行枠の再利用拒否を追加しています。
Linux・FreeBSDの隔離起動候補では、実行枠の確認と保存を含む最初のPTY応答を最長10秒待ちます。
Broker停止時は既存の認証も無効になります。再起動だけで古いチケットや認証を復活させず、ゲームへ入り直して新しい認証を取得する設計です。停止・復旧時の追加検証は開発中で、実行枠の予約や残存ソケットを自動削除する運用は提供しません。
設定・準備状態の検査とFreeBSD用サービス定義を用意しています。サービス定義は通常の起動ディレクトリとは別に配置し、パッケージ導入だけでは起動・有効化しません。
Linuxでは固定起動ラッパーと専用SELinuxドメインを用意しています。作業ディレクトリは所有者・祖先の権限・シンボリックリンクも起動前に検査します。常駐・Enforcing検証の完了前には運用可能とは扱いません。独立した安全性レビューには残件があります。実ゲームとの結合結果も検証した組み合わせに限定され、任意のゲームや本番運用を保証しません。公開済みの利用可能機能として本番へ導入しないでください。

候補Brokerの接続枠は、常時接続する発行元と短時間のチケット照会を分けています。
発行元が上限に達しても正当な照会を受け付けるための修正であり、認証・期限・一回限りの消費条件は変えません。
ホスト全体の資源枯渇や悪意ある接続洪水への耐性まで保証するものではありません。

次期候補では、同じ隔離実行枠の繰り返し利用によって認証の受付履歴が増え続けないよう、
監督プロセスの世代と実行枠ごとの連番で再使用を防ぎます。会員・BBSセッション情報は維持します。
Brokerを先に更新し、対応する起動サービスと組み合わせます。古いBrokerに新しい起動サービスを
接続した場合は拒否し、自動的に旧方式へ戻しません。

**Solarisの認証付きDoorは正式対応を延期しています。** 従来の通常Doorは引き続き使えます。認証付きの起動サービスと無効状態のSMF定義は、明示的に選んだ開発用ステージングに限って配置します。通常配布には含めません。

過去のSolaris隔離試験では、模擬ゲームの正常終了、切断、認証未完了時の拒否、Broker停止時の拒否を確認しました。Broker復旧後の再入場、配布物からの導入・起動・復旧、実ゲームの動作は、この記録や通常Door・内蔵SSHの試験からは判断できません。

Solarisでは基本権限への制限だけでは別UID/GIDへの切替を防げないことを検証済みです。
そのため、この方式による認証付きDoorの起動は許可しません。別の隔離方式が必要です。
開発用の権限試験は一般向けパッケージの起動手順には含めず、検証機での別途承認が必要です。


次期候補の起動サービスで `LINER_DOOR_DIAGNOSTICS=1` を明示した場合は、
Door起動の各段階と経過ミリ秒を記録できます。既定では無効です。
認証情報・入力内容は記録せず、この診断を有効にしても起動期限や権限は変更しません。
