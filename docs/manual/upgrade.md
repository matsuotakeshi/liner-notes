# バージョンアップと切り戻し

<a id="upgrade-entry"></a>

[詳細導入マニュアル](install-freebsd.md)と併せて使用します。

## 開発版の表示ファイルを保護する

更新前に `display-local` と従来の局別メニュー、HELP、バナーを設定と一緒にバックアップし、ファイル名・ハッシュ・所有者・モードを控えます。標準の `display` は配布版ごとに変わります。更新後は局別ファイルを更新前の控えと比較し、配布標準は更新先のパッケージに含まれる版と照合します。

BBSの実行ユーザーで `--check-display-resources` に `--display-dir` と `--display-local-dir` を指定して検査し、日英のメニューと入力案内を確認します。切り戻す場合は旧版の標準ファイル、対応する設定とデータを一緒に戻します。旧版が新しい書式に対応していなければ、局別ファイルは保管して旧設定で起動します。同一ソースのパッケージ改訂を戻す試験だけでは、旧版で新しいDBを使えるかは分かりません。

## v0.77からの移行を別環境で確認する

1. 停止中の旧版でバックアップを作成し、開始版とハッシュを記録します。従来のファイル方式は `backup`、SQLite方式は `db-backup` を使います。[バックアップと復旧](backup-recovery.md)の手順で、別の空きディレクトリに復元してください。
2. 更新先のツールで復元したコピーを隔離環境で起動し、既存会員のログイン、UI設定、親記事・返信と私信を確認します。新しい会員の採番、返信・メールの保存、再バックアップと再復元も確認します。
3. 切り戻しの練習では、更新前のバックアップから旧版のツールで別のコピーを作り、旧版の本体・設定で起動します。更新後の追加分が失われるため、実際の切り戻し前に更新後の状態も退避し、差分の取り扱いを決めてください。
4. 局間リンクを使う場合は試験専用の局識別子と鍵を準備します。旧版と更新版の2局で双方向の投稿・返信・取り下げを確認し、片局の停止中の投稿が再開後に届くか確認します。再接続後も局の識別子、返信先、取り下げ状態が維持され、未処理件数が解消することを確認してください。試験局から本番の相手局に接続しないでください。

### 承認制の局で入会申請を確認する

試験局で更新前に申請を1件残し、発行された会員IDを控えてください。復元直後にそのIDでログインできないことと、管理者が申請内容を確認できることを両方確かめます。申請自体が消えていてもログインは拒否されるためです。

更新した試験局で承認し、再起動後に同じIDでログインします。MMM・MASHを利用する局では両方で確認してください。新しい会員にも別のIDが発行されることを確認します。

更新前のバックアップに戻すと、その後の承認や登録は反映されません。申請が承認待ちに戻ったことを確認し、更新後に発行済みのIDと承認記録を照合してから入会受付を再開してください。既存会員のIDを振り直さないでください。

## 32bit版をv0.77に更新する場合

候補の版とソースSHAを `RELEASE-SET.json` で確認し、配布セットの `x86-acceptance/<対象OS>/X86-ACCEPTANCE.json` の `checks.upgrade`、`scope.upgrade_from`、`release_scope` を照合してください。旧版のパッケージ、設定、DB、保管庫、SSH・局間リンクの鍵を保存し、別環境で復元できることを確認してから更新します。[バックアップと復旧](backup-recovery.md)

| 対象 | v0.77で確認した範囲 |
|---|---|
| FreeBSD 14 i386 | i386用の旧候補0.76.4からの更新とデータ保持。局間リンクには[検証したPortsの3pkg](install-freebsd.md#i386-link)が必要です。 |
| Debian 12 i386 | Bookworm用DEB `0.76.4-1~deb12` からの更新。対象は[本体・Web・局間リンク](install-linux.md)です。 |
| openSUSE Tumbleweed i586 | 新規導入、同一版の再導入、削除後の再導入とデータ保持。旧版v0.76.4からの更新は未検証です。 |

## 承認付き段階更新

署名を検証した公開版を、対象局と実行ごとの承認に基づいて適用します。
`production-staged-update.yml` は既定で `plan` を実行し、本番へSSH接続しません。

開発版では計画と適用記録の `ci_runs.rehearsals` に、選択した局別の対象版・本体パッケージのSHA-256・パッケージ試験の実行番号を残します。FreeBSDで旧版復元まで確認した場合は `previous_version` と `upgrade_run` を照合してください。`link` は同じパッケージを使った隔離2局でのプロトコル番号、双方向の投稿、返信、取り下げ、再起動の記録です。古い記録で詳細が欠ける場合は `null` になります。Debian 13とRocky Linux 10では、別の試験記録 `previous-release-debian13` と `previous-release-rocky10` も確認します。これらはv0.77公開版から開発中の試験専用パッケージに更新し、旧パッケージと更新前のバックアップに戻すコンテナ試験です。局別の設定と表示ファイルを保持できるか検査します。再利用で今回の試験が省略された場合や、対象版・ハッシュが異なる場合は、実際に配布する版で改めて検証してください。稼働局のサービス停止・再起動やアクセス制御は別途確認が必要です。`unverified` は未確認を表します。

配備前には実際の開始版・復旧用パッケージ・バックアップを別途照合してください。混在版の試験結果は、記録された版の組み合わせに限って参照してください。各局でのパッケージ更新と実局の疎通は別途確認します。承認・復旧の手順は従来通りです。
本番へのhelper・鍵・sudo設定の設置、および実際の更新は、それぞれ明示的な承認後に行います。
Rocky・DebianのSSHは管理対象名でホスト鍵を照合し、接続にはリポジトリに記録した各局の固定IPを使います。
本番機を検証先には使いません。
FreeBSDの候補pkg生成とnative試験は、既存検証機内の共通ロックで直列化します。
他OSの検証は並列のままです。CIの接続断・取消・時間切れでは検証プロセスを回収し、
ロック待ちや中断を成功済み試験として扱いません。

単独配備は `scope=freebsd`（画面の既定）、`scope=debian`、`scope=rocky` から選びます。
それぞれ設定済みの対象局だけを更新します。`all` の更新順序は
Rocky Linux → Debian → FreeBSDで、各局のヘルスチェック成功後に次局へ進みます。
mainへのpushやタグ作成だけでは配備しません。必要な条件は次のとおりです。

1. 公開済み安定リリースのtagと署名付き `DEPLOYMENT-MANIFEST.json` が同じ完全SHAであること。配備controllerは実行時の最新mainに固定し、release SHAがその祖先であることを確認します。リリース後の文書更新だけで既存リリースを作り直す必要はありません。ただし承認待ち中にmainが進んだ場合は新しいrunと承認が必要です。
2. native/Linux/pkg/RPM/DEB/Release Set/manual/deployment安全性、doctorの原本非変更試験、Solaris native、Rocky SELinux Enforcing、FreeBSD jail更新CIがreleaseと同一SHAで成功していること。controller自身のSHAでもdeployment安全性試験の実行成功が必要です。apply時の本番SSH事前検査は現在のcontroller SHA・同じscopeで実行し、実際の検査step完了から1時間以内であること。planでは本番接続を要求せず未確認と記録します。文書変更によるskipは実行済み試験として認めません。controllerだけが新しいSHAであることを理由に過去のrelease検証を他のreleaseへ流用しません。
3. CI由来manifest・Release Set receiptと、ダウンロードしたpackageの名前・版・サイズ・SHA-256が一致すること。
4. `production-release` Environmentにmain専用のブランチ制限とオーナーのrequired reviewerが実在すること。
5. 今回のrun summaryに示す承認文をそのまま承認コメントへ記載すること。単独配備では対象局1件が入ります。承認文は例を流用せず、そのrunが示す対象を確認します。異なる対象・古いrun/attemptの承認は再利用できません。

### 再試行と復旧の判断

同じ配布物を再承認した場合、成功済みの局は稼働状態を再確認し、再インストールを省きます。途中で失敗した局の復旧待ちは、再承認しても解除されません。後続局へ進まず、失敗した局の状態記録とバックアップを保全して復旧計画を確認してください。

- 更新記録は局・OS・移行元の版・移行先の版・SHA・実行番号と試行番号の組で管理します。パッケージの更新成功、更新前の隔離復元、障害後の旧版への復旧を別々に記録します。他局や別の開始版での成功を復旧の根拠にはできません。
- 共有ボードを使う場合は、計画に各局の[リンク方式と版の混在条件](links.md)を記録します。protocol 2 同士でも親記事取り消し後の返信の可視性が旧版と異なる場合があります。隔離した試験局で双方向の投稿・返信・取り消しを確認し、該当する試験の実行番号を計画に結び付けます。局単体の稼働確認では伝播結果は分かりません。

### 1局だけを配備する操作

局ごとに準備状況を確認します。初回のhelper・公開鍵・最小sudo権限・バックアップ保管先・
site profile設置には別途承認が必要です。旧版のhelperは対応していない単独配備を拒否するため、
新しいcontrollerだけを反映して本番準備完了とは扱いません。

1. 必要なCIが完了した正式な `v版` リリースを選び、数値release IDを確認します。
   監査用タグ、draft、prerelease、署名manifestのないリリースは対象外です。
   既存CI成果物から署名manifestを準備し、承認した公開作業でリリースへ添付します。
2. Actionsの `Approved staged production update` でmain、release ID、
   対象局のscopeと `mode=plan` を指定し、SHA・パッケージ・既存CIの結果を確認します。
   この操作はSSH接続、ビルド、サービス操作を行いません。
3. 本番読み取り確認の承認後、`Production SSH Connectivity Test` をmain・
   配備と同じscopeで実行します。ホスト変数は `production` Environmentで設定します。
   `LN_VPS_FREEBSD_HOST`、`LN_VPS_DEBIAN_HOST`、`LN_VPS_ROCKY_HOST` は、
   各環境の承認済み接続先と一致する必要があります。
   選んだ局へ `ln-deploy` と固定ホスト鍵で接続します。
   scopeごとに最新の実行を確認し、他局の成功や全局疎通で代用しません。
   これはOS/CPUとSSHの検査であり、バックアップやhelper導入の証明ではありません。
4. 準備と復元検証を確認したうえで同じrelease ID・scope・`mode=apply` を
   新規実行します。その実行のplan summaryを確認し、`production-release` の承認欄へ
   **その実行**の承認文を記入します。事前のplan-only実行の文は使えません。
   初回だけでなく毎回、明示承認が必要です。
5. applyはCI・tag・承認・hashを再確認し、選んだ局用のpkg、DEB、またはRPMセットだけを転送します。
   承認待ちにmainが進む、接続検査が1時間を超える、CIが失敗へ変わる等の場合は拒否します。
   新しい接続検査と必要に応じて新しいapply実行・承認を行ってください。

既存の3 OS署名release setと全リリース検査は単独配備でも維持します。
配備時にCIの再ビルドを起動したり、別SHAの成功で不足を補ったりしません。
CI親機から本番へ中継せず、既存GitHub-hosted runnerから直接SSH接続します。
本番専用runnerの新設は不要です。接続できない場合もホスト鍵照合を無効化せず、
接続制限と経路を確認してから別途設計します。

計画確認もapplyも既存の配備用排他グループを使い、稼働中の更新を自動取消しません。
host側ではさらに機械単位のロックと永続状態で二重更新・失敗後の再更新を拒否します。
DB schema変換コマンドはこのCDから自動実行しません。DB移行が必要な版は、停止中の
別コピーでの変換・復元検証と切替手順を先に承認し、既存DBのまま更新できると推測しません。

### 配備用の資格情報と保全

配布計画の署名鍵と実行承認の署名鍵は分離します。`scripts/deploy_manifest.py` は既存の
`verify_release_set.py` で確認済みのCI成果物だけから署名計画を作成します。
任意のRocky SELinux RPMも更新する場合は、候補の `rocky10-selinux/` を用意し、
`deploy_manifest.py --with-selinux` を指定します。ポリシー独自の版番号を保持しつつ、
本体と同じsource SHA、専用policy CI成果物、Release Setのcomponents、サイズとhashを
照合します。本体3パッケージの検証で代用できません。既に導入済みのpolicyを更新計画から
省略すると、サービス停止前に拒否します。
リリース公開や本番更新は実行しません。root側helperは公開鍵を固定し、短期の実行承認と
署名計画の両方を検証します。公開鍵はrepository variable `LN_RELEASE_PUBLIC_KEY`、
実行承認用秘密鍵は保護Environmentの `LN_DEPLOY_AUTH_KEY`、SSH鍵は既存の
`ID_ED25519_LN_DEPLOY` を使います。秘密鍵を原稿・issue・Artifactへ貼らないでください。

host側は `/etc/liner-notes-deploy/host.json` と公開鍵をroot専用で設置します。
導入補助 `ci/install-deploy-helper.sh OS名` はhelperの配置だけを行い、sudo権限・鍵・
サービスの変更は行いません。OS名は `rocky10`、`debian13`、`freebsd15` です。
sudoは `ln-deploy` に対し引数なしの `/usr/local/libexec/liner-notes-deploy-host` だけを
許可します。一般的な `sh`、`systemctl`、`pkg` のsudo許可を与えないでください。

root管理profileにはtarget、private state directory、incoming directory、公開鍵、
導入済みサービス、旧package manifest、停止確認用PID一覧、バックアップ対象、
復元照合用SELECT、別コピーのBBS起動設定 `restore_application`、ローカルのlogin/article/mailヘルスチェックを設定します。
有効なWeb/link/登録Doorには追加のprobeが必須です。profileのprobeには検証会員の
秘密情報が入り得るためrootのみが読み書きできるようにし、GitHubへアップロードしません。
probeはlocalhostへの送受信で、任意のroot shellコマンドではありません。
稼働中のサービスがTelnetの場合は該当probeに `"transport": "telnet"` を設定し、最初に接続時の
プロンプトを待つ交換を置きます。サーバーによるエコーの交渉が成立してからコマンドやパスワードを送ります。
RAW接続で起動する隔離復元側のprobeは `transport` を省略します。
局間連携の管理ソケットで確認する場合は、`link` probeに `"transport": "link-status"`、絶対パスの `socket`、
連携ノードの公開鍵指紋 `node` を設定します。読み取り専用の状態確認を送り、同じノードが応答することを検査します。
profileから省略した既知のBBS/Web/linkサービスは、read-only statusと専用アカウントの
worker確認で非稼働を確かめます。稼働サービスの漏れや、停止確認対象から外れた所有者を
検出した場合は、BBSを止める前に拒否します。FreeBSDの標準配布には現時点でlink専用rcが
含まれません。手動起動したlink daemonをこのCDで扱うには、別途承認した専用rc/PID・
専用アカウント管理を先に整える必要があります。未管理daemonを任意のpkillで停止しません。

バックアップ対象はdata/config/attachments/vault/spool/link/web/doors/binaries/old-packages
の10区分すべてを明記します。data/config/binaries/old-packagesは空にできません。
他の区分は `backup_features` で使用/未使用を明記し、未使用は空配列、使用中は実パスを列挙します。
Doorが1件でも登録されている場合は `backup_features.doors=true` が必須です。
導入前に実際に使用する `doors.conf` と各ラッパーの設定を確認し、全登録ゲームの作業領域・
保存先（BBSのdataディレクトリ外も含む）をdoorsのバックアップ一覧へ列挙してください。
ゲーム側の保存先は自動推測しません。この宣言をfalseにして登録済みゲームのデータや
必要なDoor起動・復帰probeを省略してはいけません。
Web/linkサービスを有効にして対応する保存先を空にする設定は拒否します。data配下にまとめて
保存している機能は同じdataパスを指定して構いません。外部保存先・Doorデータは個別に含めます。
停止後に専用サービスアカウントのworkerが残っていないことを確認し、ACL・拡張属性を含むarchiveを作成します。
別コピーへ復元して全file hash、SQLite integrity、指定の会員・記事・メール等のSELECT結果を照合し、
SQLiteの照合はDB/WALのさらに別コピーで行います。原本DBへSQLite接続せず、原本側にSHMを
作成することも避けます。コピー中の変化・未回復のrollback journalは更新を拒否する理由です。
さらに使い捨てコピー上のBBSを非root・loopbackで起動してlogin/article/mailを確認します。外部のゲームdaemon等が
まだデータを書いている場合は停止し、ゲーム側の整合バックアップ手順を先に設計します。
更新は、隔離した復元と、選択した保管先でのSHA-256照合が成功してから開始します。

- **同一ホスト保管**を使う場合は、root専用の `host.json` に `"backup_storage": "local"` を設定し、
  `backup_sink` を削除します。archiveは `state_directory`（例 `/var/lib/liner-notes-deploy`）の
  `<release ID>-<SHA>.tar` にモード0600で保持し、同じ名前の既存ファイルは上書きしません。
  更新前にarchiveをディスクへ同期し、読み直してSHA-256を照合します。監査には `backup_storage=local`
  と識別子・SHA-256を残します。同一ホストのディスク故障には備えられないため、別ホスト保管を導入する際は
  保存先と復元手順を見直してください。
- **別ホスト保管**では `"backup_storage": "off-host"`（従来の省略時既定）と `backup_sink` を設定します。
  別ホストの専用receiverへ転送し、保管後のSHA-256を確認します。SSH host keyとOS machine IDの
  SHA-256を固定し、同じ局を別ホストとして指定した場合は拒否します。

backup receiverはprivate directory `/var/lib/liner-notes-release-backups` を使い、
専用SSHアカウントには `deploy_backup_store.py` のみを実行可能にします。
ゲーム外部データ、秘密鍵、証明書を含むバックアップをActions Artifactに保管しないでください。

### バックアップの世代数とディスク容量

root専用の `host.json` に、必要に応じて次を指定します。値の単位はバイトです。

```json
"backup_retention": {
  "keep_generations": 2,
  "max_bytes": 5368709120,
  "reserve_bytes": 134217728
}
```

- `keep_generations` の既定は2世代です。成功した同一ホスト保管のバックアップを新しい順に残し、古い世代を整理します。新しい配備の確認が終わるまでは、直前の検証済みバックアップを残します。同一ホスト保管の新規アーカイブは `.tar.gz` に圧縮し、圧縮状態のSHA-256とファイル名を配備記録に保存します。以前の `.tar` と圧縮バックアップの両方を世代管理に含めます。容量の事前判定は圧縮率を仮定せずに行います。1世代運用でも更新中は旧・新両方の容量が必要です。
- `max_bytes` を指定すると、ローカルに置くCDバックアップの合計に上限を設定します。保全した失敗アーカイブも容量に含めます。上限に合わせて古い成功世代を整理できる場合は整理し、直前の復旧用バックアップと新規容量が入らなければ停止前に配備を拒否します。省略時は合計上限なしです。別ホスト保管を使う場合、受信側の保存期間と容量は受信側で管理します。
- `reserve_bytes` の既定は128 MiBです。パッケージ、アーカイブ、隔離復元コピーと検査用DBコピーの見込み量をファイルシステムごとに合算し、空きが不足していればサービスを停止しません。見積もりは余裕を含み、停止直後にも再確認します。
- 成功後に展開済みの復元確認コピーとパッケージ作業領域を削除します。成功が記録済みの旧世代の作業領域も、次回の前検査で整理します。別ホストへ検証済みのアーカイブは、配備成功後にローカルの作業用コピーを削除します。GitHubの転送領域は、結果を受信した後に対象パッケージだけを削除します。コマンドログは成功後に`archived/commands-*.jsonl.gz`へ圧縮し、内容を照合してから元ログを整理します。配備結果のJSONは保持します。
- 停止前の失敗は、その実行で作成したパッケージ作業領域を整理します。停止後の失敗は、バックアップ・復元コピー・作業パッケージと状態記録を保全します。SSHの結果が不明な場合は転送領域も保全します。`cleanup-pending` が出た場合は、稼働状態と作業領域を管理者が確認します。復旧手順と証跡の扱いは[バックアップと復元](backup-recovery.md)を参照してください。

Linux更新はローカルpackageだけのRPM/dpkgで行い、依存解決のための一括OS更新はしません。
Rockyは署名済みのRPMファイル名と照合し、パッケージ名・ディストリビューションのリリース接尾辞を含む版・
アーキテクチャを更新前後に確認します。
Debianはサービス停止前にAPTの試行結果を読み、承認済みDEB以外の追加・更新・削除や、
依存不足で完了しない計画を拒否します。必要な依存は管理者が別途導入します。
インストール時は既存conffileを保持します。FreeBSDはOrigin `comms/liner-notes` を確認した
単一packageのprivate repositoryから `pkg upgrade` を実行し、New/削除を含むplanを拒否します。
`pkg delete` → `pkg add` はこのCD機構では使用しません。Apache・SofChat・OS操作を
helperのサービス許可一覧に追加しないでください。更新前後で無関係packageが変わっていないことも確認します。

成功済みの同一計画を新しい承認で再実行すると、healthのみを確認し再インストールしません。
その再検査が失敗した場合は `health-recheck-failed` として今回の承認と時刻を保存し、旧成功結果を
再利用しません。サービス停止前の拒否は `preflight-failed`、停止開始後の中断・失敗は
`planned-restore-required` として保持し、いずれも後続局への更新を止めます。
DB互換性の推測による自動バイナリ切り戻しは行いません。private host state、
監査に記録された保管方式のbackupと旧packageを確認して[計画的な復元](backup-recovery.md)を実施し、
整合性を確認した後に新しいrun/承認で再開します。状態fileを消すだけの再実行は禁止です。
失敗状態が一つでも残る局は別releaseへの更新も拒否します。計画復元の完了を管理者が確認してから、
失敗stateを復元証跡と一緒にroot専用の履歴directoryへ移して保持し、新しい承認で再検査します。
監査出力はSHA、版、対象、承認run/attempt、更新前後、backup識別子・hash、結果・停止理由です。
release SHAとcontroller SHAは別々に記録します。制限付きOSコマンドの詳細stdout/stderrは
private state directoryのroot専用 `commands.log`（0600）へ記録します。このログは秘密を含む
可能性があるため、SSH応答やActions Artifactには含めません。コマンドの標準入力は記録しません。

**検証上の区別:** hostedの3局試験はfile/SQLite/subprocessの隔離fixtureです。
RPM/DEBの既存disposable更新CIでは実package操作も検証します。
FreeBSDのrootdir合成package試験は実pkg resolverを使用しますが、service/maintainer script試験ではありません。
同じCIに実Liner Notes packageのrevision更新と `LINER_NOTES_RC_CONF` による独立rc起動・
login/article/mail・論理backup/restore・旧package回復の試験も用意しています。
こちらも非rootのrootdir内でmaintainer scriptsを無効化して実行するため、アカウント作成・
所有権設定を含む完全なOS更新試験の代わりにはなりません。
適用controllerは `FREEBSD-SERVICE-UPGRADE.json` に同一SHAの完全なpackage/service更新・復元証跡がない限りapplyを拒否します。
専用の `FreeBSD isolated upgrade acceptance` は、隔離検証機上のroot所有テンプレートを
VNET jailへ複製し、maintainer script・会員/データ所有権、実rc起動、記事/メール、Web、link、
Door、バックアップからの復元と旧package回復を検査します。
旧版復旧では、ハッシュを照合した旧pkgだけをjail内のリポジトリに登録します。
pkgの予行で `liner-notes` 1件が所定の旧版に戻ることを確認してから適用し、
削除後の新規導入で候補版に固有のファイルが残っていないことも検査します。
宿主のサービスやpackageを更新しません。テンプレート・固定sudo entryの初期準備とネイティブ実行は別途必要です。

FreeBSD 15 amd64でv0.77から更新するときは、更新前の退避物を残し、復元先を分けてください。
承認待ち会員が承認前にログインできないこと、承認後に以前のIDを使えること、次の採番が続くことを確認します。
局独自のパスワード入力案内とメニューは、ファイルの保持に加えて端末での表示も確認します。
切り戻す場合は旧版のツールと更新前の退避物を使います。更新後の追加投稿や承認操作は元の退避物に含まれないため、更新後のデータも別に保全してください。
PRの復元試験は旧pkgの一部を取り出して実行します。実際のpkgの更新・再導入・切り戻しには上記の隔離試験が必要です。
本局の起点と既存証跡が異なる場合は、CI専用機のテンプレートを本局の版に合わせ、最新mainの
`FreeBSD isolated upgrade acceptance` に正式リリースタグを渡して再試験できます。
公開pkgのハッシュとタグのCI成果物が一致した場合のみ、現行mainと対象タグに紐付く証跡を採用します。
実jailの前にhosted CIで同じエントリポイントをPythonの`-I`付きで読み込みます。
このimport検査は依存モジュールの解決だけを確認し、実際のサービス更新試験の代わりにはしません。
同一バージョンの開発候補はrevisionだけを上げて更新経路を試験できますが、その証跡だけでは
本番applyを許可しません。実release packageのhash/版と試験結果を照合し、試験開始時の旧版を
短期署名承認へ含め、本番局の旧版が異なる場合も停止します。
本番局を手動更新した後は、隔離試験の開始版も、本番に導入済みの正式版に合わせて準備します。
FreeBSDの実Liner Notes package・サービスを含む完全な隔離更新、全保存領域のsite profile、
本番用root helper/鍵/backup先の設置が確認できるまでは、本番更新可能と扱いません。

## 0.74.1から0.75への更新

更新前に本体・WebUI・リンクを停止し、[バックアップと復元](backup-recovery.md)に従って設定・DB・添付・保管庫・鍵・Doorの保存先を保全してください。本体と導入済みコネクタを同じ0.75の配布セットに揃えます。

既存のSQLiteを起動時にschema 5へ自動変換することはありません。schema 5へ移す場合は停止中の別コピーで変換し、復元・ログイン・記事・メールを確認してから切り替えます。旧実行ファイルへ切り戻す場合は、対応する更新前DBと設定の整合も確認してください。

## 過去の手順：0.74から0.74.1への更新

HELPとマニュアルを訂正した修正版です。既存DBの変換、ボードやゲームの作り直しは不要です。本体の版表示は0.74.1になります。

未編集のHELPはパッケージ更新で新版へ置き換わります。編集済みのHELPは保持されるため、`help/ja/` と `help/en/` の `account.txt`、`content.txt`、`settings.txt`、`unread.txt` を新しい `.sample` と比較し、必要な訂正を手動で取り込んでください。サイト用ZIPの更新だけではBBS内HELPは変わりません。

更新前・更新直後・切り戻し後には、隔離した試験局で標準ファイルと局別の上書きファイルを照合し、実際に端末から表示を確認します。RTBBSでは `MENU` と `HELP ACCOUNT` の入会案内を局の受付方式・採番方式と比較します。ログイン時の局別プロンプト、ログイン後のメニューと会員IDも確認してください。既存の `--help-dir` の文面に固定のID例が残っている場合は、局の設定と合うように編集します。局独自のファイルは削除しないでください。

Linuxのソース導入でも、旧 `.sample` と同じ内容のHELPは更新します。編集済み、または比較用の旧sampleがない既存HELPは保持します。新しいマニュアルの入口はFreeBSDで `/usr/local/share/doc/liner-notes/index.html`、RPMで `/usr/share/doc/liner-notes/index.html` です。Gitから直接ソース導入する場合はHTML未生成なら `index.md` を使用します。

FreeBSDで `pkg add -f` のみを実行すると、古い既定HELPが残る場合があります。下記の削除・導入手順を使用します。パッケージのoriginが `comms/liner-notes` で一致すること、依存・ABIが合うことを先に確認し、誤ったoriginの候補を強制導入しないでください。

以下の停止・バックアップ・更新手順に従ってください。サービスや利用者データを自動的に初期化する処理はありません。

更新前に利用者へ停止を案内してください。ゲームの初期化や既存DBの形式変更は不要です。

先に [配布物の取得・SHA-256照合](install-freebsd.md#install-package)を済ませ、展開した配布物のルートを控えます。この段階で新規構築のmake install、保管庫init、REGISTERを繰り返す必要はありません。

現在の設定を確認します。

```sh
pkg info liner-notes
service liner_notes status
service liner_notes_web status
grep -nE '^liner_notes_(program|data_dir|board|members|database|database_mode|doors|run_user|bind|port)=' \
  /etc/rc.conf /usr/local/etc/liner-notes/liner_notes.conf
grep -nE '^liner_notes_web_(program|config|user)=' /etc/rc.conf
```

**既存DBのモードと保存先は保持します。** 新規構築用の `database_mode=structured` を既存DBへ追加して切り替える手順ではありません。現在のサービス実行ユーザーが標準と違う場合、以下の所有者指定も合わせます。

## 1. 現在の設定とバックアップ

rootの `/bin/sh` で実行します。バックアップ先は毎回新しく作成します。

```sh
/bin/sh
set -eu
LN_BACKUP=$(mktemp -d /root/liner-notes-backup-XXXXXXXX)
cp -p /etc/rc.conf "$LN_BACKUP/rc.conf"
pkg info liner-notes > "$LN_BACKUP/package-info.txt"
if service liner_notes_web onestatus >/dev/null 2>&1; then service liner_notes_web stop; fi
if service liner_notes onestatus >/dev/null 2>&1; then service liner_notes stop; fi
if service liner_notes onestatus >/dev/null 2>&1; then echo 'BBS is still running'; exit 1; fi
if service liner_notes_web onestatus >/dev/null 2>&1; then echo 'Web is still running'; exit 1; fi
tar -cpf "$LN_BACKUP/config.tar" -C / usr/local/etc/liner-notes
tar -cpf "$LN_BACKUP/data.tar" -C / var/db/liner-notes
tar -cpf "$LN_BACKUP/assets-logs.tar" -C / usr/local/share/liner-notes var/log/liner-notes
if [ -d /var/db/liner-notes-web ]; then
  tar -cpf "$LN_BACKUP/web-spool.tar" -C / var/db/liner-notes-web
fi
pkg create -o "$LN_BACKUP" liner-notes
printf 'Backup: %s\n' "$LN_BACKUP"
```

独自データパス、Webのspool、ゲームの設定・世界データは実際の場所も別途バックアップします。
レビュー版のruntime・Webプログラムを使っている場合はその実体も保存してください。
既存StarRoute/Clansの設定・世界を初期化しないでください。

標準配置のゲームがある場合の追加バックアップ例です。ゲームやその保守プロセスが停止してから実行します。実際の配置が別ならそちらを保存します。

```sh
if [ -d /var/db/starroute-traders ]; then
  tar -cpf "$LN_BACKUP/starroute-data.tar" -C / var/db/starroute-traders
fi
if [ -d /usr/local/etc/starroute-traders ]; then
  tar -cpf "$LN_BACKUP/starroute-config.tar" -C / usr/local/etc/starroute-traders
fi
if [ -d /usr/local/clans ]; then
  tar -cpf "$LN_BACKUP/clans.tar" -C / usr/local/clans
fi
ls -lh "$LN_BACKUP"
```

`pkg create`で保存されるのは登録済みパッケージです。レビュー版runtimeは含まれません。たとえば起動先が標準以外のruntimeなら、そのファイルも `cp -p` でバックアップ先へコピーします。旧プログラムと旧設定の組を残してから先へ進んでください。

## 2. portsで構築・配置

新しい配布物を空のディレクトリへ展開し、SHA256SUMSを確認します。
配布物のルートから実行してください。最初にpackageまで作成するため、
ビルド失敗時は旧パッケージをそのまま残せます。

接続し直した場合は `LN_BACKUP` を実際のバックアップ先で設定し直します。カレントディレクトリにも注意してください。

```sh
cd comms/liner-notes
make BATCH=yes OPTIONS_SET="WEBUI ZMODEM" DISTDIR="$(pwd)/../../distfiles" package
pkg delete liner-notes
make BATCH=yes OPTIONS_SET="WEBUI ZMODEM" DISTDIR="$(pwd)/../../distfiles" install
test -x /usr/local/sbin/liner-notes
test -x /usr/local/sbin/liner-notes-web
pkg info liner-notes
```

編集済みの設定・メニュー・HELP・Webテンプレート・メッセージは保持します。
既存のweb.tomlがroot専用ならWebアカウントに読み取りを許可してください。
Web設定の `[bbs] port` は実際の待受ポート（23等）に合わせます。
既存のWeb実行ユーザーが異なる場合、rc.confの指定とファイル権限もそのユーザーに揃えます。

```sh
chown root:liner_notes_web /usr/local/etc/liner-notes/web/web.toml
chmod 640 /usr/local/etc/liner-notes/web/web.toml
liner-notes-admin upgrade-check --assets /usr/local/etc/liner-notes --assets /usr/local/share/liner-notes
```

新sampleと独自HTMLの差を確認して統合します。既存DBモード、ポート23の権限設定、
doors.conf内のStarRoute行は維持します。レビュー版へのプログラム指定がある場合、
上記の配置確認が成功してから切り替えます。

```sh
sysrc liner_notes_program=/usr/local/sbin/liner-notes
sysrc liner_notes_web_program=/usr/local/sbin/liner-notes-web
```

## 3. 再開検査と起動

同梱pkgで更新する場合は、上のmakeによる構築・導入の代わりに、配布物のルートから `pkg delete liner-notes` → `pkg add packages/liner-notes-0.74.1.pkg` を実行します。必要な依存関係は [導入マニュアル](install-freebsd.md#install-package)を参照してください。古いpkgの削除前に、新pkgと依存ソフトが揃っていることを確認します。`pkg autoremove`や依存関係を無視する強制削除は行いません。

`upgrade-check`は差分の検出であり、自動統合しません。運用ファイルを直接編集した場合は、その内容を残しながら `.sample` の新しい要素を取り込みます。WebのHTMLに新しいフォームがなければ、本体だけ更新しても新機能の入口は出ません。

lrzszを交換した場合はサービス所有者で再開検査を実施します。記録が存在していても
再実行でき、成功時だけ更新されます。既存の検査記録を先に削除する必要はありません。

```sh
su -m liner_notes -c '/usr/local/bin/liner-notes-check-resume /usr/local/bin/lrz /usr/local/bin/lsz --receipt /var/db/liner-notes/lrz-resume.json'
service liner_notes start
service liner_notes status
service liner_notes_web start
service liner_notes_web status
sockstat -4l -P tcp -p 23,2222,8088
```

Webを使用しない構成はWeb関連の手順を省略します。ログイン、記事、添付・保管庫転送、
GAMEからStarRoute/Clans起動と一覧復帰を確認してください。
`Invalid liner_notes configuration` の場合は最初に `sysrc -n liner_notes_program` と
そのパスの `ls -l` を確認します。runtime未配置のままパスだけを変更しないでください。

## 4. 戻す場合

Web起動後の詳細確認・エラー表は [WebUI導入](web-server.md#webui-setup)を参照してください。

両サービスを停止し、保存した旧pkgを再導入します。レビュー版を使っていた場合は
保存した旧プログラムとrc.confの起動先を戻します。編集した設定はバックアップと比較して戻します。
DBモードの自動変更はありませんが、旧版へ戻すときはその版が読める形式か確認してください。
データを復元する場合は更新後のデータも別に保存し、新しい投稿やゲーム進行を失わないようにします。
0.69以前へ戻す場合は特に会員設定・DB形式の互換性に注意が必要です。

旧pkgを使って戻す操作例です。`LN_OLD_PKG`は `ls "$LN_BACKUP"` で確認した実ファイルへ変更してください。`set -e`の有効な上記のshで実行し、旧ファイルが存在することを確認してから新pkgを除去します。

```sh
if service liner_notes_web onestatus >/dev/null 2>&1; then service liner_notes_web stop; fi
if service liner_notes onestatus >/dev/null 2>&1; then service liner_notes stop; fi
LN_OLD_PKG="$LN_BACKUP/実際に保存した旧版.pkg"
test -f "$LN_OLD_PKG"
pkg delete liner-notes
pkg add "$LN_OLD_PKG"
```

保存したrc.conf全体を無条件に上書きすると他サービスの変更も戻ります。バックアップと比較し、Liner notesの起動先・設定値を戻してください。レビュー版へ戻す場合は保存した実行ファイルが以前のパスにあることも確認します。単なる起動先の修正で直る問題に、データの復元は不要です。

Linuxの更新は[Linux導入](install-linux.md)のRPM更新、または停止・バックアップ後の `install-linux` を使用します。本体・Web・リンクを同じ版にそろえてください。共有ボードはprotocol 2対応ノード同士で運用し、更新中は交換を止めます。

隔離jailの参照権限は準備処理が設定します。ホスト側の検証領域はroot専用のまま、
新規jailのルートと試験用Door設定だけを専用サービスUIDから参照可能にします。
本番設定やゲームデータの権限を変更する手順ではありません。
pkgの導入・更新・旧package復旧の子プロセスはumask 022で公開実行ディレクトリを作り、
親プロセスの試験データ・秘密領域は077のまま維持します。旧テンプレートで
`/usr/local/sbin`が0700だった場合は、新規jailコピー内のそのディレクトリだけを
root所有・非symlink等の検査後に0755へ補正し、受入証跡へ記録します。
保存済みテンプレート、ホスト、設定・データ・鍵の権限を広げる処理ではありません。
本番更新adapterも同じ条件でpkg/RPM/DEBの導入子だけに022を指定します。
既存設定のchmodや親プロセスのumask変更は行わず、バックアップ・鍵・その他の子処理は
077を継承します。これは配備機構の動作説明であり、本番更新の承認を代替しません。

FreeBSDの非root package試験では、宿主のpackage DBをSQLiteで直接開かず、
DB/WALの安定した私有コピーから依存情報を複製します。原本の回復処理や権限変更は
行いません。変更中のDBや未回復のrollback journalを検出した場合は試験を停止します。

この非root試験の私有rootには、packageが要求する実ライブラリとその依存先も
読み取りコピーで用意します。共有ライブラリ検査は無効化せず、ELF情報とハッシュを
照合します。宿主への依存package追加・更新は行いません。
maintainer scriptsを無効にした非root試験では、HELP・メニュー等の配布テキストsampleを私有領域に初期配置し、編集済みの内容は保持します。実際のpackageによるsample配置・会員アカウントの作成は、別のjail受入試験の対象です。

非rootの更新試験で起動・読戻し・停止が失敗した場合、私有試験ログの末尾16KiBを診断Artifactへ保存します。起動途中の失敗でも停止を試み、停止を確認できない試験領域は削除せず調査用に保持します。これらの診断は本番データを使用しません。

更新試験ではメール専用画面から主メニューへ戻れることまで確認します。構造化DBの復元に使う変換プログラムは、ソースディレクトリではなく導入済みの`liner-notes-dbconvert`を`--tools-dir`で指定します。

## 0.75系から0.76への更新

0.76の配布セットが公開された後、[更新前のバックアップと復元](backup-recovery.md)に従って現行環境を保全し、BBS本体と導入済みのWeb・リンクを同じ版に揃えます。端末UIの登録枠とフラット表示の変更に伴う記事や会員のデータ変換は不要です。更新後は会員のログイン、既存記事の返信関係、許可された端末UIの選択、利用中の転送やDoorを確認します。


## 0.76から0.76.1への更新

[更新前のバックアップと復元](backup-recovery.md)に従って既存データと設定を保全し、
導入済みの本体・WebUI・BBS間リンクを同じ版に揃えます。
FreeBSDでリンクを利用する場合は、[リンクの運用](link-operations.md)に従って
既存の状態ディレクトリの所有者と権限、設定済みのリンクの稼働状態を確認してください。
Door隔離のサービスは明示的に設定してから起動します。

## 0.76.1から0.76.2への更新

[更新前のバックアップと復元](backup-recovery.md)に従って既存データと設定を保全し、同じ版の本体・Web・リンクを使用します。端末メニューの表示変更に伴う記事・会員データの変換は不要です。利用中の端末UIでログイン、主なメニューの操作、UI選択を確認します。独自のRTBBSメニューを使う局では、ローカルメニューと配布見本を比較してください。

Debian 13でAppArmorを使う場合は、[任意のAppArmor DEB](install-linux.md#任意のapparmor-deb)の手順に従い、本体と同じ版を使用します。更新後に実行中プロセスのプロファイルと動作を確認します。
