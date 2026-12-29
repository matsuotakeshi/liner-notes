# Solarisへの導入

## Solaris 11.4の対応範囲

対象はOracle Solaris 11.4 CBE x86-64です。0.75ではソースから構築する検証対象です。SPARC・ARMは対象外です。ネイティブビルド、基本BBS、通常Door、WebUI、BBS間リンク、実ZMODEM転送の自動回帰試験が成功しています。SMFは専用の試験サービスで登録・起動・停止・再起動・異常終了からの復旧を実機検証しました。全機能対応や本番運用の検証完了を意味しません。

**Solarisでの認証付きDoorの正式対応は延期しています。** 通常の配布物では認証付きの隔離起動を提供していません。従来の通常Doorは引き続き利用できます。認証が必要なゲームを通常Doorに変更しないでください。検証範囲は[外部ゲーム](external-games.md)を参照してください。

## 検証と依存関係

`Solaris Native CI`は信頼済みmainの正確なコミットだけを、既存のCIアカウントと固定ホスト鍵で取得します。独立した作業ディレクトリでビルドし、OSのパッケージ導入は行いません。SMF試験は、別途承認して準備した専用fixtureがある場合にだけ、固定の試験サービスを登録・操作します。PRでは接続を伴わないCI制御のテストを実行します。通常のネイティブCIの対象はFreeBSD・Rocky Linux・Debianです。

mainへのマージ後は、`Multi-OS Native CI` が同じコミットのSolaris回帰試験を実行し、結果を集約ゲートに反映します。文書のみの変更は共通のCI判定に従います。Solaris単体で再試験するときは、`Solaris Native CI` でmainを指定して手動実行できます。配備前には対象リリースと同じSHAの成功証跡が必要です。

必要な構築環境はGNU make、64ビットC11コンパイラ（ClangまたはGCC）、SQLiteとOpenSSLの開発用ヘッダー・ライブラリ、Python 3.11以上です。読み取り専用診断ツールdoctorも含めて検証します。WebUIとBBS間リンクは、それぞれaiohttp、cryptographyを必要とします。独立したPTYアプリのサイズ検査は`/usr/gnu/bin/stty`を使用します。Solaris標準sttyには`size`オプションがないためです。ZMODEM相互運用試験はlrz/lszを使います。未導入の場合、既存の公式ソース取得・SHA-256検証helperで作業コピー内だけにビルドします。Solarisではgcc/gmakeと64ビット指定を使用し、OSのパッケージは変更しません。

CIログにはOS、コンパイラ候補、ライブラリ配置、Python、正確なソースSHAを記録します。OSパッケージは自動導入しません。WebUI・リンクのPython依存は作業コピー内の専用venvにrequirementsから導入し、既存のsystem Pythonを変更しません。インストール失敗もCI失敗として記録します。ビルド、排他寿命、SMF定義検証、基本BBS、Door、WebUI、リンク、ZMODEMの検証状態は`SOLARIS_CAPABILITIES`行で区別します。追加依存がなく実行できなかった機能を成功扱いしません。

## ビルド上のOS差

Solaris 11.4の`openpty`と`login_tty`はlibcにあり、`termios.h`で宣言されます。FreeBSD/Linux向けの`libutil`をSolarisへリンクしません。ソケットは`-lsocket -lnsl`を明示します。既存のPTYと端末サイズ伝達を維持し、端末の制御取得はSolarisの`login_tty`へ委ねます。SolarisにはBSDの`flock`がないため、専用の小さな実行ファイル`liner-notes-door-lock`へexecした子プロセスがPOSIXファイルロックを保持します。BBSの巨大な静的領域を長寿命の子へ残すと、Solarisのswap予約により後続のforkがENOMEMになるためです。BBSとDoorへ継承したpipeがすべて閉じるまで保持し、BBSの異常終了後も生存中のDoorが同じ枠を占有します。FreeBSD/Linuxは従来の`flock`を使用します。

Python補助ツールもSolarisでは独立したロック保持プロセスを使用します。転送spoolとリンク保守の排他を、同一プロセスの別FDのcloseで解除させません。spool直下の固定ファイル`.namespace-lock`は空の0600管理用ファイルです。削除・置換しないでください。symlink、hardlink、公開権限、不正な内容は拒否します。転送一覧・削除・復元はこのファイルを転送データとして扱いません。既存SunOSの通常ファイルに対するPOSIX記録ロックとは競合しますが、旧版のディレクトリロックは動作しないため、同じspoolで旧新プロセスを並行使用しないでください。FreeBSD/Linuxのflockと保存データ形式は維持します。ZMODEM再開検査の検証記録も同じ排他を使い、Solarisでは保存先ディレクトリに`.namespace-lock`を置きます。サービス所有者で実行し、親ディレクトリを他者から書込不可にしてください。`.namespace-lock`は検証記録の名前として使わず、稼働中に削除しません。

独立した作業コピーでの検証入口は次のとおりです。CIでは上記のmain検証を通った後に同じコマンドを使用します。

```sh
python3 ci/solaris_ci.py inventory
python3 ci/solaris_ci.py test
```

`test`は既存の基本BBS回帰試験、DBの別コピー変換・バックアップ・復元、Door試験を実行し、依存を満たす追加機能も試験します。失敗した試験は終了コードへ反映します。

## 配置・SMF定義の準備

`scripts/install-solaris.py`は明示したstagingディレクトリにだけ配置します。稼働領域へのコピー、アカウント作成、DB初期化、SMF登録・有効化は実行しません。同じstaging先へ再実行するとプログラムと`.sample`を更新し、既存の設定本文は保持します。

```sh
python3.11 scripts/install-solaris.py --destdir "$PWD/build/solaris-stage" --python /usr/bin/python3.11
/usr/sbin/svccfg validate build/solaris-stage/opt/liner-notes/share/smf/liner-notes.xml
```

Pythonの絶対パスは実際の検証済みインタープリターに合わせます。既定の予定配置は次のとおりです。

| 内容 | 配置 |
|---|---|
| BBS本体 | `/opt/liner-notes/sbin/liner-notes` |
| Door排他helper | `/opt/liner-notes/libexec/liner-notes-door-lock`（非特権、0755） |
| 管理ツール | `/opt/liner-notes/bin/liner-notes-admin`など |
| HELP・メニュー・バナー | `/opt/liner-notes/share/liner-notes/` |
| 設定 | `/etc/liner-notes/` |
| 会員・記事・メール・保管庫 | `/var/opt/liner-notes/` |
| アプリケーションログ | `/var/log/liner-notes/` |
| SMF登録用マニフェスト | `/opt/liner-notes/share/smf/liner-notes.xml` |
| SMFサービス | `svc:/application/liner-notes:default` |

SMFは専用ユーザー・グループ`liner_notes`、`basic`権限、初期状態無効で定義します。ポートはlocalhostの2222です。23番ポートの特権やrootでのBBS起動は既定で与えません。

起動設定`solaris.json`は`program`、`working_directory`、`arguments`の3項目です。`arguments`は文字列の配列で、シェル展開・evalはしません。管理者所有、サービスアカウントから読み取り可能、グループ・その他から書き込み不可としてください。起動前の読み取り専用検査は`liner-notes-smf check /etc/liner-notes/solaris.json`で実行できます。

SMFのcontractモデルで子プロセスを追跡し、停止は`:kill`で当該サービスのcontract内に限定します。起動直後の異常終了を開始失敗として返し、起動後の契約終了・障害処理はsvc.startdへ委ねます。標準出力・エラーはSMFのサービスログへ出します。PID名を使った全システム一括終了はしません。

`svccfg validate`でマニフェストの構文を検査します。SMFへの登録後は `svcs` で
online状態を確認し、待受ポートとBBSへの実接続も確かめます。

専用SMF試験では、マニフェストを無効状態で登録し、有効化後にTelnetで接続しました。
停止・再起動、実行中プロセスの異常終了からの自動復旧、不正な起動設定による
maintenance状態と設定修正後の復帰、試験用登録の削除を確認しました。
試験は固定のFMRIに限定し、BBSと起動メソッドは非rootのCIユーザーの `basic`
権限で実行します。0.78の採番時には隔離検証機でOSも再起動し、試験用FMRIがローカルファイルシステムとネットワークの準備後に自動起動すること、設定の保持と記事の再読を確認しました。
[0.75のSolaris Native CI](https://github.com/matsuotakeshi/liner-notes/actions/runs/45760676614)

Doorを有効にするときは同じビルドの排他helperを本体と一緒に配置してください。ビルド領域では本体と同じディレクトリ、導入後は本体から見た`../libexec/liner-notes-door-lock`を使用します。PATHやデータディレクトリから探しません。所有者がrootまたは実行ユーザーでない、他者が書き込める、setuid/setgid付き、実行できないhelperは拒否します。実体の親ディレクトリも所有者と書込権を検査します（root所有のstickyな一時ディレクトリだけは例外）。`liner-notes-doctor --check-doors`でも、SolarisでDoorを設定している場合に配置・権限を読み取り専用で診断します。欠落・不正時はDoor設定を持つ本体の起動を拒否します。

## 検証済みの機能

- Solaris 11.4 CBE x86-64、GCC15、Python3.13.9で本体・管理コマンドのビルドと基本BBS回帰全体、SQLiteの別コピー変換・バックアップ・復元、doctor 33件と原本非変更、C/Python排他寿命、SMF staging・定義検証が成功しました。通常DoorはNAWS・複数接続/枠・異常終了/切断/子孫回収、WebUIはHTTP・CSRF・私信・転送・実PTY、BBS間リンクは3局スター/リング・mTLS・再送・再起動・チェックポイントまで成功しています。
- lrzsz0.13.1による実送受信、バイナリ・空ファイル、SHA-256一致、日英メニュー、メール添付、一括転送、通信切断後の途中再開、同じ接続からの再試行、保存済み登録先を使うZRESUMEが成功しました。転送子プロセス24並列と制限超過拒否・停止回収、タイムアウト後の端末属性の完全復元、転送中の会員権限取り消しも検証しています。これは自動試験の範囲であり、Solarisでの本番規模の同時大容量転送性能を保証するものではありません。
- WebUI・リンクの検証では、専用venvへaiohttp3.14.5を導入し、既存のcryptography46.0.3と組み合わせて成功しました。system PythonとOSパッケージは変更していません。
- 内蔵SSHの暗号化接続は、libsshを有効にした[専用の実機試験](https://github.com/matsuotakeshi/liner-notes/actions/runs/45770691991)で確認しました。

## Solaris IPSパッケージ（開発候補）

`Solaris IPS Package CI`はレビュー済みmainをSolaris 11.4 x86-64でビルドし、`.p5p`を一時IPSイメージへ導入してBBS本体・管理ツールを試します。成功した実行はパッケージと、版・ソースSHA・SHA-256を記録した `SOLARIS-PACKAGE.json` を保存します。公開済みv0.75の配布物とは別の候補です。

パッケージの管理範囲は `/opt/liner-notes` です。稼働設定は同梱の `share/liner-notes/config/*.sample` から必要なものだけを `/etc/liner-notes` にコピーします。データ、アカウント、SMF登録は別途準備します。サイト固有のメニュー・HELPなどは管理領域外に置いて設定から参照します。Pythonは候補のビルドに使ったシステム側の絶対パスが必要です。0.78の標準候補に内蔵SSHと認証付きDoor隔離は含めません。

v0.79以降は標準で内蔵SSHを組み込みます。構築時は64ビット版libssh 0.10以上の開発ファイルとpkg-config、
実行時には同じABIの共有ライブラリが必要です。IPSにCI専用のlibsshは同梱しません。
導入先で `ldd /opt/liner-notes/sbin/liner-notes` のlibssh解決先を確認してください。
認証付きDoor隔離の対応範囲は変わりません。

Solaris IPSの実機試験では、Solaris 11.4 CBE x86-64の隔離イメージでアーカイブの
導入と削除、導入済みBBSでの記事操作、管理ツール起動、SMF定義の構文、削除時の
外部設定保持を確認しました。[IPS実機試験](https://github.com/matsuotakeshi/liner-notes/actions/runs/45790433525)

同じ版を再導入したら、局別メニューとパスワード入力案内を日英の標準リソースと照合し、実際に接続して局別の表示が選択されることを確認してください。

### GitHub ReleasesにIPSアーカイブがある版の導入

対象版の `liner-notes-solaris11.4-amd64.p5p`、`SOLARIS-PACKAGE.json`、
`SHA256SUMS` を同じ場所へ取得し、`SOLARIS-PACKAGE.json` の `source_sha`
と `version` がそのリリースに一致することを確認します。以下は非グローバルゾーンを
子イメージに持たないホストで、新規導入の計画を表示する例です。

```sh
(
  set -eu
  archive=liner-notes-solaris11.4-amd64.p5p
  expected=$(awk -v name="$archive" '$2 == name {print $1}' SHA256SUMS)
  test -n "$expected"
  test "$(digest -a sha256 "$archive")" = "$expected"
  version=$(python3 -c 'import json; print(json.load(open("SOLARIS-PACKAGE.json"))["version"])')
  pkgrepo list -s "./$archive" "application/liner-notes@$version"
  pkg install -nv -g "./$archive" "pkg://linernotes/application/liner-notes@$version"
)
```

表示された版と操作対象を確認してから、管理者が `-nv` を外して導入します。
子イメージがある場合のpublisher設定は[OracleのIPSアーカイブ手順](https://docs.oracle.com/cd/E37838_01/html/E61051/pkgcreate.html)に従います。

専用アカウント `liner_notes` と、そこから書き込める `/var/opt/liner-notes`・
`/var/log/liner-notes` を用意します。初回は同梱の `solaris.json.sample` と
`limits.conf.sample` を `/etc/liner-notes` にそれぞれ拡張子 `.sample` を外して
配置します。既存の設定やDBは保存したうえで再利用してください。設定は管理者が
所有し、サービスのグループに読み取りを許可します。パッケージとは別にSMFを
登録します。以下は準備後の操作例です。

```sh
FMRI=svc:/application/liner-notes:default
MANIFEST=/opt/liner-notes/share/smf/liner-notes.xml
/opt/liner-notes/libexec/liner-notes-smf check /etc/liner-notes/solaris.json
svccfg validate "$MANIFEST"
svccfg import "$MANIFEST"
svcadm enable -s "$FMRI"
svcs -xv "$FMRI"
telnet 127.0.0.1 2222
```

起動に失敗したら `svcs -L "$FMRI"` でログの場所を確認します。削除する場合は
設定とデータをバックアップし、先にSMFを停止・登録解除してからIPSを削除します。
本番構成での更新・切り戻しは、別途バックアップからの復元を含めて検証してください。

## 現在の制約

- CIは限定ヘルパーを通じて試験用FMRIだけを管理します。通常CIではOSを再起動しません。本番構成での導入・再起動・更新・復元は未検証です。FreeBSDのrc.dやLinuxのsystemdの手順をそのまま使用しないでください。
- COM・モデムコネクタはFreeBSD/Linux向けです。Solaris対応はありません。
- FreeBSD pkg、RPM、DEBをSolarisへ導入できるという意味ではありません。

設定やDBの意味は共通です。[保存方式](storage.md)、[バックアップ](backup-recovery.md)、[Door設定](external-games.md)も参照してください。本番運用は、利用する構成での導入・更新・復元を確認してから判断します。
