# 部分実装項目と受入範囲

以下は開発中の記録です。公開版での再判定と残る試験は [v0.78 公開版の受入再照合](V078_FINAL_ACCEPTANCE.md) を参照してください。

[開発積み残し台帳](BACKLOG_V078.md) で当初の判定と現在の判定を比較できる。

2026-12-11 の調査台帳で PARTIAL とした12件を対象に、開発版で変更した点と、判定に必要な証跡を整理する。元の調査結果は保存する。CIの緑色の表示だけで別のOS、別の版、別のゲームの動作を保証しない。

## 0.78統合後の受入記録（2026年12月14日）

[採番時の650be60af3b6](https://github.com/matsuotakeshi/liner-notes/pull/304) と [配布候補79785d267da3](https://github.com/matsuotakeshi/liner-notes/commit/79785d267da37b86c66367a97a6945f945d672fc) を区別する。以下は当該版の結果。後続の変更を含む配布物には再試験が必要。

### 008・038・086の配布候補

- **008**　[Release Set](https://github.com/matsuotakeshi/liner-notes/actions/runs/49167695057) の本体7点を展開。[照合記録](../../../evidence/releases/v0.78/79785d267da3/display-payload-008.json)の各パッケージのSHA-256を確認し、標準表示の相対パスとファイルごとのSHA-256を同じコミットの `resources/default` と比較した。各1,963件が一致し、局別領域に配布ファイルはなかった。記録の `catalog` は相対パス順に「SHA-256小文字、空白2個、相対パス、LF」を連結したUTF-8のSHA-256。展開検査だけでは導入後の動作は判断できない。
- **038**　開始版は公開v0.77（`2cff97172faaf45931c9a89f301352737923158c`）。[更新・復旧の照合記録](../../../evidence/releases/v0.78/79785d267da3/upgrade-038-086.json) は各工程の試験記録から抽出。表の上3行で使った計8点のSHA-256が候補ZIPと一致した。Linuxは `distribution` を照合した。試験用改訂のハッシュは含めない。
- **086**　上3環境の各3方式（journal、SQLite、構造化保存）で更新前の承認待ち・ログイン拒否、更新後の承認・MMMログイン・次ID・プロフィール復元・審査権限・MASHログイン、旧版復旧後の承認待ち・拒否と原本不変を照合した。旧版には更新前のバックアップを別領域に復元する。実媒体故障は未検証。

| 環境 | 確認範囲 | 残る条件 |
|---|---|---|
| [FreeBSD 15](https://github.com/matsuotakeshi/liner-notes/actions/runs/49151079566) | 隔離jailで実pkgの更新、局別表示・アカウント所有者保持と旧版復旧。試験改訂フラグは偽 | 追加した復旧後の再採番検査を統合後に実施 |
| [Debian 13](https://github.com/matsuotakeshi/liner-notes/actions/runs/49143911370) | DEB 4点。追加ポリシーを含む更新と旧版復旧。[別のAppArmor受入](https://github.com/matsuotakeshi/liner-notes/actions/runs/49150631906)で8役割のファイル境界を確認 | systemd・AppArmor強制下での一連の復旧 |
| [Rocky Linux 10](https://github.com/matsuotakeshi/liner-notes/actions/runs/49143911387) | RPM 3点の更新と旧版復旧。[別のSELinux試験](https://github.com/matsuotakeshi/liner-notes/actions/runs/49143964444)でポリシーRPMとEnforcing下のバックアップ・復元を確認 | systemd・SELinux強制下での旧版を含む一連の復旧 |
| [32bit版](https://github.com/matsuotakeshi/liner-notes/actions/runs/49150615640) | [実サービスの記録](https://github.com/matsuotakeshi/liner-notes/actions/runs/49161988790)で局別設定保持。FreeBSD 14 i386・Debian 12 i386で更新、openSUSE i586で新規導入と同一版再導入 | 旧版への切戻しは別。openSUSEの旧版更新は015 |
| [Solaris 11.4](https://github.com/matsuotakeshi/liner-notes/actions/runs/49150640827) | IPS代替イメージで導入・削除と局設定保持 | 同じイメージでの再導入と局別表示の再読を追加。統合後に実機確認 |

### 追加試験と判定条件

- 008では標準ディレクトリに残った拡張子の異なるファイルも検査する。IPSでは同じ版の再導入後にも標準一式と局別設定のバイト列、日英の構文、Telnetでの局別表示を確認する。
- 038・086では旧版に戻した試験局で、未承認の2番に続き3番を登録し、別プロセスからの再ログインと2番の拒否を検査する。更新側とは別の資格情報を用い、更新側の2つの停止済みデータと退避ファイルが変わっていないことも要求する。旧証跡だけではこの追加条件は満たさない。
- **追加試験の実行結果**　隔離Alpine Linux 3.22.6 x86_64でv0.77と変更後のソース（登録 38c8f111dc9e、復旧 e797d3f05336）を別々にビルド。非rootで `make test-registration-profiles` の日英10 UIの即時登録と承認待ち40通り、`tests/test_previous_release.py` の3保存方式すべてが成功。`tests/test_installed_display.py` で英語RTBBSと日本語入力案内→英語MMMの局別表示、承認前の拒否、承認後のMMM・MASH、3番の発行と登録停止後の再ログインが成功。日本語入力案内は初回に試験用ファイル末尾のLFを含めて待ち、時間切れ。`ci/x86_display_fixture.sh` と同じ末尾改行なしで再試験した。 OSのパッケージ取引はこの試験に含めない。
- **049**　[端末120件](https://github.com/matsuotakeshi/liner-notes/actions/runs/49143911430) と [Web 8件](https://github.com/matsuotakeshi/liner-notes/actions/runs/49143951078) を照合。英語の記事画面に日本語の歓迎通知が残った。修正前にEdgeで再現し、修正後は同じ通知を日本語→英語→日本語と切り替え、会員名保持と自動消去を確認した。ローカルはAPI応答を模擬。[PR #308の実Core接続試験](https://github.com/matsuotakeshi/liner-notes/actions/runs/49186069650/artifacts/16706950166)も成功。Web 8枚のSHA-256を確認し、英語ホーム・記事の歓迎通知が英語、日本語ホームが日本語であることを目視で照合。差分のある3枚をマニュアルに反映した。WWIV・絵理香K版の旧画像10枚の撮影版は引き続き不明。

[PR #308](https://github.com/matsuotakeshi/liner-notes/pull/308) の先頭 8189240e1a98、試験用マージ `5e9294afd268cf4ebc823637fbe174a650a0c3ea` で、[ソースビルド](https://github.com/matsuotakeshi/liner-notes/actions/runs/49186069650/artifacts/16706268134)・[Debian 13](https://github.com/matsuotakeshi/liner-notes/actions/runs/49186069683/artifacts/16706720344)・[Rocky 10](https://github.com/matsuotakeshi/liner-notes/actions/runs/49186069630/artifacts/16705988946) の3方式すべてに復旧時の追加3条件が揃った。[FreeBSD 15.1-RELEASE-p6](https://github.com/matsuotakeshi/liner-notes/actions/runs/49186069679/artifacts/16706023675) も同じ3方式で追加条件と局別表示に合格。FreeBSDは旧pkgの展開物とPRビルド（package_install=false）、Linuxの2試験はコンテナで実施。実機でのMAC強制下の切戻し、統合後の正式候補とは区別する。

### その他の判定

| ID | 根拠と範囲 |
|---|---|
| 009 | [採番時の試行2](https://github.com/matsuotakeshi/liner-notes/actions/runs/49088725647/attempts/2) と [候補](https://github.com/matsuotakeshi/liner-notes/actions/runs/49162038796) の各17環境が成功。通常6、32bit 3、コンパイラ確認8。最後の8環境は全機能の試験を含まない |
| 016 | Debian 12の標準パーサー3.0.8が `attach_disconnected.path` を受理せず、Ubuntuは8件の構文確認のみ。実プロセスへの強制は未確認 |
| 040 | [隔離局間の連結](https://github.com/matsuotakeshi/liner-notes/actions/runs/49143951078) でv0.77と候補のプロトコル2、双方向投稿・返信・取り下げ、再起動後の追いつきと更新後の返信を確認 |
| 041 | [採番時の隔離SolarisのOS再起動](../../../evidence/releases/v0.78/650be60af3b6/solaris-boot-041.json) で起動時刻が変化。ネットワーク・ローカルファイルシステムの後に試験FMRIが起動し、設定保持・記事再読・試験登録削除を確認。通常のIPS試験は再起動しない |
| 056 | [採番時のTelnet実転送](https://github.com/matsuotakeshi/liner-notes/actions/runs/49088725650) で24枠が915.029秒重複。1 GiB 1件と8 MiB 23件、ハッシュ一致と残留なしを確認。全枠1 GiBは未実施 |
| 047・057 | FreeBSD 15で実AREA-PC88単独版の保存・再開、実ロビー4会員と一般Door試験枠2つの共存、部分退出と障害時の代替起動禁止を確認。残る実ゲームの確認は別途承認後の本番運用に延期。JNetHackとThe Clansは各作品で既存セーブの再開・保存・終了を確認する。独立レビューは別に追跡。本番試験は未実施 |

以下は過去の判定と試験方法を残したもの。現在の状態は[台帳](BACKLOG_V078.md)を参照。

## 直前まで部分対応だった4件の再照合（2026年12月13日）

対応範囲に未提供の機能が残る場合は「部分対応」、実装・手順があり、候補版での動作確認や第三者の確認が残る場合は「試験待ち」とする。下表のうち020はv0.78での正式対応を延期し、他の3件は試験待ちとした。いずれも解消済みには数えない。初回の調査IDと優先度は維持する。

| ID | 確認済みの範囲 | 次の判断と完了に必要なもの |
|---|---|---|
| 020 | Solarisの開発用ステージングと隔離試験。旧4ケースの実機記録あり | 延期。通常配布には含めない。再開後の受入条件は下記を参照。一般Doorの共通UID対応は042 |
| 038 | 旧版退避、候補での復元、旧版での原本復元に対応する検査を実装。下表の開始版で確認 | 試験待ち。配布候補と開始版の組み合わせごとに、パッケージと復元の記録が一致するまで未確認を維持 |
| 047 | Broker・隔離・専用経路を実装。過去の独立レビューと模擬試験は個別に記録 | 試験待ち。対象SHAを記した独立レビューとOS別の実ゲーム受入が必要。Solarisは020の再開後に扱う。一般Doorの057と重複計上しない |
| 049 | 全UIの入会操作、日英の受付例とWeb実画面を反映。掲載画像の参照・出典・ハッシュを検査 | 試験待ち。公開候補で文言、ボタン、操作が変わったページを現物と照合し、差がある画像だけ再取得 |

### 038の開始版別の記録

[PR先頭 fca874f](https://github.com/matsuotakeshi/liner-notes/commit/fca874fefdff427e255c7f14127dbcc3f0ae9f97) で検査した試験用マージは `d81129479b6fa226ea540c66463aa5ce1c8bc2e5`、開始版は公開v0.77（`2cff97172faaf45931c9a89f301352737923158c`）。以下は全て試行1。各記録で対象SHAと3保存方式の結果を照合した。

| 対象 | 検査に使用したもの | この結果で確認できないもの |
|---|---|---|
| [FreeBSD 15.1-RELEASE-p6 amd64](https://github.com/matsuotakeshi/liner-notes/actions/runs/49053034326/artifacts/16651006410) | 旧pkgの展開物とPRビルド。日本語RTBBSと英語MMMの局別表示も確認 | 実pkgの取引。統合後に同じ開始版の隔離jailで更新・旧版復旧を確認。試験用改訂 `revision_only_fixture=true` は正式候補から除外 |
| [Debian 13 amd64](https://github.com/matsuotakeshi/liner-notes/actions/runs/49053034357/artifacts/16650112157) | 公開DEB 4点と試験用改訂を使うコンテナ | 正式候補のサービス起動、AppArmor強制下の更新・復旧 |
| [Rocky Linux 10 x86_64](https://github.com/matsuotakeshi/liner-notes/actions/runs/49053034353/artifacts/16651025516) | 公開RPM 3点と試験用改訂を使うコンテナ | 正式候補のサービス起動、独立採番のSELinux RPMを含む強制下の更新・復旧 |
| [旧版と候補のソースビルド](https://github.com/matsuotakeshi/liner-notes/actions/runs/49053034341/artifacts/16650132081) | 退避・復元と混在版の局間連携 | OS別の配布物やサービスの復元 |

配布候補では対象別に開始版、旧パッケージと候補のSHA-256、候補のソースSHA、実行・試行番号、復元先、復元後の整合性とサービス起動結果を突き合わせる。異なる開始版には流用しない。
`ci/deploy_release.py` の `rehearsal_coverage` はLinuxの試験用改訂を正式な復元記録に昇格させない。実局の開始版と稼働確認は本調査の範囲外。

### 049の画像と操作説明

- [端末出力](https://github.com/matsuotakeshi/liner-notes/actions/runs/49053034336/artifacts/16651035079) と [Web実画面](https://github.com/matsuotakeshi/liner-notes/actions/runs/49053034341/artifacts/16650546619) は038と同じ試験用マージ。端末120件とWeb 8件の撮影記録・言語・権限・ハッシュを照合。前者の入会操作とMMMの受付例を[登録手順](../../manual/accounts.md)、後者を[Web操作](../../manual/web-users.md)に反映。過去版は[旧画面](https://github.com/matsuotakeshi/liner-notes/tree/fca874fefdff427e255c7f14127dbcc3f0ae9f97/docs/manual/assets)と照合できる。
- [掲載画像の記録](../../manual/assets/ui-capture-provenance.json) は端末44枚とWeb 8枚。端末のうちWWIV 4枚と絵理香K版6枚は掲載コミットにある画像とバイト一致。撮影時の実行SHAは未確認のため `published_commit` で区別する。過去の画像を今回の撮影件数には加えない。
- 公開前に変更されたページを言語・画面・利用権限別に対照する。画像の差し替え時は出典、SHA-256、追加ファイルのPorts一覧を更新する。`scripts/manual/check.py` が掲載画像の過不足、二重登録、ハッシュと参照を検査する。画像と実際の操作が一致するかは別に確認する。

## v0.78候補の試験範囲

2026年12月13日に #303 を `582c76dfcc291349b35c67a49b462dffca810a11` で統合した。通常統合の結果と、採番後の17環境・配布候補の結果を別々に確認する。次の3件は利用者の指定により別管理とし、合格には数えない。

| ID | 再開条件 |
|---|---|
| 010 | OS固有の変更で実際に増分再利用が成立した時に、出所と今回の試行を照合する |
| 015 | 旧版0.76.4を正規導入したopenSUSE i586の隔離スナップショットを確保する。新規導入試験では代替しない |
| 055 | 物理モデムと実回線のある試験局で発着信と切断を確認する |

Linuxのパッケージ試験では従来の試験改訂に加え、配布用の本体・Web・リンクとDebianの追加ポリシーを別のコンテナで検査する。`distribution` はそのファイル名とハッシュを表す。旧版からの3段階で登録結果を照合し、試験改訂と異なる場合は失敗する。systemdとMACの実機受入は別に判定する。

## 操作とデータ

| LN-SV | 操作・合格条件 | 照合先 |
|---|---|---|
| 002 | MMM・MASHで `pfile -b` は従来のテキスト。`-bin` で明示した場合だけZMODEMでバイナリを受け、`-get` で取得。上限10 KiB、接続中の1枠を共有し、失敗時は旧内容を維持。本文への引用や端末への直接表示は禁止 | `tests/test_zhost.c`、`tests/test_zmodem_menu.py` の全バイト往復と超過拒否、`tests/test_display_resources.py` |
| 006 | [フォーム経路表](WEB_FORM_ROUTES.tsv) の action はWeb操作、group は分類、role は最低権限、capability は必要な機能、primary と legacy は通常時と機能不足時の経路。exchange は従来の文字コマンド経由。chat.room は機能不足時に拒否。対話型Doorの遊技や端末のZMODEM操作は端末で行う | `tests/test_web_form_routes.py` が登録集合とハンドラーを照合。接続先は記録用の代役で、実ブラウザーの試験とは別 |
| 027 | ボード設定保存後の履歴整理失敗を識別し、設定値を確認して整理だけを再実行 | 4d49dd2、[保管庫管理](VAULT_MANAGEMENT.md) |
| 028 | コピー登録直前の失効では未登録実体を回収。登録後のエラー、削除中断では再起動後に登録と実体を突合して復旧 | 59d1030、同上 |
| 048 | `liner-notes-doctor --capabilities --json` の `inspected=false` は機能照会。Linux・FreeBSD・SunOSの実機とステージの差を示す。実際の正常性は対象で通常の検査を行って判定 | `tests/test_doctor.py`、[障害対応](../../manual/troubleshooting.md) |
| 049 | 会員の10 UI主画面を日英4幅で80件、同10 UIの即時登録・承認待ちの端末出力を日英で40件取得する。Webは管理者のホーム・記事に加え、申請前と承認待ちのダイアログを日英で計8件取得する。合成データのみを使用し、Webの個人情報入力中・秘密入力中の画面は撮影しない。`capture-inventory.json` で本体版、撮影コミット、実行番号・試行、権限、言語、ファイルのSHA-256を照合 | `tests/capture_inventory.py`、Linuxと共有掲示板のCI成果物。PRの検証用マージコミットと配布版は区別する。過去版の記録は差し替えない |

## 更新・移植

- **038 / 040**　`ci/deploy_release.py` の `ci_runs.rehearsals` で対象局別に版、パッケージのSHA-256、試験実行番号を照合する。FreeBSD 15では旧版の版番号と隔離更新・復元の成功を要求する。リンクは同じ候補を使う隔離2局でプロトコル2、双方向の記事伝播、返信、取り下げ、再起動を確認し、サービス試験の証跡が揃った場合だけ記録する。詳細のない過去の結果からは推定しない。Debian 13とRocky 10の旧版試験は下記の独立した記録で確認する。各局の実際の開始版・配布物と一致する復元、実局の稼働確認は別途必要。`tests/test_freebsd_cd.py` は証跡の判定を検査する。
- **044**　`ci/native_receipts.py` の `compiler-smoke` はコンパイラ・ABIの確認。OpenBSD i386を正式配布対象に含めない。`core` と `x86-core` でもパッケージ試験は別。対象に追加する場合は、同一SHAでABI・依存関係、クリーン導入、起動停止、機能、旧版更新、再導入、削除後の設定・鍵・データ保持、旧版復元、Release Set照合まで実機証跡が必要。
- **053**　2ae8950 と `tests/test_deployment.py` で同一計画の再送と部分失敗後の再試行を分ける。完了済みの対象への重複適用と、未完了の対象の処理漏れを確認する。試験では実局に接続しない。

## 旧版からの復元と混在版の連結（038 / 040 / 086）

`Shared board visibility` のビルド対象時に、v0.77のコミット `2cff97172faaf45931c9a89f301352737923158c` と検証対象を別々にコンパイルする。開発版と旧版で表示版が同じ場合にも、`previous-release-rehearsal` の `previous-release.json` に双方のソースSHA、本体・DB変換ツール・リンクサービス・接続モジュールのSHA-256、実行番号と試行番号を残す。PRでの検証対象はチェックアウトしたマージ候補。記録の `scope` は `source-rehearsal` とし、CDの適用許可には使わない。

- `tests/test_previous_release.py` は旧版で会員、UI設定、親記事、返信、私信を作成する。ファイル、SQLite、構造化SQLiteの各方式で旧版バックアップを開発版へ復元し、ログイン、追記、次の自動ID、再バックアップと再復元を確認する。同じ旧版バックアップを旧版で別途復元し、更新後の追記が混入していないこと、元ファイルとバックアップのハッシュが変わらないことを確かめる。
- 承認待ちの詳細申請も旧版で作る。申請直後、開発版に復元した直後、旧版に切り戻した後の3回、ログインが拒否され、管理者からは申請者情報とSYSOP宛の連絡が読めることを確認する。管理者指定ファイルは復元データの外に置く。
- 承認は開発版のコピーだけで行う。受付停止の状態で再起動し、MMMで申請時のIDを使ってログインする。次の自動IDが重複しないこと、再バックアップ・再復元した後に一般会員として公開プロフィールを確認できても申請詳細の管理操作は拒否されること、MASHにも同じIDで入れることを検査する。
- v0.77の `db-backup` は読み取り専用でもSQLiteの補助ファイルを生成し得る。旧版ツールには停止時の全ファイルを照合した複製を渡す。既存ファイルの変化、新規の空でないWAL、想定外の追加を失敗とする。開発版は複製の準備をツール側で行い、出力前後の元ディレクトリの全ファイルとハッシュの一致を要求する。`tests/test_backup_snapshot.py` では未チェックポイントの確定済みWAL、補助ファイルのリンク拒否、書き込み失敗時の後始末も検査する。
- `tests/test_link_service.py` は旧版の相手局で旧版の本体、デーモン、保守コマンドを使う。相互TLSとプロトコル2で双方向の投稿、返信、取り下げ、停止・再開、再送を確認してから、旧版側を停止して両サービスを開発版へ切り替える。局IDの保持、停止中の投稿の反映、取り下げ済み記事、返信先、両局の未処理件数を再確認する。
- 実行場所はGitHubホスト上の一時領域。保存データと鍵は試験専用。各OSの実配布物からの更新、別の開始版との互換性、実局の鍵や配送先を用いた疎通を判定しない。

### 配布済みLinuxパッケージからの更新と復旧（038）

Debian 13 amd64とRocky Linux 10 x86_64の新規ビルドでは、既存の同一ソース改訂試験に続き、同じイメージIDから別の空のコンテナを起動する。`ci/previous_linux_packages.py` がv0.77の公開チェックサムと配布記録のハッシュを固定し、Ed25519署名、旧版SHA、OS別の本体・Web・連結のサイズとハッシュを照合する。DebianのAppArmor DEBだけは署名対象外なので、固定したチェックサム一覧とサイズで検査する。独立採番のRocky SELinux RPMはこの取引に含めない。

1. `ci/test-previous-linux.sh` で公開版を導入し、BBSユーザーでファイル方式、SQLite、構造化SQLiteの試験局を作る。停止した旧版のコピーから旧版管理ツールでバックアップを取る。
2. パッケージ管理経由で開発コードの試験専用改訂へ更新する。版番号と本体の変化、標準表示一式、局設定・メニューの保持とTelnet入会を確認する。`tests/test_installed_upgrade.py` からソース版と同じデータ検査を呼び、インストール済みの本体と管理ツールで復元、採番、読み書き、再バックアップ、再復元を行う。
3. 公開版パッケージに戻し、主要コマンド5点のハッシュ、設定・局別表示の保持、標準表示の撤去を照合する。旧版で更新前の退避物を別の場所に復元し、更新後の追記が混入しないことを確認する。

`tests/test_installed_display.py` では新規の試験局でもTelnetの承認待ち通知から、RAWでのログイン拒否、管理者による承認、MMM・MASHでの再ログインまでを検査する。管理者と申請者には別々の試験用パスワードを使う。

Linuxの旧版試験は `report.json` の `registration` に `seed`、`upgrade`、`rollback` 各段階の検査名を保存方式別に記録する。各工程の検査がすべて成功した時点で、試験局データを含まないJSONを出力する。工程の欠落・重複、順序違い、保存方式や検査名の不足、想定外の項目は失敗とし、診断出力は記録と分離する。

成功時のみ `previous-release-debian13` または `previous-release-rocky10` の `report.json` に両版のハッシュ、実行番号、試行番号、対象イメージを残す。増分再利用時には新しい試験証跡を発行しない。試験専用改訂を配布候補に混ぜない。systemd稼働中の更新、MACの強制適用、正式採番した配布物での受入、更新済みDBの旧版による直接利用や本番復旧を保証しない。

### FreeBSD 15 amd64の復元と局別設定（008 / 038 / 086）

| 実行場所 | 入力と操作 | 確認できる範囲 |
|---|---|---|
| PRのFreeBSD 15ゲスト | Ubuntu上でv0.77の署名、SHA、チェックサムとpkgを照合。ゲストの一般利用者がABIと個別ハッシュを確認し、本体・DB変換ツール・保守スクリプト計7点だけを取り出す | 旧版で退避、開発版で復元、旧版で原本から別領域へ再復元。`previous-release-freebsd15-payload/report.json` の `source_sha` は検証したマージコミット。`package_install=false` で、pkgの取引やrc起動の証跡には使わない |
| 統合後の隔離jail | レビュー済みmainと一致する準備ツールの `--baseline 0.77 --stage` で別のテンプレートを用意。既存の有効テンプレートは置換しない。検証機での選択・実行は別工程 | 旧版導入済み、候補更新・再導入後、旧版復旧後の各段階でインストール済みコマンドを使う。`previous_source_sha`、`previous_package_sha256`、候補SHA・pkgハッシュ、`registration` を照合。他の開始版では `registration` がnullのため、この3段階の合格に数えない |

両経路でファイル、SQLite、構造化SQLiteの各方式に合成した試験データを用いる。
承認前の拒否、記事・返信・私信、承認後のMMM・MASHログイン、採番継続、切り戻し後の承認待ちと原本保持を確認する。
`station_display` は別の一時局で日本語RTBBS入力案内と英語MMMメニューをTelnetで実際に読めた場合だけ記録する。
jailではさらに更新前に配置した局別2ファイルの所有者・モード・ハッシュを検査する。実局のファイルや会員情報は使用しない。

## 認証付きDoor（020 / 047）

| 要求 | 判定に使用する記録 | 保証範囲の限界 |
|---|---|---|
| 独立レビュー | [Brokerのレビュー](../DOOR_BROKER_SECURITY_REVIEW_20261120.md) の対象SHA・容量・再利用条件、[SSH受入](../DOOR_SSH_ACCEPTANCE.md) | 当時の対象範囲に限る。現行版全体の独立レビューは別途必要 |
| FreeBSDの起動と専用経路 | `ci/freebsd_upgrade_jail.py` が通常と `--dedicated` を実行し `door_checks` に区別して記録 | 隔離jail内の模擬ゲーム。実ロビーでの同時出撃を含まない |
| RockyのEnforcing、DebianのEnforce | `ci/selinux_door_services.py` の模擬サーバー、`ci/apparmor_workloads.py` の `area_probe` は別に判定 | 後者は実際のAREA-PC88を使った該当実行の証跡が必要。他のゲームには適用しない |
| Solarisの拒否と復旧 | [旧4ケース](../solaris/evidence/door-acceptance-ee0c398-20261124.txt) と [当時のSMF](../solaris/evidence/door-main-smf-20261124.txt) を区別。現行の `ci/solaris_door_bbs_acceptance.py` は通常終了、切断、チケット保留、Broker停止、再起動後の再認証と監督停止・マウント解除を要求 | 隔離試験用。新5ケースの実機結果、正式パッケージでの導入・起動・復旧は旧証跡から認定しない |

[旧設計の後続事項](../DOOR_BROKER.md) の実装者レビューと、PR #153 の `6d58303` を対象とした独立レビューは別の記録。指摘された受付履歴の容量は046で追跡済み。
現在の対象版については以下をひとまとめに合格とせず、各行の証跡を照合する。

| 対象 | 次に必要な記録 |
|---|---|
| 020 Solaris 11.4（再開時のみ） | `quit`、`disconnect`、`withheld`、`broker-down`、`broker-recovered` の順序、監督停止とマウント解除を含む隔離実行結果。通常配布に進む場合は、配布物からの導入・SMF起動・再起動・復旧と、対象ゲームでの認証・切断・再接続を別々に確認 |
| 047 FreeBSD | 実ロビーへのTelnet・SSH入場、本人への紐付け、共同出撃、切断後の再接続と枠回収。模擬ゲームや旧版の限定試験と分ける |
| 047 Rocky Linux・Debian | 実際のゲームと対象OSごとに、適用中のMAC、起動・終了、拒否と復帰を照合。別OSの結果を転記しない |
| 047 現行版レビュー | 対象SHA、独立した確認者、レビュー対象、各所見への対応と再確認を記録。以前の組合せに対する私有の試験資料やソースは公開しない |

実ゲームの受入では対象OS、BBSのSHA、ゲームの版、接続方式、起動経路、本人の復帰・再接続、拒否と実行枠回収を記録する。AREA-PC88ロビーの認証付き経路と単独版、StarRoute Traders、JNetHack、The Clans等の一般Doorは別々に扱う。本変更だけで実ゲームの現行版受入やLN-38全体の完了とは判定しない。

## 旧台帳の証跡不足5件の再照合（2026年12月13日）

### 039 本番配備の権限

照合対象は [main `b5726018`](https://github.com/matsuotakeshi/liner-notes/commit/b5726018b1d3c25df2cc4f8a7ae9d626584a3ec8) の3ワークフローと、2026年12月13日 12時14分（日本時間）のGitHub上の設定。設定はコミット外で変わるため、次の配備時にも[承認条件](../../manual/upgrade.md)を再確認する。

| GitHub Environment | 用途 | 必須承認者 | 許可する参照 | 管理者の保護規則バイパス |
|---|---|---|---|---|
| [production](https://api.github.com/repos/matsuotakeshi/liner-notes/environments/production) | SSH接続の確認 | オーナー1名のみ | ブランチ `main` 1件のみ | 無効 |
| [production-release](https://api.github.com/repos/matsuotakeshi/liner-notes/environments/production-release) | リリース事前確認と配備のapply | オーナー1名のみ | ブランチ `main` 1件のみ | 無効 |

再確認には各環境の公開APIで `required_reviewers` の人数・種別・所有者との一致、`can_admins_bypass`、`deployment_branch_policy` を調べる。両環境で個別のブランチ制限が有効。各URLの末尾に `/deployment-branch-policies` を付け、総件数と全件の種別・名称を照合した。タグやワイルドカードの許可はなかった。設定値の照合は特定の配備への承認を意味しない。

[ローカル試験](../../../tests/test_deployment.py)では既定のplanから本番に接続しないこと、承認と対象の結び付け、実行試行の一致を検査した。再現コマンドは `python3 tests/test_deployment.py -k test_environment -k test_approval -k test_default_plan`。これら3件は専用の試験データを使う。

#### 本番3局の実効権限と鍵の用途分離

2026年12月13日 13時36分～13時39分（日本時間）、管理者の承認を受け、管理者側の登録状態と配備ユーザー側の実効権限を読み取り専用で照合した。固定ホスト鍵を検証して接続した。GitHubの両環境も同じ時間帯に再確認し、上表と一致した。

| 局 | 配備ユーザー | 登録公開鍵 | 実効sudo許可 | 起動ファイル・配備設定の保護 |
|---|---|---|---|---|
| FreeBSD | 非root・専用グループのみ | 配備用1件と一致 | 引数なしの固定ヘルパー1件 | 管理者所有・配備ユーザーの書き込み不可 |
| Rocky Linux | 非root・専用グループのみ | 配備用1件と一致 | 引数なしの固定ヘルパー1件 | 管理者所有・配備ユーザーの書き込み不可 |
| Debian | 非root・専用グループのみ | 配備用1件と一致 | 引数なしの固定ヘルパー1件 | 管理者所有・配備ユーザーの書き込み不可 |

- 配備専用アカウントのグループと登録公開鍵を照合。各局の登録ファイルで有効行・解析結果はともに1件。配備用公開鍵に対応する専用アカウントでの接続も確認した。
- [配備要件](../../manual/upgrade.md)と各局のsudo許可一覧を比較。別の許可はなく、引数を許可しない指定まで確認した。権限確認のためのヘルパー起動は行っていない。
- [導入手順](../../../ci/install-deploy-helper.sh)にある起動ファイル、補助モジュール6点、配備設定と親ディレクトリを確認した。いずれもシンボリックリンクではなくroot所有で、グループ・その他への書き込み許可はなかった。配備アカウントからも書き込み可否を照会し、実際の書き込みは行っていない。
- [採番時の17環境](../../../ci/native_receipts.py)に対応するCI用公開鍵をCI親機上で配備用公開鍵と個別に照合し、17件すべて不一致を確認した。CI用と配備用の鍵の共用は確認されなかった。検証VMは起動していない。

以上で039の調査範囲を確認した。鍵や指紋、設定原文は収録しない。これは確認時点での判定であり、今後の配備・権限変更を承認するものではない。鍵や権限、配備経路を変更した場合は再照合する。本番の再照会には別途承認が必要。

### 067 WANI-BBS

[巡回試験](../../../tests/test_wani_bbs_ui.py)と[原典と現行の巡回の比較](WANI_BBS_REFERENCE.md)で適用範囲を確定した。`cont` は新着一覧で入力を待つ。調査の完了をDOS/V版の無停止出力の実装や旧端末の互換認定に読み替えない。

### 資料収集を保留した3件

以下は2026年12月13日の判断で `DEFERRED` とした。調査時の `UNKNOWN` は保存する。原版との一致・不一致は未確定であり、現行機能の削除や互換性の認定は行わない。

| ID | 再開に必要な資料 | 照合する内容 |
|---|---|---|
| 063 [KTBBS](KTBBS_UI.md) | 版が分かる標準配布物の説明、マニュアル、匿名化した操作記録 | Doorと一行会議を分け、原版の標準機能か局独自の追加かを確認する。入口、選択、実行または投稿・閲覧、復帰を比較する |
| 064 [BIG-Model](BIG_MODEL_UI.md) | BigMAP等のクライアント名・版、接続条件、試験データによる送受信記録 | 同じ操作で要求と応答のバイト列、改行、制御文字、文字コードを比較する。見た目の一致だけで旧クライアント互換とは判定しない |
| 085 [絵理香K版](ERIKA_K_UI.md) | Ver1.93の正式マニュアルまたは同版と分かる操作記録 | 編集開始、行編集、保存・破棄、`BXS`・`BWX` 等の引数と結果を個別に確認する。旧版の記録とLiner Notes標準エディタによる補完を区別する |

064の通信記録だけで比較できるのは記録された操作の範囲に限る。PC-98向けクライアント自体の動作確認には、該当版が動く実機または再現性を確認したエミュレータと接続環境が必要。今回は原典収集も実行試験も行わない。

再開時は資料の版と該当箇所、比較したLiner NotesのSHA、試験条件、期待した操作と実際の結果を記録する。原典や通信ログは転載しない。

## ZMODEMの継続転送（LN-SV-056）

Linux compatibility の `zmodem-soak` は、転送関連コード・試験や対象ワークフローの変更、採番、手動実行、比較不能時に追加する。既存のRocky Linux 9の短時間試験は継続する。文書のみの変更では起動しない。

GitHub-hosted Ubuntuで固定版lrzszを検証して構築し、[運用手順](../../manual/operations.md)の24組、各16ファイル、64 KiB、900秒、最低2バッチの条件を使う。各組で受信した全件のファイル名・容量・SHA-256を検査し、全組の稼働区間が900秒以上重なることを単調時計で確認する。`zmodem-soak` 成果物のJSONに対象SHA（PRは検証用マージ）、実行番号・試行、OS、バイナリのハッシュ、組別・全体の完了量を保存する。試験は実エンジン間のローカル通信であり、BBSの接続・転送枠の割当、最大バイト数、実回線、他OSの受入を含まない。

### BBSを通す24枠の継続試験

`zmodem-bbs-soak` は別の試験局に合成した24会員を用意する。Telnetの保管庫から全員がアップロードに入り、各受信側のZRINITを受け取ってから送信を開始する。1枠は上限の1 GiB、他の23枠は各8 MiBとし、送信側を調速する。各転送の開始から公開完了までの共通区間が900秒以上あり、全枠が通常操作に復帰し、登録された容量・SHA-256の全組が一致し、スプールが空のときだけ受入票を出す。局のアイドル上限は1800秒、受信補助のタイムアウトは1500秒。全24枠で同時に1 GiBずつ送る試験や16 GiBバッチの実送信、実回線を使った試験は含まない。
