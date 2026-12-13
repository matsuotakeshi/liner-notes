# CI/CD恒久運用方針

制定: 2026-11-09。本方針は0.74.1だけでなく、以後のすべての機能追加・修正・移植・パッケージ更新に適用します。実装、自動テスト、CI、パッケージ検証を一連の開発プロセスとして扱います。

開発手順は [CONTRIBUTING](docs/CONTRIBUTING.md)、ワークフローと配備前検査の詳細は [CI/CD設計・検証記録](docs/development/release-ci/CI_CD.md)を参照してください。過去の検証結果や個別の作業許可は、現在の成功証跡・恒久的な本番変更許可にはなりません。利用者向け文書の正本は引き続き [統合マニュアル](docs/manual/overview.md)です。

## 既存の検証設備を継続利用する

| 環境 | 用途 |
| --- | --- |
| GitHub-hosted Runner | PR検証、Linux互換性テスト、隔離したRPM/DEB生成・検証 |
| 10.0.0.54 / Ubuntu | Self-hosted GitHub Actions Runner、ネイティブCIの起点 |
| 10.0.0.50 / FreeBSD | ネイティブビルド・テスト・pkg生成 |
| 10.0.0.51 / Rocky Linux | ネイティブビルド・テスト |
| 10.0.0.59 / Debian 13 | ネイティブビルド・テスト |
| 10.0.0.61 / Debian 12 amd64 | releaseプロファイルの本体検証 |
| 10.0.0.53 / Ubuntu 26.10 | releaseプロファイルの本体検証 |
| 10.0.0.52 / Solaris 11.4 CBE | 通常マージと採番マージの本体回帰検証。単体の追加実行は手動 |

設定済みSSH鍵、固定ホスト鍵の照合、既存CIアカウントを使います。ホスト鍵検証を無効化したり、パスワード認証やroot接続へ安易に切り替えたりしません。既存RunnerやVMを不必要に作り直さず、CIを無視して代替検証環境を新設しません。再現調査の手動試験は補助とし、必要な検査は既存CIへ取り込みます。

## 標準開発フローと完了条件

1. 最新mainから開発ブランチを作成し、変更と対応する自動テストを追加・修正する。利用説明・設定・制限は該当する統合マニュアル章も更新する。
2. PRを作成し、変更内容を自動検査またはAIによるレビューで確認し、GitHub-hosted Runnerで適用される必須CIの成功を確認してmainへ統合する。開発PRへの人手によるレビュー・承認は必須としない。手動試験だけで完了としない。
3. 採番を伴わない統合後は、同じmainコミットに対する `Multi-OS Native CI` の対象環境と最終ゲートの成功を確認する。全範囲の対象は7環境。対象は FreeBSD 15、Rocky Linux、Debian 13、Solaris 11.4、FreeBSD 14 i386、Debian 12 i386、openSUSE Tumbleweed i586。ログと検証結果はOS別に保存する。
4. 変更に応じて `FreeBSD 15 Package CI`、`Rocky 10 Package CI`、`Debian 13 Package CI` の候補生成・検証を確認する。リリース時は対象パッケージと `Release Set Verification` の同一SHA照合を完了する。
5. 失敗、キャンセル、スキップ、未完了を成功扱いしない。原因を調査して修正または根拠のある再検証を行い、最終コミットの証跡を残す。古い成功で新しい失敗を隠さない。

CIを通すためだけのテスト無効化や検証条件の緩和は禁止です。必要な環境が利用できない場合は検証未完了として報告し、手動試験で成功に置き換えません。

## 検査範囲

| 入口 | 対象と試験 |
| --- | --- |
| PR | FreeBSD 15、Debian 13、Rocky Linux、SolarisをGitHub-hosted Runnerで検証。変更の影響範囲に従って該当するジョブを実行 |
| 非採番のmainマージ | FreeBSD 15、Debian 13、Rocky Linux、Solaris、FreeBSD 14 i386、Debian 12 i386、openSUSE i586の7環境。OS固有の変更は下記の増分条件を適用 |
| 採番のmainマージ | 17環境。通常マージの7環境とDebian 12 amd64・Ubuntu 26.10で本体を検証。FreeBSD 14 amd64、NetBSD 11 amd64・i386、Ubuntu 22.04・24.04・26.04、OpenBSD 8 amd64・i386はC11プログラムのコンパイル・実行を検証 |

ネイティブCIは1環境につき1ジョブで、ログと結果をOS別に保存します。Linux向けのサニタイザー、32ビットストレージ、端末メニュー、共有Doorは独立したGitHub-hostedジョブです。

OpenBSD 8 i386の本体ビルドは、標準のSQLiteパッケージと `make runtime` を使う実機検証として記録します。releaseプロファイルの自動検査はC11と32ビットx86 ABIです。

## 採番マージのCI

mainへのpushで、push前後の `docs/manual/manifest.json` の `version` を比較します。
版が変わると登録済み全OSの `release`、同じ版なら通常の `merge` を選びます。
版の変更はmanifestだけの差分でもビルドと試験が必要です。比較できないpushは失敗として記録します。
自動実行の表示名は `Multi-OS Native CI (auto)` で、実際に選んだプロファイルは実行サマリーに記録します。
mainからの手動実行では引き続きプロファイルを選べます。
採番マージの `Release Set Verification` は、全OSの結果が揃い、パッケージと同じSHAの
`native-ci-release-fleet` を照合できてから証跡を保存します。
`RELEASE-FLEET.json` の `gate.run_id` と `gate.aggregate_attempt` は集約ジョブの実行と試行です。
取得元の番号、対象SHA、全17環境の種類と結果を照合します。採番pushの実績は
`gate.event=push` かつ `gate.numbered_push=true` の場合に限ります。
手動のrelease検証は区別して保存し、各OSの個別ジョブを同じ試行で再実行したとはみなしません。

## 非採番時の増分検証

単一OSに限定できるパッケージ・移植の変更を共通判定で分類します。PRでは対象OSの検査を実施します。
mainのネイティブCIは、push前のコミットに成功証跡がある場合に限り、該当OSと関連する32ビット環境を再試験します。
対象外のOSは `native-ci-incremental-results` に明記します。共通ソース、複数領域・判定不能、手動実行、採番マージでは全範囲を検証します。

Debian 13とRocky 10の非採番パッケージCIは、対象外ディストリビューション固有の入力を除いたソースでビルドします。
相手側だけの変更では、ソースと生成マニュアル、コンテナイメージID、依存パッケージ一覧とリポジトリメタデータを照合します。
直前のmainに紐づく成功済み成果物について、元の実行・試行番号・ZIPと個々のパッケージのSHA-256を検証し、入力が一致したときに再利用します。
一致しない場合や証跡を取得できない場合は再ビルド・再試験します。FreeBSDの配布物は全追跡ファイルのソースアーカイブを含むため、通常どおり生成します。

再利用を含む場合、Release Setは評価対象のSHAとOSごとの実SHAを `liner-notes-incremental-release-set` に保存します。
`INCREMENTAL-RELEASE-SET.json` の `reused=true` の行では `origin` が初回ビルド、
`evaluation` が今回の再利用判定です。両方の実行・試行番号、成果物IDとZIPダイジェストを保存します。
評価側のZIPは再利用を指示した記録で、初回ビルドのパッケージZIPとは内容が異なります。
両者の `input_sha256` は元の `BUILD-INPUTS.json` と一致する必要があります。
パッケージごとのSHA-256は従来どおり実ファイルと照合します。再利用が発生しなければ通し試験の証跡には数えません。
正式リリースと配備は同一SHAの成果物と個別の承認条件を使用します。

## PRとmainの重複実行

独立したGitHub-hosted検査の `CI scope checks`、`Shared board visibility`、
`Native CI Source Checks` はPRと手動起動で実行し、mainへのpushでは繰り返しません。
PRの対象パス・試験内容は維持します。マージ前に該当するPR検査を確認してください。
リリース候補や統合後の確認では、必要な検査をmainで手動起動し、対象SHAの証跡を
取得します。PRの成功を未検証のmainコミットの成功に読み替えません。

Canonical manualはPR、main・linux-support・release/**のpush、タグ、手動起動を
対象とします。通常の開発ブランチはPR作成後に自動検証されます。
mainの成果物と配備判定が参照する検査、ネイティブCI、パッケージ、Release Set、
更新試験は従来の起動条件を維持します。
変更範囲と残る制約は[CI重複実行の整理](docs/development/release-ci/CI_DEDUPLICATION.md)を参照してください。

## 文書のみの変更

Actions画面での確認方法と手動実行の扱いは[文書変更のCI運用ガイド](docs/development/release-ci/DOCS_ONLY_CI.md)を参照してください。

文書だけの変更ではビルド・実行試験・パッケージ生成を実施せず、Canonical manual（生成・リンク・検索・オフライン版の検査）と軽量ソース検査を実行します。これは「文書変更には対象外」という明示的な判定であり、試験成功の代用ではありません。上記のネイティブ試験必須・スキップ不可の規則は、判定で必要とされた試験に適用します。

- 共通判定は `ci/change_scope.py` と `.github/workflows/change-scope.yml`。ルートのMarkdown・ライセンス、`docs/`の文書・画像、既知のマニュアルJSON、`help/ja/`・`help/en/`のテキストを対象とします。具体的な許可リストは同スクリプトを正本とします。
- ソース・設定・テンプレート・ビルド/生成スクリプト・CI・未知のファイルを1件でも含めば、従来の全検証を実施します。実行可能ファイルやシンボリックリンクの変更も省略対象にしません。
- PRは分岐点からの全差分、pushはbefore～afterの全差分を確認します。名前変更は旧・新の両パスを確認し、変更一覧の300件制限は使いません。比較不能・空差分では文書向けの省略を適用しません。
- 必須Linuxチェック名は維持し、文書のみなら軽量な判定確認で終了します。ワークフロー全体のpath除外によるPendingは作りません。ネイティブVMは起動せず、mainの最終ゲートには対象外を記録します。
- `ci-change-scope` ArtifactとJob summaryに理由・比較範囲・変更パスを保存します。FreeBSDパッケージ生成が対象外なら、Release Setも同じ実行の判定記録を確認して対象外とします。存在しないパッケージを待ちません。
- `workflow_dispatch`と`release/**`・タグは省略対象にしません。文書だけを変更したSHAでパッケージが必要な場合は、mainの各パッケージCIを手動実行し、すべて成功した後に同一SHAを指定してRelease Setを実行します。Release Setは同一SHAのpushまたは手動実行の候補を照合します。
- 文書変更で生成されなかったパッケージやネイティブ証跡を、別SHAの古い成果物で補ったことにしません。本番配備の承認・前検査は変更せず、対象外のCIだけでは配備条件を満たしません。

## テストの拡張と証跡

新機能には原則として自動テストを追加します。既存ワークフローで検証できない動作はCIへの追加を検討し、未自動化の範囲と補助検証の結果を明記します。重点項目は次のとおりです。

- FreeBSD・Linux間の互換性、既存データ・設定の後方互換性。
- パッケージの新規導入・更新・削除とユーザーデータ・編集済み設定の保持。
- 日本語・英語UI/HELPの一致、WebUI、BBS間リンク、Door。
- バックアップの整合性、復元後のデータと動作。

結果は可能な限りActionsログ・Artifactへ保存し、PR/コミットSHA・実行URL・対象OS・試験範囲・制約を関連付けます。Artifactには秘密鍵、認証情報、本番DBや個人情報を含めません。保存期限のあるArtifactに加え、リリースに必要な証跡は配布物とともに保持します。

## 信頼境界と本番保護

Self-hosted Runnerと自宅検証VMには、mainへ統合した信頼済みコードだけを渡します。レビューの有無にかかわらずPRコードを自宅ネットワークや本番へ接続させません。`workflow_dispatch` / `workflow_call` の入口も対象refを確認し、main以外で自宅Runnerを起動しません。ワークフロー変更では自動検査またはAIによるレビューでイベント、refガード、実行Runner、鍵の到達範囲を確認します。運用規則の記載だけでブランチ保護や承認設定が変更されたとは扱いません。

`srv.ysni.org`、`rocky.ysni.org`、`debian.ysni.org` は本番局であり、開発用自動テスト環境として使用しません。本番接続の読み取り専用前検査は、承認された配備手順に限って開発CIとは別に実施します。

特に `srv.ysni.org` のFreeBSD OS、Apache、SofChatはCI/CDから停止・再起動・変更しません。本番OS・共有パッケージの一括更新も行いません。他局に対する過去の再起動許可も継続的な許可として流用しません。

## リリースと配備の分離

本番CDは既存 `Approved staged production update` の手動実行を使用し、
画面の既定は `scope=freebsd`・`mode=plan` とします。公開済みの正式タグ、署名manifest、
同一SHAの既存CI成功を必須とし、main全コミット・タグpushからの自動applyは行いません。
初回を含め毎回、対象局とrun/attemptに紐付いた明示承認を必要とします。
別ホスト保管が未導入の局では、管理者が明示的に同一ホスト保管を選べます。
どちらの方式でも、更新前に保管したarchiveのSHA-256照合と隔離した復元の成功を必須とします。
DebianとRockyも `scope=debian` と `scope=rocky` で個別に選べます。
全局更新は従来の `scope=all` として残します。単独配備の署名許可は他局では使えません。
リリースsetの全検査は維持し、CDから再ビルドやnative workflowを起動しません。
CI親機を本番SSHの中継にせず、既存hosted runner・専用資格情報・固定host keyを使用します。
手順と局ごとの導入・復旧条件は[バージョンアップ](docs/manual/upgrade.md)、旧設計の適用時期と再試行試験の範囲は[CI/CDの現行手順と保存資料](docs/development/release-ci/README.md)を参照してください。

原則としてCI生成物をリリース候補にします。pkg/RPM/DEBごとにソースコミットSHA、版、SHA-256を関連付け、同一ソースの成果物であることを検証します。FreeBSD pkgのOriginは **`comms/liner-notes`** を維持します。個別ビルドの成果物へ無断で差し替えません。

FreeBSDの配布用Portsは、`liner-notes-freebsd15-ports-distribution` Artifactから取得します。CIはpkgに使用したソースと生成済みの `distinfo` のハッシュ・サイズを照合し、pkgと統合マニュアルを同梱します。Gitの作業ツリーには、ソースアーカイブ自身を参照する `distinfo` を置きません。

Solaris IPSを同梱するリリースでは、候補コミットのmainで `Solaris IPS Package CI` を手動実行します。
成功後に `Release Set Verification` を同じ `source_sha` と `require_solaris=true` で実行します。
Release Setは実機試験の成功、ソースSHA、版、アーカイブ名、SHA-256を照合し、
`RELEASE-SET.json` の `components["solaris11.4-amd64"]` に記録します。
GitHub Releasesにはその実行の `.p5p`、`SOLARIS-PACKAGE.json` と、アーカイブを含めた
`SHA256SUMS` を掲載します。自動の3 OS検証は引き続きSolarisの手動実行と独立です。

パッケージ生成・検証、GitHub Release公開、本番配備は別の操作です。リリース依頼だけでは本番更新を許可しません。本番更新には必要なCI、リリース前検査、バックアップ・復元確認、対象と作業内容についての明示的承認が必要です。前検査の成功だけでは配備を開始しません。

運用ルールの変更もブランチ・PR・CIを通します。既存ルールと矛盾があれば、過去の検証記録を残しつつ現行規則を整理します。未実装の自動配備や未検証のOS対応を、利用可能・検証済みとは記載しません。

## ネイティブCIのオンデマンド実行

Actionsのネイティブマトリクス、CI親機のVMリース、WindowsのVM起動はいずれも最大4並列です。CI親機のAPT自動更新は試験の空き時間に実行します。詳しくは [ネイティブCIと親機の保守](docs/development/release-ci/NATIVE_PARALLEL.md) を参照してください。

`Multi-OS Native CI` はCI親機の共有サービスでFreeBSD 15、Rocky Linux、Debian 13の順にVMを確保し、SSH準備後に各OSのビルドと `make check` を実行します。各試験が終了するとVMを解放し、次のOSへ進みます。失敗・欠落・中止は最終ゲートに反映します。`CI guest compiler check` では個別のゲスト、または `all` を指定して、非rootでC11のコンパイルと実行を確認できます。

`32-bit Package CI` は手動で `main` を指定し、`inventory` で検証機の準備状況、`package` で候補と試験証跡を取得します。`all` は対象3台を順に確保します。通常の64bit用CI/CD経路には組み込みません。[32bitパッケージの設計と検証](docs/development/release-ci/X86_PACKAGES.md)を参照してください。

Debian 12とUbuntuは、mainの `Debian / Ubuntu Build and Test` で `target` を指定して検証します。各VMのログと `results.json` は対象名付きのアーティファクトに保存します。

手動の各OSワークフローも同じ実行処理を使い、全入口でmain限定・共通の同時実行制御を適用します。各ホストでは実行ごとに専用作業ディレクトリを作り、ホスト単位のロックも取得します。接続断・タイムアウト・中止を監視し、ビルドのプロセスグループを停止します。

FreeBSD pkg生成もCIアカウントの `~/ci/.liner-notes-native.lock` を共有し、native試験と同時に実行しません。`freebsd_package_lease.py` は既存のheartbeat・切断監視・子プロセス回収を再利用します。別途承認されたroot初回準備が同じロックを使う場合は、既存のregular fileを所有者・link数・inode確認のうえ読み取り専用fdで排他取得し、CI所有ファイルを書き換えたりソースとして実行したりしません。

`Rocky SELinux policy` のEnforcing受入は、既存のVMコーディネーターでRockyを確保してから、固定されたroot所有ヘルパーを照合・実行します。受入終了時にVMを解放します。

v0.77候補はRocky 10.2の基準ポリシー `42.1.18-4.el10_2.4` でビルドします。PRのコンテナで作るRPMは事前試験に使用します。mainのRocky実機ジョブは新規導入・再導入した候補のRPMと、登録されたモジュールのダイジェストを記録します。続くHostedジョブがRocky 10.3の隔離環境で公開済みv0.76.4から同じRPMへの更新を検査します。Release Setには実機試験を通ったRPM、`SELINUX-ACCEPTANCE.json`、`SELINUX-UPGRADE.json` が必要です。

検証機管理者は、レビュー済みmainの `ci/selinux_rpm_root.py` を `/usr/local/libexec/liner-notes-ci-selinux`（root所有、0755）、同じmainの `ci/selinux_root.py` を `/usr/local/libexec/liner-notes-ci/selinux_root.py`（root所有、0644）に配置します。どちらも親ディレクトリをroot管理とし、既存の固定コマンド用sudo設定を使用します。Runnerは両ファイルのハッシュを照合します。

OS別ログ、ソースSHA、アーカイブSHA-256、開始/終了日時、所要時間を `native-ci-results` Artifactへ保存します。実行手順と検証方法は [ネイティブCI並列実行](docs/development/release-ci/NATIVE_PARALLEL.md)を参照してください。文書のみの変更では上記の対象外判定を適用し、それ以外は従来の全試験を維持します。

Debianの実Telnetクライアントが初期プロンプトを待つ時間は、Multi-OS Native CIと
Debian単独CIの両方で30秒です。`Debian / Ubuntu Build and Test` でDebian 12または13を選んだ際は、
`telnet_start_timeout_seconds` に10〜120秒を指定できます。試験結果には適用した秒数が
記録されます。他OSの初期待ちと、ログインや投稿など後続操作の待ち時間は従来どおりです。

## Solarisのマージ後検証

mainへのマージ後、`Multi-OS Native CI` の `Native regression / solaris` が
同じSHAでSolarisのコア回帰を実行します。文書のみの変更は共通のCI判定に従います。
Solaris単体の追加検証は、`Solaris Native CI` で main を指定して手動実行できます。
公開済みリリースを配備する場合は同ワークフローの `release_tag` を指定できます。
署名済み配備マニフェスト、タグのコミット、配備コントローラーからの祖先関係を先に確認し、リリースのソースで Solaris core を実行します。
配備審査ではリリースとコントローラーの両方の SHA が一致する実行証跡を確認します。
FreeBSD の隔離更新は本番と同じ旧版を起点にします。テスト VM の既存テンプレートを保全したまま新しい起点を準備する場合は `prepare_freebsd_upgrade_template.py --baseline <version> --stage` を使います。

配備判定では、集約ゲートを通った同一SHAのマトリクス実行から、Solarisジョブの
成功とOS別Artifactを照合します。Solarisを含むマトリクスが導入される前のリリースには、
従来の単体ワークフローの同一SHAの証跡を使います。

## 監査の継続検査

Linux compatibility は GitHub-hosted Runner でセッション、SQLite、端末表示、巡回の単体試験を ASan・UBSan 有効で実行します。同じワークフローで Debian 12 i386 の ABI、2 GiB 超のファイル位置、構造化レコードの C/Python 相互変換を確認します。OS別パッケージの導入・更新は従来の Native CI で検証します。

Dependency audit は同梱 Web ファイルを元アーカイブと照合し、pip が解決した依存を含む正確な版を OSV へ照会します。対象ファイルを変更したPRと main で実行し、既存の版を再検査する場合は手動実行できます。OS提供ライブラリの修正状況はディストリビューションのセキュリティ情報と照合してください。

Debian AppArmor Enforce acceptance は、main の対象SHAを照合し、VMコーディネーターで Debian 13 を確保してから検査します。拒否試験を実行するには `enforce=true` を指定します。インベントリだけの実行では拒否試験の証跡は生成されません。

# Encrypted SSH candidate acceptance

`Embedded SSH Native Acceptance` is a manual, trusted-main-only candidate gate.
It reuses the existing native coordinator, per-host lock and CI keys. A receipt
must name `suite: ssh` and the exact SHA; ordinary `core` native success cannot
attest an encrypted SSH build. The SSH-only run does not repeat full regression.
Solaris is explicit-only here. See
[platform prerequisites and scope](docs/development/SSH_PLATFORM_ACCEPTANCE.md).
Missing libssh is a preparation failure; neither skipping nor OS auto-install is
permitted. The new native result remains distinct from Hosted client tests and
Rocky SELinux Enforcing acceptance.
