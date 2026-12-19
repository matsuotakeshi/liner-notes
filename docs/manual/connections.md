# Telnet公開・ポート23・SSH

<a id="public-telnet"></a>

## 外部公開

管理者登録、送受信、初期バックアップが終わったら外部待受へ変更します。

```sh
sysrc liner_notes_bind=0.0.0.0
service liner_notes restart
sockstat -4l -P tcp -p 2222
```

これは全IPv4アドレスでの待受です。特定のアドレスだけで公開したい場合は、そのIPv4アドレスを指定します。IPv6待受を追加する設定ではありません。

使用中のファイアウォールでTCP 2222を許可します。NATがある場合は転送先をBBSサーバーへ合わせ、DNSのAレコードが公開先を指していることを確認します。既存のファイアウォール設定全体を置き換える必要はありません。

**別の端末**から次を実行します。

```sh
telnet bbs.example.org 2222
```

Telnetは暗号化されません。BBS用のパスワードを他サービスと共用しないでください。暗号化された入口にはOSのOpenSSHを使えます。すでにSSHでログインできるOSアカウントなら、クライアントから次の形で接続します。

```sh
ssh -t OSアカウント@bbs.example.org /usr/local/bin/liner-notes-ssh 2222
```

この入口はBBS内蔵SSHではなく、sshdやOSアカウントを自動設定しません。OSの `liner_notes` はサービス専用なので、利用者のSSHログイン用には使いません。SSH経由のファイル転送は、使用する端末でも別途確認してください。

### 標準のTelnetポート23で待ち受ける

2222で起動できても、通常のサービスユーザーには1024未満のポートをbindする権限がありません。`liner_notes_run_user=root`へ変えるとDoorゲームも使えなくなります。FreeBSDでは `mac_portacl` でサービスのUIDにTCP 23だけを許可できます。**すでに23で動いている環境では、このOS設定を変更する必要はありません。**

まず現在の待受と設定を確認します。

```sh
sockstat -4l -P tcp -p 23
id liner_notes
sysctl net.inet.ip.portrange.reservedlow net.inet.ip.portrange.reservedhigh
kldstat -m mac_portacl || kldload mac_portacl
sysctl security.mac.portacl
```

以下は通常の新規ホストで、既定の低番号ポート保護をMACポリシーへ置き換える例です。既存のMAC・jail・他サービスのポート制御があるホストでは、その運用規則と統合してください。`reservedhigh=0`だけを先に設定せず、MACの保護と許可規則を有効にしてから変更します。許可は実行ファイル名ではなくUIDに結び付きます。[FreeBSD mac_portacl(4)](https://man.freebsd.org/cgi/man.cgi?query=mac_portacl&sektion=4)の仕様に基づきます。

```sh
(
  set -eu
  LN_UID=$(id -u liner_notes)
  LN_RULE="uid:${LN_UID}:tcp:23"
  LN_RULES=$(sysctl -n security.mac.portacl.rules)
  case ",$LN_RULES," in
    *",$LN_RULE,"*) ;;
    *) LN_RULES="${LN_RULES:+$LN_RULES,}$LN_RULE" ;;
  esac
  sysctl security.mac.portacl.rules="$LN_RULES"
  LN_HIGH=$(sysctl -n security.mac.portacl.port_high)
  if [ "$LN_HIGH" -lt 1023 ]; then sysctl security.mac.portacl.port_high=1023; fi
  sysctl security.mac.portacl.suser_exempt=1
  sysctl security.mac.portacl.enabled=1
  sysctl net.inet.ip.portrange.reservedhigh=0
)
```

次に再起動後も有効になるよう、既存設定を保存してから永続化します。

```sh
LN_OS_BACKUP=$(mktemp -d /root/liner-notes-port23.XXXXXXXX)
for LN_FILE in /boot/loader.conf /etc/sysctl.conf; do
  if [ -f "$LN_FILE" ]; then cp -p "$LN_FILE" "$LN_OS_BACKUP/$(basename "$LN_FILE")"; fi
done
sysrc -f /boot/loader.conf mac_portacl_load=YES
sysctl security.mac.portacl.rules security.mac.portacl.port_high
ee /etc/sysctl.conf
```

`/etc/sysctl.conf`の同名項目を編集します。重複して追記せず、**rulesには上で確認した全既存規則を含めます**。64964は既定UIDの例です。既存の `port_high` が1023より大きければ、その値を維持します。

```text
security.mac.portacl.port_high=1023
security.mac.portacl.suser_exempt=1
security.mac.portacl.rules=uid:64964:tcp:23
security.mac.portacl.enabled=1
net.inet.ip.portrange.reservedhigh=0
```

ここでは実行中の値はすでに変更済みなので、BBSのポートを変更して確認します。

```sh
sysrc liner_notes_port=23
service liner_notes restart
service liner_notes status
sockstat -4l -P tcp -p 23
telnet 127.0.0.1 23
```

正常ならruntimeが23で待ち受け、メニューが表示されます。外部公開する場合はTCP 23のファイアウォール・NATも揃えます。WebUIを導入済みなら `web.toml` の `[bbs] port=23` も変更し、Webサービスを再起動します。保守時間にOS再起動後の状態も確認してください。設定途中で失敗した場合は2222へ戻してBBSを再起動し、MAC設定を無条件に解除することは避けます。

## SSH経由の入口

FreeBSDの既存OpenSSHへ `ssh -t account@host 'liner-notes-ssh 2222'` のように接続します。ラッパーは `/usr/bin/telnet` を使い、同一ホストのIPv4ループバックへつなぎます。BBS専用SSHサーバーではありません。SSHアカウントの制限は設置者がOpenSSH側で管理し、BBS会員認証は別に行います。

TTYが必要です。ラッパーはシェルエスケープと.telnetrcを無効にしますが、OSアカウント自体のシェル権限を制限する代わりにはなりません。Linuxのtelnetオプション互換は保証しないため、FreeBSD向け入口として扱います。

## Telnetと端末サイズ

本体はTelnet BINARY・NAWS等を扱います。バイナリ転送は対応端末を使用し、単純なソケット試験とTelnet対応試験を混同しません。NAWSで通知した幅・高さを通常画面とDoor PTYへ反映します。サイズ範囲とDoor側の実装は[Door](external-games.md)を参照してください。直接待受はIPv4で、IPv6直接待受は提供しません。


## 内蔵SSHとの区別

v0.78の内蔵SSHは、libssh対応で構築したBBSを明示的に設定すると利用できます。既定では無効です。
BBS会員のパスワード・公開鍵で認証します。既存のOS sshdは独立して運用できます。
FreeBSD portsでは `SSH` オプションで有効にします。同梱のFreeBSD pkgの構成は
[FreeBSDへの導入](install-freebsd.md#install-package)を参照してください。RPMとDEBはlibsshを使って構築します。
詳細な構築・設定・OS別の検証はリポジトリ内の `docs/development/ssh/SSH_TRANSPORT.md` を参照してください。

受入試験では、実行ファイルの構築、暗号化接続、SELinux Enforcing環境での運用を個別に確認します。
FreeBSD・SolarisではOS向けに準備したPython依存ライブラリを試験専用環境から参照し、
CI自身はOSパッケージを追加・更新しません。試験用ライブラリの不足だけで接続試験を
省略したり、SSH対応済みと判定したりしません。

開発用の `Embedded SSH Native Acceptance` では、Debian 12とUbuntuを個別に選択できます。既定の `all` はFreeBSD・Rocky Linux・Debian 13を検証します。


## 内蔵SSHを有効にする

内蔵SSHはBBS自身が待ち受ける別の入口です。既定の `ssh-port` は `0` で無効です。OSの `sshd`、OSログイン、既存のTelnetポートとは別に設定します。ログイン名とパスワードは**BBSの会員**のものを使います。SSH接続で利用できるのはBBS画面で、OSのシェルやSFTPではありません。

### 1. ビルドと鍵を確認

libssh対応でビルドした本体が必要です。v0.78の標準FreeBSD 15 amd64用pkgはSSHを含まない構成、FreeBSD 14 i386用pkgはSSHを含む構成です。手元のpkgは `pkg query '%Ok %Ov' liner-notes` で `SSH` を確認してください。Portsから構築する場合は既存の `OPTIONS_SET` に `SSH` を加え、他に必要なオプションを維持します。RPM・DEBはlibssh対応です。Solarisの標準配布パッケージには内蔵SSHが含まれないため、設定だけでONにはできません。Solarisで使う場合はlibssh対応の独立ビルドとテストが必要です。

専用のSSHホスト鍵を用意します。以下は**まだ存在しない専用ディレクトリ**を使う例です。既存の鍵がある場合は再生成・上書きせず、それを安全に保管して使用してください。FreeBSDは通常 `/usr/local/etc/liner-notes`、Linux・Solarisは `/etc/liner-notes` です。実際のサービスユーザーや配置が異なる場合は読み替えます。

```sh
# FreeBSDの例。Linuxは親ディレクトリを /etc/liner-notes に変更
sudo install -d -o liner_notes -g liner_notes -m 0700 /usr/local/etc/liner-notes/ssh-host-keys
sudo -u liner_notes ssh-keygen -t ed25519 -N '' -f /usr/local/etc/liner-notes/ssh-host-keys/ssh_host_ed25519_key
sudo -u liner_notes ssh-keygen -lf /usr/local/etc/liner-notes/ssh-host-keys/ssh_host_ed25519_key.pub
```

SolarisではOS付属の `install` のオプションが異なる場合があります。新規ディレクトリを `mkdir` で作り、`chown liner_notes:liner_notes` と `chmod 700` を行ってから、上記と同じ `ssh-keygen` を `/etc/liner-notes/ssh-host-keys` のパスで実行します。

秘密鍵は通常ファイルで、所有者はrootまたはBBS実行ユーザー、グループ・その他の権限はなし、BBS実行ユーザーから読み取り可能である必要があります。ディレクトリも信頼できないユーザーが書き換えられないようにします。鍵の指紋を安全な経路で接続利用者に伝え、秘密鍵は非公開でバックアップします。既存のOS sshdの鍵は流用しません。同じ実行ユーザーで動く通常Doorからは鍵が読めるため、Doorの信頼と隔離も確認してください。

### 2. 待受を設定

次の例は**同じサーバー内からの試験用**です。`127.0.0.1` は外部から接続できません。TCP `2223` が空いていることを先に確認し、既存のBBS設定は保持します。

FreeBSDでは `/etc/rc.conf` の同名行を編集します。無ければ追加します。

```sh
liner_notes_ssh_port="2223"
liner_notes_ssh_bind="127.0.0.1"
liner_notes_ssh_host_key="/usr/local/etc/liner-notes/ssh-host-keys/ssh_host_ed25519_key"
```

Linuxでは `/etc/liner-notes/liner-notes.env` の**既存の** `LINER_NOTES_OPTIONS` を編集し、Telnetのポート番号より前に次を追加します。行全体をこれだけに置き換えません。

```text
--ssh-port 2223 --ssh-bind 127.0.0.1 --ssh-host-key /etc/liner-notes/ssh-host-keys/ssh_host_ed25519_key
```

Solarisでは、libssh対応の本体を別途用意した場合に限り `/etc/liner-notes/solaris.json` の既存の `arguments` 配列で、Telnetのポートより前に次の要素を追加します。`program`・既存の引数・データパスは維持します。

```json
"--ssh-port", "2223", "--ssh-bind", "127.0.0.1", "--ssh-host-key", "/etc/liner-notes/ssh-host-keys/ssh_host_ed25519_key"
```

既定の認証試行数は6回、認証開始からシェル開始までの制限は60秒です。調整にはFreeBSDの `liner_notes_ssh_attempts` / `liner_notes_ssh_timeout`、または各OSの `--ssh-attempts` / `--ssh-timeout` を使います。範囲はそれぞれ1〜20回、1〜300秒です。公開鍵一覧は任意で、指定してもパスワード認証は無効になりません。[全設定の対応表](configuration-os-map.md)を参照してください。

### 3. 設定確認と接続

変更前の設定を保存し、利用者に影響しない時間に再起動します。Solarisは先にSMFの設定検査を行います。

```sh
# FreeBSD
sudo service liner_notes restart
sudo service liner_notes status
sockstat -4l -P tcp -p 2223

# Linux
sudo systemctl restart liner-notes
sudo systemctl status liner-notes
ss -ltn 'sport = :2223'

# Solaris（libssh対応本体と登録済みSMFを使用する場合）
sudo -u liner_notes /opt/liner-notes/libexec/liner-notes-smf check /etc/liner-notes/solaris.json
sudo svcadm restart svc:/application/liner-notes:default
svcs -xv svc:/application/liner-notes:default
```

SSHクライアントから `ssh -tt -p 2223 BBS会員ID@127.0.0.1` で接続し、表示されたホスト鍵の指紋が先ほど確認したものと一致することを確認します。パスワードはBBS会員のものです。`127.0.0.1` の例はサーバー自身で接続する場合です。

外部から接続する場合は、`ssh_bind` / `--ssh-bind` を対象のIPv4アドレスに変更し、別端末から確認します。`0.0.0.0` は全IPv4アドレスへの待受です。使用するファイアウォール・NATと、SELinuxやAppArmorを導入している場合のポート・鍵のアクセス許可を既存の運用に合わせて確認します。[セキュリティ設定](security.md)を参照してください。停止する場合はSSHポートを `0` に戻し、本体を再起動します。

起動しない場合はサービスログでSSH対応ビルド、ポート競合、鍵の所有者・権限、設定の位置を確認します。既存のOS sshdやデータベースを初期化する必要はありません。

### 公開鍵認証を追加する場合

パスワード認証に加え、BBS会員番号と公開鍵の対応一覧を指定できます。会員の公開鍵から `python3 scripts/ssh-key-fingerprint.py 会員番号 公開鍵ファイル` で行を生成し、管理者が保護した一覧ファイルに保存します。FreeBSDは `liner_notes_ssh_member_keys`、Linux・Solarisは `--ssh-member-keys` で一覧の絶対パスを指定します。番号はOSのUIDではなくBBSの会員番号です。公開鍵そのものや秘密鍵、OpenSSHの `authorized_keys` 構文をそのまま一覧に書かないでください。ファイルの所有・書込権限に問題があると鍵認証は拒否されます。
