# FreeBSDへの導入

FreeBSD 14 i386向けの候補は `liner-notes-<版>-freebsd14-i386.pkg` として区別します。配布されている候補を使用する前に `pkg -vv` のABIが `FreeBSD:14:i386` であることと、配布セットで導入・更新試験まで確認されたことを確かめてください。PortのOriginは `comms/liner-notes` です。

FreeBSD 14 i386のシステム時刻型 `time_t` は符号付き32ビットで、2038年1月19日 03:14:07 UTCまでを表現できます。それ以降の日時を扱う運用には、amd64などの64ビット版を使用してください。

<a id="i386-link"></a>

## FreeBSD 14 i386で局間リンクを使う場合

v0.77の局間リンクを検証した構成は、FreeBSD 14.5-RELEASE-p5と以下の3つのPorts製pkgです。正式公開後、同じ配布セットの `x86-acceptance/freebsd14-i386/X86-ACCEPTANCE.json` で `release_scope` が `link-with-tested-ports` であることを確認してください。バイナリは `link_dependencies.packages` の `binary_path` にあり、`source_url` はビルドに使ったFreeBSD Portsのソースを指します。

v0.78で32bit版を利用する際は、同版の `liner-notes-v0.78-x86-conditions.zip` に以下の3ファイルと `SHA256SUMS`、OS別の受入票が揃っているかを確認します。旧版の試験結果を流用しません。

| pkg名 | 検証した版 | 配布セットの `freebsd14-i386/ports-packages/` 内のファイル |
|---|---|---|
| openssl | `3.5.10_1,1` | `openssl-3.5.10_1-epoch1-freebsd14-i386.pkg` |
| python312 | `3.12.16_1` | `python312-3.12.16_1-freebsd14-i386.pkg` |
| py312-cryptography | `50.0.2_1,1` | `py312-cryptography-50.0.2_1-epoch1-freebsd14-i386.pkg` |

各ファイルを `sha256 -q ファイル名` で照合し、`pkg info -F ファイル名` で版・ABI・依存を確認します。同じABIの検証環境に依存を揃えて、openssl、python312、py312-cryptographyの順に導入してください。既に同名のPythonを使っているホストでは、別コピーまたはjailで既存サービスへの影響を先に確認します。シェルでOpenSSLの版を表示するだけでは、Pythonが使用するライブラリは判別できません。

```sh
/usr/local/bin/python3.12 -c 'import ssl; print(ssl.OPENSSL_VERSION)'
/usr/local/bin/python3.12 -c 'from cryptography.hazmat.backends.openssl.backend import backend; print(backend.openssl_version_text())'
```

両方ともOpenSSL 3.5.10を表示します。稼働中のリンクデーモンのPIDを指定して `procstat -v PID` を実行し、`/usr/local/lib/libssl.so.17` と `/usr/local/lib/libcrypto.so.17` の読み込みを確認してください。14.5-RELEASE-p5のbase OpenSSL 3.0.22にはCVE-2026-35189の修正がなく、baseを読み込むPythonによる局間リンクはこの版の配布対象外です。BBS本体とmemberctlは引き続きbaseのlibcryptoを使用します。[OpenSSLのセキュリティ情報](https://openssl-library.org/news/vulnerabilities-3.0/#CVE-2026-35189)

<a id="preflight"></a>

## 導入前の確認

```sh
uname -r
uname -m
hostname
df -h /usr/local /var/db /var/log
test -f /usr/ports/Mk/bsd.port.mk
getent passwd 64964
getent group 64964
getent passwd liner_notes
getent group liner_notes
getent passwd 64965
getent group 64965
getent passwd liner_notes_web
getent group liner_notes_web
pkg info liner-notes
pkg info lrzsz
```

`test` が成功すればportsの基盤があります。portsツリーがない場合の準備は [FreeBSD HandbookのPorts Collection](https://docs.freebsd.org/en/books/handbook/ports/#ports-using) を参照してください。依存ソフトとlrzszの原本を取得するため、ビルド時には外部への接続が必要です。

この配布portはOSアカウント `liner_notes` にUID/GID **64964**、WEBUI有効時は `liner_notes_web` に **64965**を使います。番号と名前の両方の `getent` に何も表示されなければ未使用です。別のアカウントが表示された場合は、配布物の `comms/liner-notes/files/UIDs` と `GIDs` を未使用番号に変更してからビルドします。既存アカウントの番号を変更する手順ではありません。

`pkg info`の「not found」は未導入なら正常です。Liner notesや同名のデータ領域がすでにある場合は、新規構築先が正しいか確認してください。lrzszがある場合は、他の用途でも使用しているか確認し、後述の再開検査を行います。版番号だけでは修正パッチの有無を判別できません。

新規導入時、pkgは本体の `/var/db/liner-notes` を `liner_notes`、Webを選んだ場合は `/var/db/liner-notes-web` を `liner_notes_web` の所有で作成します。標準のモードはどちらも `0700` です。新規サービスアカウントのホーム欄は `/nonexistent` です。サービスが使うデータの場所は局設定で指定します。

旧版からの更新では、既存のアカウント、保存先、管理者によるACLを確認してください。標準配置での確認例を示します。Webを導入していない局ではWeb用の行を省きます。

```sh
stat -f '%Su:%Sg %Sp %N' /var/db/liner-notes /var/db/liner-notes/spool
stat -f '%Su:%Sg %Sp %N' /var/db/liner-notes-web /var/db/liner-notes-web/spool
getfacl /var/db/liner-notes /var/db/liner-notes-web
```

標準の専用アカウントだけが使うことを確認した局で、旧版が作った親ディレクトリにグループや他ユーザーのアクセス権が残っていれば、バックアップとACLを確認したうえで対象の親だけを `chmod 0700` で修正します。独自の保存先や共有ACLがある場合は、局で定めた権限を適用してください。旧版のpkgへロールバックした場合も、本体・Webの両ディレクトリについて切り戻し前の所有者・モード・ACLと照合し、必要な保護を復元してください。

更新後に旧版へ戻してからpkgを削除すると、管理者が編集した設定のほか、新しい版で追加・変更されたWebテンプレートやHELPの既定ファイルが残ることがあります。再導入時は残ったファイルをバックアップし、対象版のサンプルと照合して、局の設定を引き継いでください。

Webを使用する場合は、公開名のDNS、既存のApache 2.4.47以上、その名前に有効なTLS証明書を用意します。BBSのインストールだけではDNS・証明書・ルーター・ファイアウォールを変更しません。Web側とBBS側にそれぞれ転送用の空き容量が必要です。1GiBの送信でも作業中は複数のコピーができるため、単一ファイルと同じ容量だけでは不足します。

portsツリーがない新規ホストでは、次のように取得できます。既存の `/usr/ports` がある場合はこのcloneを実行せず、そのツリーの更新方針に従ってください。

```sh
pkg install git
git clone --depth 1 https://git.FreeBSD.org/ports.git /usr/ports
test -f /usr/ports/Mk/bsd.port.mk && echo 'ports framework OK'
```

既存ホストではportsとpkgの配布系統・依存関係を揃えます。全パッケージの更新や強制削除は、この導入のために一括実行しません。[FreeBSD公式のports手順](https://docs.freebsd.org/en/books/handbook/ports/#ports-using)も参照してください。

<a id="install-package"></a>
## 配布物とportsのインストール

以下は **v0.78の正式公開後** に実行する手順です。公開された配布セットに対象ABIの成果物が含まれることを確認してください。Portsの版は **0.78** です。空の作業ディレクトリで配布物とチェックサムを取得し、照合します。[GitHub Releases](https://github.com/matsuotakeshi/liner-notes/releases)

途中でエラーが出たら、その手順を解決してから次へ進みます。以下では `$()` を使うため、rootのログインシェルがcsh/tcshの場合も、最初に `sh` を起動してください。

```sh
/bin/sh
LN_WORK=$(mktemp -d /root/liner-notes-0.78.XXXXXXXX)
cd "$LN_WORK"
(
  set -eu
  fetch -o liner-notes-ports-0.78.tar.gz https://github.com/matsuotakeshi/liner-notes/releases/download/v0.78/liner-notes-ports-0.78.tar.gz
  fetch -o SHA256SUMS https://github.com/matsuotakeshi/liner-notes/releases/download/v0.78/SHA256SUMS
  LN_EXPECTED=$(awk '$2 == "liner-notes-ports-0.78.tar.gz" {print $1}' SHA256SUMS)
  test -n "$LN_EXPECTED"
  test "$(sha256 -q liner-notes-ports-0.78.tar.gz)" = "$LN_EXPECTED"
  echo 'SHA256 OK'
  tar -xzf liner-notes-ports-0.78.tar.gz
)
```

`SHA256 OK`と展開成功を確認したら進みます。ファイルをWindowsから転送した場合も、同じ `SHA256SUMS` で照合します。接続し直した場合は、作業先へ `cd` し直してください。`pwd`の出力も控えておくと便利です。

```sh
cd "$LN_WORK/liner-notes-ports-0.78"
pwd
ls comms/liner-notes/Makefile distfiles/liner-notes-0.78.tar.gz
```

配布物には `comms/liner-notes`、ソースを収めた `distfiles`、マニュアル、検証記録があります。
独自のlrzsz portsは同梱しません。ZMODEMには本家FreeBSDの `comms/lrzsz` を使います。

Doorの隔離は別途設定が必要です。v0.76のサンプル配置と、v0.76.1以降のrc.d対応の違いは
[FreeBSDのDoor隔離設定](external-games.md#shared-door-isolation)を参照してください。

```sh
pkg install lrzsz
```

portsからlrzszを構築する場合は、更新済みの `/usr/ports/comms/lrzsz` を使用します。
パッケージ配布系統によっては旧0.12系のままの場合があります。0.13.1以上が
取得できない場合は本家portsを更新して構築してください。導入後は以下の再開検査を行ってください。

続いてLiner notesをインストールします。`OPTIONS_SET=ZMODEM` はlrzszを依存関係に登録する指定で、BBS側の転送設定は後の手順で行います。

```sh
cd comms/liner-notes
make BATCH=yes OPTIONS_SET="DOCS WEBUI ZMODEM SSH" \
  DISTDIR="$(realpath ../../distfiles)" install clean
pkg info liner-notes
```

v0.79以降のPortsは標準で `security/libssh` を使います。更新時に以前の選択が残っている場合は
`make showconfig` で `SSH` を確認してください。明示的に除く場合は `OPTIONS_UNSET=SSH` を使い、`OPTIONS_SET` から SSH を外します。
配布用pkgを直接追加する場合も、v0.79以降は先に `pkg install libssh` で依存を準備します。
`liner_notes_ssh_port="0"` は待受停止です。専用鍵を `liner_notes_ssh_host_key` に指定し、
利用するポートを設定すると会員パスワードで接続できます。`liner_notes_ssh_member_keys` は任意です。

インストール直後はサービスを自動起動しません。配布物の検証済みソースを使う場合は、`distfiles` と `DISTDIR` を指定します。未指定時はGitHub Releasesから取得します。

Web不要なら `OPTIONS_SET="DOCS ZMODEM" OPTIONS_UNSET=WEBUI` を指定します。ZMODEM不要なら `OPTIONS_SET="DOCS WEBUI" OPTIONS_UNSET=ZMODEM` とし、後のlrzsz検査とhelper設定を省略します。保管庫のWeb転送にlrzszは不要です。共有ボードリンクも使う場合は `OPTIONS_SET` に `LINK` を追加し、[BBS間リンクとスター・リング型共有](links.md)の専用会員・鍵・共有設定を行ってください。

**pkgで導入する場合は、上のmake installとどちらか一方を選びます。** 以下の0.78の同梱pkgはFreeBSD 15/amd64・Python 3.12用、DOCS/WEBUI/LINK/ZMODEM有効です。本家lrzsz 0.13.1以上の依存が必要です。配布物のルートから実行します。

```sh
pkg install python312 py312-sqlite3 py312-aiohttp py312-cryptography sqlite3
pkg add packages/liner-notes-0.78.pkg
pkg info liner-notes
```

異なるABIやPython構成ではportから構築します。`pkg install liner-notes`で公式リポジトリから取得する手順ではありません。Liner notes自体は、このリリースのローカルport/pkgです。

FreeBSD pkgには一般Doorの `liner_notes_door_isolation` とAREA-PC88ロビー専用の `liner_notes_door_area` が含まれます。設定を確認してから必要なサービスを有効にします。[Doorの導入と移行](external-games.md#shared-door-isolation)
