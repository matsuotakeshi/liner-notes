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

パスワード入力に進むと接続が切れる場合は、端末がサーバー側のエコー要求（WILL ECHO）に DO ECHO で応答する設定か確認してください。秘密入力の文字はサーバーから送り返しません。端末サイズの通知（NAWS）がない場合は現在のサイズを保ちます。

If the connection closes at a password prompt, check that your Telnet client answers WILL ECHO with DO ECHO. The server does not echo secret input. Without a window size report (NAWS), the current dimensions stay in effect.

本体はTelnet BINARY・NAWS等を扱います。Telnetでファイルを転送するときは送受信の両方向でBINARYを有効にしてください。転送中に片方向でも無効にすると、次のバイナリ受信処理で接続が切れます。バイナリ転送は対応端末を使用し、単純なソケット試験とTelnet対応試験を混同しません。NAWSで通知した幅・高さを通常画面とDoor PTYへ反映します。サイズ範囲とDoor側の実装は[Door](external-games.md)を参照してください。直接待受はIPv4で、IPv6直接待受は提供しません。


## 内蔵SSHとの区別

v0.79以降の標準ビルドは内蔵SSHを含みます。インストールや更新だけでは待受を開始しません。
局が専用ホスト秘密鍵とポートを設定すると、会員はBBSのIDとパスワードでログインできます。
会員側の鍵の作成や登録は不要です。局が `--ssh-member-keys` を指定した場合は公開鍵も併用できます。
OSのsshdやOSアカウントの設定は変わりません。

例えば局がループバックで2223番を設定した場合、同じホストから
`ssh -tt -o PreferredAuthentications=password -p 2223 alice@127.0.0.1`
で接続できます。`alice` は会員IDに置き換えます。初回は局のホスト鍵の指紋を確認し、
パスワードは接続後の入力欄で入力します。

Starting with v0.79, standard builds include SSH. The listener stays off until the operator
configures a dedicated host key and port. Sign in with your BBS ID and password.
Member keys are optional. The BBS does not change OS accounts or the system SSH service.

会員公開鍵一覧には、会員の内部番号と公開鍵のSHA-256指紋を空白で区切って1行ずつ書きます。指紋は小文字の16進数64桁です。行末のコメントは空白の後に `#` で始めます。一致した行より後に書式の誤りがあっても、一覧全体で認証を拒否します。

Each member key entry contains the numeric member ID and the public key’s SHA-256 fingerprint, separated by whitespace. Use 64 lowercase hexadecimal digits. Start an optional trailing comment with whitespace and `#`. A malformed entry invalidates the entire list, even after a matching entry.

認証を待つ間に会員資格が失効した場合、内蔵SSHはログインを許可しません。再接続して同じ回線番号が割り当てられても、前の接続の認証結果は引き継ぎません。

The built-in SSH service rejects a login if the account is revoked during authentication. Reusing a connection slot does not transfer the previous session’s authentication result.

内蔵SSHでは、接続ごとに1つのセッションで端末（PTY）を要求してから対話を開始します。
画面サイズの変更には既存の端末のサイズ変更通知を使います。2つ目のセッションや
端末の再割り当て、OSコマンドの実行、SFTP、ポート転送は利用できません。

FreeBSD Portsの `SSH` オプションはv0.79から既定で有効です。同梱のFreeBSD pkgの構成は
[FreeBSDへの導入](install-freebsd.md#install-package)を参照してください。RPMとDEBはlibsshを使って構築します。
詳細な構築・設定・OS別の検証はリポジトリ内の `docs/development/ssh/SSH_TRANSPORT.md` を参照してください。

受入試験では、実行ファイルの構築、暗号化接続、SELinux Enforcing環境での運用を個別に確認します。
FreeBSD・SolarisではOS向けに準備したPython依存ライブラリを試験専用環境から参照し、
CI自身はOSパッケージを追加・更新しません。試験用ライブラリの不足だけで接続試験を
省略したり、SSH対応済みと判定したりしません。

開発用の `Embedded SSH Native Acceptance` では、Debian 12とUbuntuを個別に選択できます。既定の `all` はFreeBSD・Rocky Linux・Debian 13を検証します。
