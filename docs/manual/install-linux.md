# Linuxへの導入

Rocky Linux 10.2ではRPM、Rocky Linux 9ではソース構築の手順を選びます。RPMの `/usr` とソース配置の `/usr/local` を混同しないでください。

## 32bit配布候補の識別

正式に配布された32bitパッケージを使う場合は、対象ディストリビューションとCPUを照合してから導入します。更新・削除の前に、設定とデータ、SSHホスト鍵、リンク鍵を[バックアップ](backup-recovery.md)してください。

- Debian 12 i386は `dpkg --print-architecture` が `i386` の環境です。`dpkg-deb --info` で `~deb12_i386.deb` の本体と、同じ版の `~deb12_all.deb` の追加パッケージを確認し、必要な本体・Web・リンクを `apt install ./ファイル名.deb` に明示します。任意のAppArmor追加DEBには4.0以上が必要です。Debian 12標準の3.0.8では導入できません。
- openSUSE Tumbleweed i586は `rpm -qpi` で `.suse.i586.rpm` の本体と、同じ版の `.suse.noarch.rpm` の追加パッケージを確認し、`zypper install ./ファイル名.rpm` で導入します。検証されたTumbleweedスナップショットは配布証跡を参照します。

v0.78候補のDebian 12 i386では、本体・Web・局間リンクの3サービスが対象です。Bookworm標準のAppArmorで追加ポリシーをEnforceする構成は未検証です。配布用の証跡は `x86-acceptance/debian12-i386/X86-ACCEPTANCE.json` です。

openSUSE Tumbleweed i586のv0.78候補は新規導入向けです。同じ版の再導入、削除後の再導入、設定と保存データの読み戻しは同版の受入票で確認してください。v0.76.4からの更新は未検証です。v0.77からの更新やAppArmorの強制適用もこの試験範囲に含みません。配布セットの `x86-acceptance/opensuse-tumbleweed-i586/X86-ACCEPTANCE.json` にビルド時のスナップショットとサービス試験時のスナップショットが記録されます。

更新は同じ配布先のパッケージを使い、起動と再起動は管理者が行います。削除後に再導入する場合は、データとローカル設定の所在を確認してからサービスを起動します。検証中の候補と正式版は、配布セットの検証結果で判別してください。

## RPMによる導入

## 配置とサービス

| 内容 | 配置 |
|---|---|
| 本体 | `/usr/sbin/liner-notes` |
| 管理ツール | `/usr/bin/liner-notes-admin` など |
| HELP・バナー | `/usr/share/liner-notes/` |
| 設定 | `/etc/liner-notes/` |
| BBSデータ | `/var/lib/liner-notes/` |
| BBS利用ログ | `/var/log/liner-notes/` |
| サービスログ | systemd journal |
| unit | `/usr/lib/systemd/system/liner-notes*.service` |
| Webの一時領域 | `/var/lib/liner-notes-web/` |
| リンクDB・鍵 | `/var/lib/liner-notes-link/` |
| リンク管理ソケット | `/run/liner-notes-link/control.sock` |

RPMはサービスアカウントを作りますが、サービスの有効化・起動・更新時の再起動を
自動実行しません。設定・HELP・バナー・Webテンプレートは`%config(noreplace)`です。
新しい標準設定との違いは`.sample`と、RPMが作る`.rpmnew`を確認してください。
削除時も会員・記事・保管庫とアカウントを消しません。変更済み設定はRPMにより
`.rpmsave`に退避される場合があります。

## 新規導入

以下は **v0.78の正式公開後** に、配布セットのRocky Linux用RPMとチェックサムを確認してから実行する例です。依存パッケージを解決できる状態で、必要なRPMだけ指定します。
Web用`python3-aiohttp`は検証機ではEPELから、`python3-cryptography`はbaseosから導入しました。
RPMスクリプトでpipや外部ネットワークからライブラリを取得することはありません。

```sh
dnf install ./liner-notes-0.78-*.x86_64.rpm
# 必要な場合のみ追加する（debuginfo/debugsourceは通常不要）。
dnf install ./liner-notes-web-0.78-*.x86_64.rpm
dnf install ./liner-notes-link-0.78-*.x86_64.rpm

systemctl start liner-notes
systemctl status liner-notes
journalctl -u liner-notes -n 50
```

本体の引数は`/etc/liner-notes/liner-notes.env`の`LINER_NOTES_OPTIONS`です。
初期値は127.0.0.1:2222。管理者の作成・公開設定は[FreeBSDへの導入](install-freebsd.md)の
BBS内の手順に従ってください。公開前にOSのファイアウォールも確認します。
起動確認後、OS起動時にも開始する場合だけ`systemctl enable liner-notes`を実行します。

Webは`/etc/liner-notes/web/web.toml`を編集します。初期値はlocalhostのHTTP確認用で、
外部HTTPS公開時には`origin`を公開URL、`secure_cookies = true`に変更してください。
既存Webサーバーとの接続は[WebUIとApacheの構成・差し替え](web-server.md)を参照します。

```sh
systemctl start liner-notes-web
journalctl -u liner-notes-web -n 50
```

リンクは鍵・相手・共有ボード・専用BBS会員を設定するまで起動できません。
[共有ボードの管理・保守](link-operations.md)を参照してください。
SELinuxを無効にして解決する手順は採用しません。なお本体サービスは検証環境で
`unconfined_service_t`として動作しました。専用のSELinux制約ポリシーを追加したという意味ではありません。

### 任意SELinux RPMと配布候補の確認

0.75の `liner-notes-selinux` は本体とは別に導入する任意RPMです。本体の版と
ポリシーの版は独立しています。0.75と同じソースから生成・検証した任意RPMは
`liner-notes-selinux-0.3.1-1.el10.noarch.rpm` です。40桁のソースSHAが本体と一致することを確認します。
0.75の標準配布セットへの追加ではなく、[Rocky SELinux policyの成果物](https://github.com/matsuotakeshi/liner-notes/actions/runs/45773929619/artifacts/15095585628)として提供します。
専用ドメインの動作検証とラベルの扱いは[SELinuxの運用](security.md)を参照してください。

v0.78候補の追加RPMは `liner-notes-selinux-0.3.1-2.el10.noarch.rpm` です。Rocky 10.2の最低基準は `selinux-policy-targeted 42.1.18-4.el10_2.4` です。事前に `rpm -q selinux-policy-targeted` と `getenforce` を確認してください。旧v0.76.4の配布ポリシーはこの10.2基準で登録に失敗します。10.2の新規導入は新RPMを直接使用し、正常導入済みの旧版からの更新はRocky 10.3で検証します。

正式候補のRelease Setに含まれる `freebsd15`・`rocky10`・`debian13` 候補は従来どおりです。
任意RPMは `rocky10-selinux/` へ分け、独立した `RELEASE-MANIFEST.json`、`SHA256SUMS`、
`BUILD-INFO.txt`とともに確認します。manifestの版は実RPMのVERSION-RELEASEです。
検査ではRPMヘッダーの名前・版・noarch属性、ファイルサイズ・SHA-256、全候補の
ソースSHAを照合します。RPMを実行・導入する検査ではありません。v0.78の照合では、配布RPM内のモジュールと実機受入記録、旧版更新記録を突き合わせます。任意RPMを確認する環境には
`rpm`とlibarchiveの`bsdtar`が必要です。既存3OSだけの検査には必要ありません。

```sh
python3 scripts/verify_release_set.py --root candidates \
  --source-sha "$SOURCE_SHA" --require-selinux --output RELEASE-SET.json
```

`SOURCE_SHA`には確認対象の正式候補の完全なコミットSHAを指定します。
`--require-selinux`指定時は、任意RPMが未生成・欠落・不一致なら失敗します。
省略時も候補ディレクトリが存在すれば検証し、不正な候補を無視しません。
候補がない場合、結果の`components`は空で「ポリシーRPMを検証していない」と表示します。
存在しない配布物を、同梱済み・検証済みとして扱わないでください。

GitHub ActionsのRelease Set Verificationは、同じmainコミットで成功したSELinuxワークフローの
候補がある場合に追加検証します。手動実行の`require_selinux=true`は生成と検証を必須にします。
未生成の場合は、同じSHAに対してRocky SELinux policyをmainから実行してから再確認します。
結果の`components.rocky10-selinux`には独立版、ソースSHA、RPMのサイズとハッシュを残します。
候補の検証・公開は、本番へのポリシー導入や既存ラベル変更を許可するものではありません。

## 更新

1. 外部管理ツールでデータをバックアップし、現在のRPMと設定を保存します。
2. 必要な本体・追加RPMを同じ版にそろえて`dnf upgrade ./対象RPM...`を実行します。
3. 設定の差分を確認し、利用者への告知後にサービスを再起動します。
4. ログイン、記事、メール、保管庫、Web、Doorの利用確認を行います。

インストール済みファイルが新しくなっても、動作中プロセスは再起動まで旧実行ファイルです。
ソース配置版から切り替える場合は、`systemctl show liner-notes -p FragmentPath`で
`/etc/systemd/system`や`/usr/local/lib/systemd/system`にある旧unitが優先されていないか
確認してください。RPMは既存の別配置unitを削除しません。

## ソースからの構築・配置

## ビルド

タグ `v0.78` を指定する例は正式公開後に実行します。管理者で依存パッケージを導入します。Python 3.11はOS標準Pythonを置換せず、明示的に指定します。

```sh
sudo dnf install clang gcc make openssl-devel sqlite-devel libssh-devel python3.11 git tar gzip telnet
git clone --branch v0.78 https://github.com/matsuotakeshi/liner-notes.git
cd liner-notes
make CC=clang PYTHON=python3.11
```

一般ユーザーで試運転できます。

```sh
mkdir -m 700 trial
./runtime --telnet --menu --lang ja 2222 trial/notes.dat trial/members.dat
```

別端末から`telnet localhost 2222`で接続します。Telnetは暗号化されません。外部公開前に管理者登録・接続経路を設定してください。

## インストール

```sh
sudo make CC=clang PYTHON=python3.11 install-linux
```

`PREFIX`の既定値は`/usr/local`です。`DESTDIR`を指定した配置確認もできます。プログラムは`sbin/liner-notes`、管理コマンドは`bin/liner-notes-*`、外部文書は`share/liner-notes`へ入ります。Linuxの設定は`/etc/liner-notes`、データは`/var/lib/liner-notes`、利用者・チャットログは`/var/log/liner-notes`を使います。daemonの標準出力・エラーはjournalへ出します。

インストーラーは既存の設定・メニュー・HELP・バナー・unitを保持し、新しい配布内容を`.sample`へ書きます。会員データの作成、サービス開始、既存DBの変換は行いません。

初回だけ、サービス用ユーザーとデータディレクトリを作ります。

```sh
getent passwd liner_notes || sudo useradd --system --home-dir /var/lib/liner-notes --shell /sbin/nologin liner_notes
sudo install -d -o liner_notes -g liner_notes -m 700 \
  /var/lib/liner-notes /var/lib/liner-notes/spool /var/log/liner-notes
sudo systemctl daemon-reload
sudo systemctl start liner-notes
sudo systemctl status liner-notes
sudo journalctl -u liner-notes -n 50
```

`/etc/liner-notes/liner-notes.env`の`LINER_NOTES_OPTIONS`で引数を設定します。systemdが読む環境ファイルであり、シェルスクリプトではありません。`$(...)`や環境変数を使ったシェル展開はしません。すべてのオプションをポート番号より前に記載してください。

初期値は127.0.0.1:2222です。まず会員を登録し、その会員番号を`/etc/liner-notes/admins.conf`へ1行で記載します。所有者root、グループliner_notes、モード0640とし、`LINER_NOTES_OPTIONS`へ`--admins /etc/liner-notes/admins.conf`を追加して再起動します。新規の最初の会員は通常1ですが、表示された実際の番号を確認してください。外部待受が必要なら`--bind`も変更し、必要なポートだけファイアウォールで開放します。

動作確認後、自動起動を有効にします。

```sh
sudo systemctl enable liner-notes
```

このunitは前景で動くruntimeをsystemdが監視します。独自PIDファイルやFreeBSDのrc.dは使いません。ゲームはrootでは動かさず、サービス用ユーザーの権限で実行します。

## 保管庫・ZMODEM

```sh
sudo -u liner_notes /usr/local/bin/liner-notes-vaultctl init /var/lib/liner-notes/vault
```

`LINER_NOTES_OPTIONS`へ`--vault-dir /var/lib/liner-notes/vault`を追加します。ZMODEM用のlrz/lszは別途必要です。LP64のCRC修正を含む0.13.1は、従来と同じ`python3.11 scripts/build-lrzsz.py 新しいビルド先`で構築できます。既存のビルド先は上書きしません。

0.75の取得補助では、公式アーカイブの通信失敗を最大3回まで再試行します。
TLS証明書の検証失敗・SHA-256不一致・サイズ上限超過はそのままエラーとし、検査を省略しません。
事前取得とビルドを分ける場合は次を使用します（`--download-archive`は0.75で追加）。

```sh
python3.11 scripts/build-lrzsz.py --download-archive cache/lrzsz-0.13.1.tar.gz
python3.11 scripts/build-lrzsz.py 新しいビルド先 --archive cache/lrzsz-0.13.1.tar.gz
```

固定SHA-256は `112f91059fbd118e016d800c1a5c5a1702e965d8b9bfbda6015e44e20bfb93c9` です。
既存の取得ファイルも毎回照合し、不一致の場合は自動上書きせず停止します。
CIではこの原本だけをキャッシュし、各OSのバイナリは従来どおりビルド・転送試験します。


サービスが実行できる場所へ配置し、環境ファイルの`LINER_NOTES_LRZ`と`LINER_NOTES_LSZ`へ絶対パスを書きます。unitの`ProtectHome=yes`により、サービスからユーザーのホームディレクトリは参照できません。例えば`/opt`配下に配布物一式を配置してください。上流ソースとライセンスも保管します。

```sh
sudo -u liner_notes /usr/local/bin/liner-notes-check-resume \
  /実際の場所/bin/lrz /実際の場所/bin/lsz \
  --receipt /var/lib/liner-notes/lrz-resume.json
```

成功後、`LINER_NOTES_OPTIONS`へ`--zmodem-helper /usr/local/bin/liner-notes-zmodem`を追加して再起動します。繰り返し検証しても既存記録は安全に再利用・更新されます。ディストリビューション付属lrzszの再開可否を、パッケージ名だけで判断しません。

## ドアゲーム

ゲームを使用する場合は、`/etc/liner-notes/doors.conf`のサンプルを編集し、`LINER_NOTES_OPTIONS`へ`--doors /etc/liner-notes/doors.conf`を追加します。ゲーム用作業ディレクトリをサービス所有者で作成してください。付属サンプルは`/usr/local/share/liner-notes/scripts/door_guess.py`です。Windows/DOS用ゲームの互換実行は含みません。

## COMと共有ボードリンク

COMは `liner-notes-serial --platform linux` を使用します。速度・デバイス・
モデムの設定は [COM・Hayesモデム接続](serial-connector.md) を参照してください。
共有ボードは専用Python環境へ依存を入れ、BBSとは別ユーザーで実行します。
ソースディレクトリでの準備例です。

```sh
sudo python3.11 -m venv /opt/liner-notes-link-python
sudo /opt/liner-notes-link-python/bin/pip install -r link-requirements.txt
```

[共有ボードの設定手順](links.md)中の `liner-notes-link` は、この構成では
`/opt/liner-notes-link-python/bin/python /usr/local/share/liner-notes/scripts/link_service.py`
に置き換えます。設定は `/etc/liner-notes/link.toml`、保存先は
`/var/lib/liner-notes-link` 等を使います。鍵・接続先を設定する前に自動起動しません。
システム標準Pythonへ追加パッケージを入れる必要はありません。


## Debian 13向けパッケージ（検証用）

Debian 13（trixie）amd64用に、本体・Web・リンクの3パッケージを生成できます。配置はRPMと同じ `/usr`、`/etc/liner-notes`、`/var/lib/liner-notes` です。Webには `python3-aiohttp >= 3.11`、リンクには `python3-cryptography >= 43` が必要です。Debian 12やUbuntuへの同一DEBの流用は検証していません。

開発用の `Debian / Ubuntu Build and Test` では、Debian 13・Debian 12・Ubuntuを個別に選び、ソースからのビルドと回帰試験を実行できます。定常CIの対象はDebian 13です。

使い捨てのDebian 13環境で次を実行します。

```sh
apt-get update
apt-get install -y build-essential debhelper clang libssl-dev libsqlite3-dev libssh-dev python3
dpkg-buildpackage -b -us -uc
```

設定はconffileとして保持し、会員データや鍵をパッケージへ含めません。パッケージ処理でサービスを自動起動・停止・再起動しません。既存データの初期化も行いません。Gitのソースだけから生成する場合はMarkdown版マニュアルが入り、HTML生成済みの配布ソース・CI候補ではHTMLも同梱します。

CIの同一ソースによるパッケージリビジョン更新試験は、設定・合成SQLiteデータ・ダミー鍵の保持確認です。旧版からの実データ移行、動作中サービスの無停止更新、バックアップからの復旧を保証するものではありません。DEBは検証候補として扱い、本番更新は別途判断してください。

Debian 13のパッケージをCIで新たに生成する際は、導入済みdoctorモジュールに対して正常・破損設定、権限、WAL、秘密情報の非表示を含む全診断回帰を実行します。導入済みBBSが作ったblocks/structured形式の合成DBを導入済みCLIで検査し、内容・mode・更新時刻・ファイル一覧が変わらないことも確認します。既定設定の`--check-doors`検査と合わせ、ログとソースSHAを`doctor-debian13-evidence` Artifactへ保存します。これは使い捨てコンテナでの検証であり、Debian実機のsystemd常駐・再起動試験とは区別します。

## 任意のAppArmor DEB

任意導入の `liner-notes-apparmor` は、同じ版の本体DEBと別途導入します。
Debian 13 amd64の標準DEB配置を対象とします。Debian 12・Ubuntuに同じDEBを導入する手順は未検証です。

```sh
sudo apt install apparmor apparmor-utils
sudo aa-status
pkg_version=$(dpkg-query -W -f='${Version}' liner-notes)
sudo apt install "./liner-notes-apparmor_${pkg_version}_all.deb"
sudo apparmor_parser -Q -K /etc/apparmor.d/liner-notes
sudo apparmor_parser -r -K /etc/apparmor.d/liner-notes
```

パッケージは名前付きプロファイルとテンプレートを置きます。
既存サービスの有効化、制約の適用、再起動は管理者が行います。
本体用の例を選ぶ場合は、既存のサービス定義とdrop-inを先に確認します。

```sh
sudo systemctl cat liner-notes.service
sudo install -d -m 0755 /etc/systemd/system/liner-notes.service.d
conf=/etc/systemd/system/liner-notes.service.d/90-apparmor.conf
sudo test ! -e "$conf" &&
  sudo install -m 0644 /usr/share/liner-notes-apparmor/systemd/liner-notes.service.conf "$conf"
sudo systemctl daemon-reload
sudo systemctl restart liner-notes.service
pid=$(systemctl show -p MainPID --value liner-notes.service)
test "$pid" -gt 0 && sudo cat "/proc/$pid/attr/current"
```

`liner-notes (enforce)` を確認してからログイン・保存・転送を確認します。
転送を使う場合は先に `liner-notes-transfer` を構文検査してロードします。
Web・リンク・Doorでは対応するプロファイルとテンプレートを個別に選びます。
特権Door起動サービスとBrokerのベースunitは、既存の隔離導入手順に従って管理者が設置します。
[RockyのSELinuxとDebianのAppArmor](security.md)、
[停止・解除](operations.md)も参照してください。

一般Doorを専用UIDで運用する場合は、[一般Doorの共通UID隔離](external-games.md#shared-door-isolation)を参照してください。Linuxではcgroup v2を委譲した付属systemdサービスと、導入済みのSELinux・AppArmorの設定を使います。
