# 32bitパッケージの設計と検証

|CIの対象指定|検証機|配布形式・識別|
|---|---|---|
|`freebsd14-i386`|10.0.0.65|`*.pkg`、`FreeBSD:14:i386`、`comms/liner-notes`|
|`debian12-i386`|10.0.0.66|本体 `~deb12_i386.deb`、Web・リンク・AppArmor `~deb12_all.deb`|
|`opensuse-i586`|10.0.0.68|本体 `.suse.i586.rpm`、Web・リンク・AppArmor `.suse.noarch.rpm`|

CI親機は10.0.0.54。openSUSEの既存登録名は `opensuse-i386`、RPMの対象名は `i586`。実際のカーネル、ユーザー空間、RPMアーキテクチャ、`VERSION_ID` のスナップショットを証跡に記録する。稼働中の64bitのランナー構成と本番配備対象は既存の3局のまま。

## 候補の生成

`32-bit Package CI` を信頼済みの `main` から手動で起動する。初回は `inventory` でOS・コンパイラ・パッケージ管理ツール・ライブラリの版を確認する。`package` と `all` を指定すると対象3台を順に確保する。既存の専用SSH鍵、ホスト鍵照合、VMリース、ホスト排他、heartbeatを利用する。依存の初期導入はCI検証機の準備手順で行う。

- FreeBSDは既存Portsレシピを使い、DOCS・WEBUI・LINK・ZMODEM・SSHを指定する。Portsの基準と互換なPython 3.12、SQLite、aiohttp、cryptography、lrzsz 0.13.1、libsshを準備する。既存のprivate rootでpkg更新とrc.dの動作を検査する。アカウント作成を含む実インストールは隔離OS内で別途検証する。
- Debianは `dpkg-buildpackage -b -us -uc` と既存の `debian/` を使う。CI作業コピーに `~deb12` を付け、`LINER_DEBIAN12_I386=1` を与える。標準リポジトリのPython 3.11、aiohttp 3.8.4、cryptography 38.0.4を対象とする。証明書期限は古いAPIのUTC値をtimezone-awareに変換して照合する。Debian 13の依存条件は従来どおり。Debian 12/13の追加DEBを混在させない。標準のAppArmor 3.0.8は、Door隔離が使う名前空間間のPTY受け渡しに必要な `attach_disconnected.path` を解析できない。追加DEBはAppArmor 4.0以上を要求し、Bookworm標準環境では導入を拒否する。対応するパーサーとカーネルでのEnforce受入は未完了。
- openSUSEは `python3 scripts/build-rpm.py --suse-i586 OUTPUT` を使う。公式i586リポジトリを使用し、gcc、libopenssl-devel、sqlite3-devel、libssh-devel、rpm-build、systemd用マクロと、システムPythonに対応するaiohttp・cryptographyを準備する。AppArmorは任意導入で、適用は管理者が行う。
- Linuxの対象2環境はglibcの `_FILE_OFFSET_BITS=64` と `_TIME_BITS=64` を同時に使用し、ABI試験で2040年1月1日 00:00:00 UTCを確認する。FreeBSD 14 i386はネイティブの符号付き32ビット `time_t` を使用し、ABI試験で表現可能な最後の時刻（2038年1月19日 03:14:07 UTC）を確認する。それ以降の日時を扱う運用には64ビット版を使用する。全対象で2 GiBを超える疎ファイルの読み書きを検証する。共有のSQLite形式や記事IDの範囲は変わらない。

`file`、`readelf`、`ldd` とパッケージヘッダーを照合する。本体、会員管理、保管庫管理、DB変換、Doorロック補助のELF32を確認し、`all`・`noarch`の追加パッケージにELFがあれば拒否する。`make check` に加えて内蔵SSH、Web、リンク、ZMODEMを回す。Linuxの実転送試験には準備済みのlrzsz 0.13.1を `~/liner-notes-deps/lrzsz-0.13.1/local/bin` に配置する。同梱のビルド補助は `size_t` の診断書式を修正して32bitでも上流の厳密なコンパイラ検査を有効に保つ。合成会員・記事・メールを含むSQLite論理バックアップをamd64から各32bitゲストへ渡し、32bitで返信とメールを追加したバックアップをamd64で読み戻す。

openSUSEの実行ユーザーは配布RPMの `/usr/lib/sysusers.d/liner-notes*.conf` に宣言する。ビルドには公式の `sysuser-tools` が必要。本体RPMが `liner_notes` とリンク用の管理グループ `liner_notes_linkctl` を用意し、Web・リンクのRPMが各サービスアカウントを用意する。リンクサービスの主グループには `liner_notes_linkctl` を使う。既存アカウントを使う局では更新前に現在のUID・GIDと所有者を確認する。パッケージ更新は既存アカウントを採番し直さない。[openSUSEのsysuser-tools](https://build.opensuse.org/package/show/openSUSE:Factory/sysuser-tools)

`openSUSE i586 RPM transactions` はGitHub-hostedで対象のRPM specとマクロをビルドし、生成した4パッケージを新しいi586ユーザー空間に導入する。RPMヘッダーのユーザー・グループ依存と提供元、設定・状態ディレクトリの権限、再導入・削除後の保持を検査する。リリースの際は同一main SHAの `32-bit Package CI` で改めて候補を確認する。

## 配布の判定

Artifactは対象OSごとに分かれ、`SHA256SUMS`、`BUILD-INFO.txt`、`RELEASE-MANIFEST.json`、`X86-CANDIDATE.json`、SQLite往復用の試験データを含む。native evidenceにはビルド・回帰試験ログを保存する。合成試験データとログは正式配布物の対象外。

FreeBSD 14 i386の `X86-CANDIDATE.json` は、`freebsd_base.userland` に `freebsd-version -u` の出力を保存する。`patch_suffix` は明示された `-pN` の数値で、接尾辞なしの場合は `null`。`freebsd_base.openssl` はbaseの `/usr/bin/openssl version` の出力。`libraries.openssl` はビルド時にpkg-configが返す版である。

`link_python_tls` は使用したインタープリターと、そのPythonで `ssl.OPENSSL_VERSION` を読み取った値を記録する。inventoryではPortsが選んだ `PYTHON_CMD`、packageでは生成したリンク用ランチャーに記載されたインタープリターを使用し、`source` に由来を記録する。取得できない値は `null`、旧候補では項目自体が存在しない。実際のbackport適用はFreeBSDのbase修正履歴またはPortsの勧告と照合する。

`X86-CANDIDATE.json` には実行済み試験と残件を分けて記録する。隔離OS内でパッケージ管理によるサービス起動・停止、更新・再導入・削除・復元、32/64bit間の実リンク通信を確認するまでは、配布可の `X86-ACCEPTANCE.json` として扱わない。32bit同梱を判定するときは `Release Set Verification` の `require_x86` を指定し、対象SHAの全3OSの候補と受入証跡を照合する。

更新前に既存設定、DB、保管庫、鍵を保存する。検証は合成データだけで行う。FreeBSDは `pkg add` とrc.d、Debianは `apt install` と `systemctl`、openSUSEは `zypper install` と `systemctl` を使用する。自動でサービスを公開運用へ切り替えない。正式リリースと本番配備は別工程。

## 同一SHAの実パッケージによる32/64bitリンク試験

`32-bit Package CI` の `package` は、Debian 12 i386とopenSUSE Tumbleweed i586について、ネイティブVMで生成した候補をGitHub-hosted runnerの使い捨てコンテナへ導入する。APTまたはzypperで導入した本体とリンクCLIの版、候補のmanifest、SHA-256、ビルド情報を検査する。相手局には同じworkflow runで同じコミットからビルドした静的リンクのamd64版を使う。ELFのクラス・CPUと相手局のハッシュを確認してから、一般ユーザーで二つのBBSと二つのリンクデーモンを起動する。両デーモンにインストール済みの32bit局側PythonとリンクCLIを使用し、ループバック上で相互TLS、署名付き記事と返信の同期、停止後の再同期を試験する。

試験成功時の `X86-LINK.json` は、`liner-notes-debian12-i386-installed-link` または `liner-notes-opensuse-i586-installed-link` に保存される。証跡には対象SHA、本体とリンクパッケージのハッシュ、両BBSの実行ファイルのハッシュ、ネイティブのビルドOSと実際に試験したコンテナのOSを記録する。Tumbleweedでは両者のスナップショットが異なる場合がある。zypperの試験は公式イメージで4パッケージの新規導入・同一版再導入・削除・再導入と、設定・合成データの保持を検査する。

|対象|完全な受入に追加で必要な証跡|
|---|---|
|FreeBSD 14 i386|private rootのpkg試験に加え、隔離したFreeBSD環境でmaintainer scriptを実行する新規導入・更新、作成したアカウントと所有権、サービス寿命、復元、32bit局と64bit局の実リンク通信を確認する。|
|Debian 12 i386|APTとリンクのコンテナ試験に加え、systemdが起動した隔離OSで候補パッケージのサービス起動・停止と更新・復元を確認する。Bookworm標準のAppArmorでは追加ポリシーに適合するパーサーがない。|
|openSUSE i586|zypperとリンクのコンテナ試験に加え、旧版からの更新、systemdが起動した隔離OSで候補サービスの寿命、更新・復元を確認する。|

同じSHAのSQLite往復、各OSのサービス・トランザクション、アーキテクチャ間のリンク通信などの必須検査がすべて揃った時点で、Release Setが要求するOS別の `X86-ACCEPTANCE.json` と照合する。`X86-LINK.json` 単独では `require_x86` の配布条件を満たさない。

## ローカル検証の範囲

公式Bookwormのi386ユーザー空間をQEMU内の隔離ルートで起動し、`dpkg-buildpackage` で本体と3つの追加DEBを生成した。本体・Web・リンクを `apt` で導入し、パッケージ改訂版への更新、再導入・削除時の試験用設定とデータの保持を確認した。AppArmor追加DEBは標準のAppArmor 3.0.8で導入が拒否されることを確認した。本体パッケージの実行ファイル5本はELF32のIntel 80386で、導入後に依存ライブラリを解決できた。aiohttp 3.8.4、cryptography 38.0.4を使用した。64bit → 32bit → 64bitのSQLite論理バックアップ往復では、会員認証、記事・返信・メール、SQLiteの整合性を確認した。amd64とi386のBBSをそれぞれ起動し、相互TLSと発信元署名付きの記事同期も確認した。

この試験環境ではsystemdを起動していない。Debian 12実機のsystemd・AppArmor Enforce、FreeBSD 14 i386とopenSUSE i586の候補生成・導入、3OSの同一SHA受入は、信頼済みmainで実行する各環境の試験で確認する。

## v0.77 の32bitサービス受入

[32bit版リリースノート](RELEASE-NOTES-v0.77-x86.md)を配布物に添付する。FreeBSD 14 i386で局間リンクを使う場合は、受入票の `link_dependencies.packages` にある3つのpkgを記載された相対パスから取得し、版・Ports origin・サイズ・SHA-256を照合する。Debian 12 i386の標準環境では本体・Web・リンクの導入を対象とする。openSUSE i586の0.76.4からの更新は未検証で、v0.77は新規導入向けとする。

1. 候補SHAの `32-bit Package CI (package / all)` を完了させ、同じ候補の実サービスを隔離環境で検証する。
2. CI親機管理者は公開可能な要約証跡と実試験で使用したPortsの3バイナリだけを `/var/lib/liner-notes-ci/x86-acceptance/<40桁SHA>/` に配置する。必須のファイル名は [受渡しスクリプトの LOCAL_FILES](../../../scripts/x86_qa_handoff.py) に従う。ディレクトリと通常ファイルをroot所有とし、group/otherの書込権限を外す。Runnerには読み取りだけを許可する。
3. レビュー済みmainで `32-bit service evidence handoff` を手動実行する。指定SHAの公開用ファイルだけがActions Artifactになる。候補ZIP、実リンクのCI Artifactとrun/job情報はRelease SetがGitHubから直接取得する。
4. 同じmain SHAで `Release Set Verification` を `require_x86=true` として実行する。3つの正規受入票、リリースノートとそのSHA-256、局間リンク向け依存3点が対応することを確認する。openSUSEの `upgrade=unverified` はこの版・この対象に限る。ほかの欠落・失敗は配布不可となる。
5. 配布用の `liner-notes-v0.77-x86-conditions.zip` は、受入票3件、添付用リリースノート、Portsの3バイナリ、`SHA256SUMS` を含む。検証器はZIP内のファイルを再度読み出して照合する。公開承認後にこのZIPを添付し、本文にも制約を掲載する。原本の候補ZIPと合成局のログは検証用に保管する。
