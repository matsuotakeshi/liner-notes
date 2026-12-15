# v0.78 公開版の受入再照合

2026-12-15 に [v0.78](https://github.com/matsuotakeshi/liner-notes/releases/tag/v0.78)
と main の先頭がともに `a2a5cd0907d5abcb6910ca8ce4848d11a75727c6` であることを確認した。
[台帳](BACKLOG_V078.md) の試験待ち5件を、このコミットを基準に再判定した。
**016・038・086 が未完了のため、v0.79 の規約導入と比較基準の確定を保留する。**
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

## 016　AppArmor　試験待ち

[配布対象](../../manual/install-linux.md) は Debian 13 amd64。
Debian 12 の標準 parser 3.0.8 は `attach_disconnected.path` を受理せず、Ubuntu は構文確認まで。
両OSのソース試験や Debian 12 i386 パッケージの存在だけでは任意ポリシーの実動作を保証できない。

[Debian 13 の enforce.json](https://github.com/matsuotakeshi/liner-notes/actions/runs/49237707316/artifacts/16727742525)
は kernel 6.12.118+deb13-amd64、parser 4.1.0。8役割の検査用プロセスでファイル境界を確認した。
[実サービス試験](../APPARMOR.md) は別工程。レビュー済み main の隔離環境で
`ci/apparmor_services.py` を使い、実PIDごとのラベル、Enforce、許可操作、拒否操作と監査記録の対応を確認する。
転送とDoorの複合ラベル、試験終了後の後始末も記録する。

## 038　旧版更新と復旧　試験待ち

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
残るのは各 Linux の隔離環境で、実サービスを強制ポリシー下で起動し、同じ一連の手順を通すこと。
旧版で未承認会員を用意し、停止・バックアップ、更新・承認と採番、再起動、旧版への別領域復元と再採番・再ログインを行う。
各段階の PID・ポリシー・起動状態、設定と原本の前後ハッシュ、合成データの検査結果を保存する。本番の更新実績は代用しない。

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

## 086　自動採番と再接続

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
公開時の9環境ではこの追加手順を実行していない。**各OSの再接続試験は試験待ち**。
統合後にレビュー済み main で `make test-registration-profiles` を含む通常の Native CI を実施し、
上記ログに加えて `PASS ten UIs: pending login denied, approved, restarted, reconnected` の en・ja 両行を環境別に確認する。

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
