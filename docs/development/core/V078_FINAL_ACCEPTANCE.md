# v0.78 公開版の受入再照合

2026-12-15 の再照合開始時点（#309 統合前）に [v0.78](https://github.com/matsuotakeshi/liner-notes/releases/tag/v0.78)
と main の先頭がともに `a2a5cd0907d5abcb6910ca8ce4848d11a75727c6` であることを確認した。
[台帳](BACKLOG_V078.md) の試験待ち5件を、このコミットを基準に再判定した。
公開版の証跡に加え、再接続の試験を追加した [#309](https://github.com/matsuotakeshi/liner-notes/pull/309) の
統合後の [main](https://github.com/matsuotakeshi/liner-notes/commit/a6d6936e6c31eafe73c9e6cb3f033e1574f8004b) も検証した。
**必須の試験待ちは0件。全86件の内訳は解消済み49件、対応不要6件、延期31件。**
入会試験の対象は `a6d6936e6c31eafe73c9e6cb3f033e1574f8004b`。受入記録の統合後に検証した
[v0.79 の比較基準](../quality/V079_BASELINE.md) と区別する。
この記録で公開タグ・配布物を変更しない。

## 照合方法

[照合記録](V078_FINAL_EVIDENCE.json) に対象配布物の SHA-256、Actions の実行番号、成果物IDと外側のZIPの SHA-256 を記録した。
公開時に取得した41ファイルを再計算し、公開鍵の DER SubjectPublicKeyInfo の SHA-256 が
`9d9900740b7726d742269b319bc52b21ff917c3a9fcec3436cffd23ac8206c9e`
と一致すること、Ed25519 署名、署名対象39点の全ハッシュを確認した。
[全構成の検証記録](https://github.com/matsuotakeshi/liner-notes/actions/runs/49266019200/artifacts/16739743149)
の `RELEASE-SET.json` と公開版の内容も一致した。配布物を再ビルドして置き換えていない。

個別検証を再確認するときは、記録の `actions` にある実行番号と成果物IDでZIPを特定し、ハッシュと対象SHAを照合する。
下記のファイルと試験条件を確認する。ログの失効時は記録のある範囲と再試験の必要な範囲を区別する。

## 008　局別メニューと入力案内　解消

- [Solaris 11.4 amd64 のログ](https://github.com/matsuotakeshi/liner-notes/actions/runs/49238116770/artifacts/16727718597)
  の `results.json`、`solaris.log` と公開 `SOLARIS-PACKAGE.json` を照合した。
  [IPS試験](../../../ci/solaris_package.py) は隔離イメージで導入、削除、再導入、再削除を行う。
  各段階で局別の主画面、パスワード入力案内、設定をバイト比較し、標準ファイルの有無と導入時の日英検査も確認する。
  ログ145・210行で局別プロンプトとメニュー、入会、再起動、承認待ち通知の実Telnet試験が成功。147・212行で削除した。
  標準表示は配布候補7種で各1,963ファイルを照合済みで、対象パッケージのハッシュも公開版と一致した。
- 32bit は公開の `liner-notes-v0.78-x86-conditions.zip` にある各 `X86-ACCEPTANCE.json` の
  ソースとパッケージを再照合した。[生成](https://github.com/matsuotakeshi/liner-notes/actions/runs/49235816916)
  と[サービス検証](https://github.com/matsuotakeshi/liner-notes/actions/runs/49251852501)では3環境で再導入・削除・復旧が成功。
  FreeBSD 14.5-p5 i386 のリンクは検証済みPorts構成、Debian 12 i386 は標準サービスに限る。
  openSUSE Tumbleweed 20261203 i586 は新規導入の範囲で、旧版更新は015で別管理。
  これらを Solaris と同じ局別画面試験としては数えない。

## 016　AppArmor　解消

[配布対象](../../manual/install-linux.md) は Debian 13 amd64。
Debian 12 の標準 parser 3.0.8 は `attach_disconnected.path` を受理せず、Ubuntu は構文確認まで。
両OSのソース試験や Debian 12 i386 パッケージの存在だけでは任意ポリシーの実動作を保証できない。

[Debian 13 の enforce.json](https://github.com/matsuotakeshi/liner-notes/actions/runs/49237707316/artifacts/16727742525)
は kernel 6.12.118+deb13-amd64、parser 4.1.0。8役割の検査用プロセスでファイル境界を確認した。

追加の[実サービス試験](../APPARMOR.md)では公開 DEB の実行ファイルと同じソース版の
`ci/apparmor_services.py` を使った。[追加証跡](V078_SERVICE_EVIDENCE.json) の
`tests.016` に本体、Web、リンク、管理、転送、Door、Broker、Launcher の実プロセスで検査した
Enforce と NoNewPrivs=1 を記録した。転送と Door は複合ラベルも確認。
SSH、Web 書き込み、ZMODEM 往復・中断再開、リンク、試験用 Door、バックアップ復元の7系統に合格した。

別の拒否試験では、通常のファイル権限で読める合成データを本体から読み出せないことを確認した。
カーネルの DENIED 1件で PID 1555、プロファイル、対象ファイル、読取マスクが一致し、本体は終了コード2で停止した。
8役割の境界検査と本体の実サービスでの拒否は別の証跡。終了後のプロファイル一覧は試験前と一致した。

## 038　旧版更新と復旧　解消

基点は v0.77 `2cff97172faaf45931c9a89f301352737923158c`。
[FreeBSD 15](https://github.com/matsuotakeshi/liner-notes/actions/runs/49192446204/artifacts/16709802054) の
`FREEBSD-SERVICE-UPGRADE.json` と
[Debian 13](https://github.com/matsuotakeshi/liner-notes/actions/runs/49192090844/artifacts/16708502657)、
[Rocky 10](https://github.com/matsuotakeshi/liner-notes/actions/runs/49192090791/artifacts/16708353254) の
`report.json` で、公開版と一致する pkg 1点、DEB 4点、RPM 3点を確認した。
各環境で journal、SQLite、構造化保存ごとに `registration` の seed、upgrade、rollback の全項目を照合した。
旧版バックアップからの復元、復旧後の次番号と再ログイン、旧版・更新版の原本不変が成功した。

FreeBSD は隔離jailの実サービス。両 Linux は `systemd: false` のコンテナでの成功。
Rocky の公開 `SELINUX-ACCEPTANCE.json` にあるポリシーRPMの Enforcing 試験も別実行。

追加試験では Debian 13 amd64 の AppArmor Enforce と Rocky 10.2 x86_64 の SELinux Enforcing の下で、
公開 DEB・RPM の実行ファイルを一時 systemd サービスとして起動した。ホストの既設パッケージは更新していない。
[追加証跡](V078_SERVICE_EVIDENCE.json) の `tests.debian13.038` と `tests.rocky.038` に版ごとの実行ファイルのハッシュ、
`receipts` に各OSで30回ずつの起動時に照合した PID、強制ラベル、NoNewPrivs を記録した。

両OSで3保存方式すべてについて、旧版で記事・返信・メールと未承認会員を用意した。
承認前の拒否、停止、バックアップ、新版への復元、承認、採番、再起動と再ログインを確認した。
別領域に旧版で復元し、未承認状態と再ログインを再検査。両経路で次のIDは `ln00003` となり、
旧版・新版の原本とバックアップの前後ハッシュ、試験前後のサービス・ポリシー状態は一致した。

## 049　掲載画面　解消

- [公開版の端末出力](https://github.com/matsuotakeshi/liner-notes/actions/runs/49192090909/artifacts/16708951873)
  の台帳120件のハッシュを照合。[前回](https://github.com/matsuotakeshi/liner-notes/actions/runs/49055993123)
  と112件が同一、8件は日時のみ異なった。掲載画像は[出典台帳](../../manual/assets/ui-capture-provenance.json)で端末44枚とWeb 8枚を検査した。
  すべてを公開版で撮影したという意味ではない。
- WWIV 4枚、絵理香K版6枚の旧画像は掲載コミットと一致したが、撮影時の実行SHAは不明。
  旧画像の来歴は `superseded_captures` に保存した。WWIV のPDSに転送・再開の案内が加わり、絵理香K版の段組みも変わったため、
  同じZIP内の80桁の日英の実出力10件から、先頭の入力エコーまたは空行を除いた最初の24行以内を等幅で再撮影した。
  入力のハッシュは `049.terminal_text_sources`、新画像は出典台帳の `source_commit` と `images` で追跡できる。
- [Web再撮影](https://github.com/matsuotakeshi/liner-notes/actions/runs/49430196699/artifacts/16828332481)
  も8件のハッシュを照合。掲載画像と5枚が同一。ホーム日英は日付の数字、英語記事は左上の局名表示領域内だけに画素差があり、
  操作、ボタン、英語の歓迎通知は一致した。掲載版の撮影元は保持した。

## 086　自動採番と再接続　解消

[公開版の実サービス補足試験](V078_SERVICE_EVIDENCE.json) では Debian 13 の AppArmor Enforce 下で
10 UI × 日英の各組み合わせについて即時・申請の発行ID通知、承認前拒否、承認、再起動後の再ログインを確認した。
入会画面は日英、再ログイン時は英語を使用した。計80回の起動記録は `receipts.debian13-086` を参照。
この結果は [#309](https://github.com/matsuotakeshi/liner-notes/pull/309) 統合後の Native CI と区別する。

[Native CI](https://github.com/matsuotakeshi/liner-notes/actions/runs/49251728600) の成功した9環境のログで
`PASS ten UIs: no requested ID, open and pending receipts` を日英とも確認した。
この記録の範囲は10 UIの発行ID通知40通り。038の3環境×3保存方式で承認前拒否、承認後のMMM・MASH、
復旧後の次IDと再ログインも確認した。合成データでの故障注入と実媒体障害は区別する。

追加試験では、公開版ソースの実行ファイルをネットワークのない Alpine Linux 3.22.6 x86_64 の
一時VMでビルドし、非特権ユーザーで実行した。公開版から差し替えたのは
[入会試験](../../../tests/test_automatic_registration.py) だけ。
`python3 -B tests/test_automatic_registration.py ./runtime --profiles-only` で再現できる。

1. 言語ごとに空の会員領域を用意し、各 UI の即時登録と承認制を順番に試す。希望IDを渡さず日英で合計40件の通知を検査する。
2. その時点で未承認の20会員について、同じ会員領域を再度開く。RAWで本人のログイン拒否を確認後、試験用管理者が承認する。
3. プロセスを起動し直し、登録を閉じた状態で申請したUIへ発行IDでTelnet接続する。
   接続時は共通の英語プロンプトを指定し、各UIの認証後画面を確認する。RTBBSは未認証時も同じプロンプトのため、通知のIDも確認する。

40件の受付と20件の拒否・承認・再接続が成功した。実行記録の抜粋は照合記録の `supplemental_registration` に収録した。
公開時の9環境ではこの追加手順を実行していない。

### #309 統合後の再検証

同じ main SHA で [通常CI](https://github.com/matsuotakeshi/liner-notes/actions/runs/49462266411) と
[全構成CI](https://github.com/matsuotakeshi/liner-notes/actions/runs/49534009447) の最終ゲートが成功した。
通常CIは第4試行で成功。FreeBSD 15 の実行枠取得待ち、FreeBSD 14 i386 のプロセス終了待ち、両環境の
応答待ちで先行試行が失敗した。検証機のストレージ移設後は、試験条件・SHAを変えずに個別再実行と全構成の両方で成功した。
タイムアウトの原因は断定していない。

| 対象 | 通常CI | 全構成CI |
|---|---|---|
| FreeBSD 15、Rocky 10、Debian 13、Solaris 11.4 | 合格 | 合格 |
| FreeBSD 14 i386、Debian 12 i386、openSUSE i586 | 合格 | 合格 |
| Debian 12 amd64、Ubuntu | 対象外 | 合格 |
| その他8環境 | 対象外 | コンパイラ・ABIの検査のみ |

[再接続の照合記録](V078_REGISTRATION_EVIDENCE.json) で、各OSの成果物ID、ZIPとログのSHA-256、
成功行の番号を追跡できる。対象の `native-ci-os-<target>` を取得し、`results.json` の
SHA、対象OS、試験種別、成功、リース返却を確認する。`<target>.log` で通知の成功行と
`PASS ten UIs: pending login denied, approved, restarted, reconnected` のそれぞれに
`en` と `ja` があることを確認した。全構成の集約結果は `ci/native_receipts.py` の
`verify_release` で照合した。手動実行であり、採番や配布物の公開は含まない。

9環境それぞれで、全10 UI × 入会時の2言語 × 即時登録・承認制の通知40件と、
承認制20件の拒否・承認・再起動後の再ログインを確認した。通常CIとの重複は数えない。
旧版復元後の次番号の検査は038の3環境・3保存方式に限る。

## 延期31件の再確認

[各行の再開条件](BACKLOG_V078.csv) と公開範囲を突き合わせた。延期から戻す項目はなく、試験待ちから延期への移動もない。

| ID末尾 | 継続理由 |
|---|---|
| 010、015、055 | 実際の増分再利用、旧版導入済みのopenSUSE環境、物理モデムをそれぞれ別管理 |
| 020、042、043 | Solaris の認証付きDoor・共通UID隔離の正式対応と FreeBSD i386 の時刻ABIに関する制約 |
| 026 | 外部FidoNet連携は局間リンクの公開範囲外 |
| 047、057 | 実ゲーム・運用確認の別枠。今回の試験で本番に接続しない |
| 063～066、068～071 | 原版資料・旧クライアントとの照合や追加の固有操作が必要 |
| 072～080、081～085 | WWIVと絵理香K版の初期範囲外の追加機能、原典未確定の操作 |
