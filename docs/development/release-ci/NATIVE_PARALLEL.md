# ネイティブCIのオンデマンド実行

現行運用方針は [CI_CD.md](../../../CI_CD.md)。利用者向け機能や本番配備の変更ではありません。

## 構成

`Multi-OS Native CI` のマトリクス上限は4ジョブです。Linux側のVMリースとWindows側の起動も上限4台です。本体検証ジョブは `CI_VM_SCOPES=1` で `ci/native_ci.py` を実行します。C11検査は既存の `ci-vm-check` を通じてVMを確保します。CI親機の共有ブローカーがゲストの起動、SSH確認、試験後の正常停止、VM単位の排他を管理します。

| 対象 | 接続先 | 既存鍵 |
| --- | --- | --- |
| FreeBSD | takeshi@10.0.0.50 | /home/ci/.ssh/id_ed25519_freebsd_ci |
| Rocky Linux | ci-test@10.0.0.51 | /home/ci/.ssh/id_ed25519_rocky_ci |
| Debian | ci-test@10.0.0.59 | /home/ci/.ssh/id_ed25519_debian_ci |

DebianのSSHホスト鍵は親機の `ci` ユーザーの `known_hosts`、専用公開鍵はDebianの `ci-test` に登録します。Solarisと3つの32ビット環境も通常マージ後に検証します。Solarisの独立実行はmainから手動で起動します。pkg/RPM/DEB生成はOS別の独立ワークフローです。対象環境と試験内容は [検査範囲](../../../CI_CD.md#検査範囲) に記載します。

## 信頼境界と衝突防止

- self-hostedジョブの入口は本リポジトリのmainに限定します。実行処理もref、イベント、リポジトリ、チェックアウトSHAを照合してからSSHへ進みます。PRの試験はGitHub-hosted環境で実行します。
- 本体検証ではコミットを `git archive` で固定し、リモートでSHA-256を照合します。展開時に絶対パス・上位参照・リンク・特殊ファイルを拒否し、新規ディレクトリへ展開します。
- 作業先は各CIアカウントの `~/ci/native-OS-ランダム値/source`。既存の `~/ci/liner-notes` を削除・上書きしません。
- Solarisだけは検出済みのPython 3.9以降の `tempfile.mkdtemp` を使用します。OSの `mktemp` が生成するピリオド入り接尾辞を避け、既存の転送先・SMFパス検査を維持します。ディレクトリは排他的に作成し、権限0700、umask077とします。他OSは従来のmktempを使います。原因と検証範囲は[調査記録](../solaris/TEMP_DIRECTORY.md)を参照してください。
- 単体OSの手動ワークフローも既存のVMブローカーを通じてVMを取得します。Solarisの単体試験・IPS生成は専用のActions concurrency groupを使います。マトリクスや他の手動ジョブとの同一VMの競合は、共有ブローカーとゲスト側の排他で防ぎます。
- `StrictHostKeyChecking=yes`、既存の専用鍵・アカウントを維持し、パスワード認証へフォールバックしません。

## 試験・失敗時の動作

FreeBSDは `make -j2` と `make check`。Linuxは従来どおり `CC=clang PYTHON=python3 SQLITE_CFLAGS= SQLITE_LIBS=-lsqlite3` を指定してビルドと `check` を実行します。`LINER_TEST_START_TIMEOUT=180` も維持します。

1OSの失敗で他OSの結果収集を打ち切りません。最終的に対象OSすべての成功と同一SHAの結果通知を確認し、失敗・欠落・中止・不一致を成功扱いしません。最終ゲート名 `All required native suites passed` とワークフロー名 `Multi-OS Native CI` は維持し、リリース前検査から引き続き参照できます。

Runnerは5秒ごとに生存通知を送ります。リモートはEOF、45秒の通知途絶、シグナル、OS・試験ごとの上限でビルドのプロセスグループを停止します。Runner中止時も入力を閉じて終了を待ちます。回線断で終了通知が届かない場合は、リモートの生存監視が停止を行います。これはCIの子プロセス管理であり、本番サービスや別セッションの管理ではありません。

## ログと所要時間の確認

ActionsログにOS別の開始・完了を表示し、Job summaryへ結果と所要時間をまとめます。`native-ci-os-*` Artifact（個別ワークフローは `native-ci-OS-results`）には次を30日間保存します。`native-ci-results` は配備判定用の3環境の集約証跡です。

- `freebsd.log` / `rocky.log` / `debian.log`: OS別のビルド・回帰試験出力。
- `results.json`: source SHA、archive SHA-256、OS別結果、エラー、リモート作業先、開始/終了日時、合計所要時間。

`tests_started_at` と `tests_finished_at` はすべてRunner時計で記録します。対象ジョブの開始時刻の最大値が終了時刻の最小値より早ければ、実機試験が同時進行したことを確認できます。試験時間は環境負荷で変わります。

障害調査用にリモートの専用ディレクトリは残します。Artifactと必要な証跡を確保した後、運用者が対象runの作業先を確認して整理してください。他プロジェクトを含む競合時は最大20分待機し、待機中も接続断・中止・heartbeat途絶を監視します。待機時間を既存の全体タイムアウトへ含めます。期限超過は別試験が稼働中である可能性を示します。ロックファイルの削除や他の試験の強制終了で回避せず、実行履歴を確認します。

## 検証

`Native CI Source Checks` はGitHub-hosted Runnerで `tests/test_native_ci.py` を実行します。並列開始、1台失敗時の継続、結果の欠落/重複/SHA不一致、転送アーカイブの検証、main限定、プロセス終了、接続断、通知途絶、タイムアウトをLANアクセスなしで確認します。

main統合後は、7環境すべての同一コミットの結果と、CI親機側の同時起動上限を確認します。
## 負荷時の認証・終了待機

ネイティブworkerは試験用環境変数 `LINER_TEST_AUTH_TIMEOUT=30` と
`LINER_TEST_STOP_TIMEOUT=30` を渡します。認証応答待ちは通常の10秒から30秒、
共通Serverハーネスの終了待ちは通常の5秒から30秒になります。これらはテスト
専用で、製品の認証・無入力・転送タイムアウトは変更しません。起動待機180秒、
suite全体の期限、heartbeat、ホスト排他、main限定条件も従来どおりです。

この2値は有限の正数かつ120秒以下に限定します。期限超過は引き続き失敗し、
終了時のプロセス状態・RSS・終了コード・stderrの診断を保持します。
認証ヘルパーが設定したsocket待機時間は従来どおり後続操作にも残りますが、
各テストの明示的なsettimeoutは優先されます。性能上限・RSS上限・機能の期待値は
変更しません。明示的な短時間制約を検証するテストの期限も変更しません。

変更の契機はmain `1a22f945eac705329641a70faa4b09254a4669d7` の
[native run 43921168697](https://github.com/matsuotakeshi/liner-notes/actions/runs/43921168697)
で、Rockyのtest_visibilityが会員登録応答待ちと終了待ちを超過し、終了時に
`Dl`状態が記録されたことです。Artifact IDは14256880604です。I/O停滞は仮説であり、
この待機猶予だけで根本原因の解消やLN-30の完了とは扱いません。

ローカルの診断テスト14件、native制御テスト11件は成功。Windowsでは既存の
POSIX専用5件は対象外であり、既存hosted CIで実行します。main統合前に自宅VMへ
未審査コードを渡しません。今回のCI設定変更は公開BBS機能の説明には影響しません。

## OS別候補の再取得

FreeBSD 15、Rocky Linux 10、Debian 13の候補取得はそれぞれ独立したJobで実行します。失敗時は該当する取得Jobを再実行でき、同じRelease Set実行内で他OSの取得済み候補を利用できます。最終検証は各候補のソースSHA、元のCI実行IDと試行番号を確認してから、従来のマニフェスト・パッケージ照合を実施します。候補の元のCIが再実行された場合は、そのOSの候補を取り直します。

## 採番リリースの検証

`docs/manual/manifest.json` の版が変わるmainマージでは `release` を自動選択します。mainから同じプロファイルを手動選択することもできます。全17環境のうち9環境は本体試験、8環境はC11のコンパイルと実行です。OpenBSD 8 i386でのSQLiteを使った本体ビルドの実機検証は [PR #300](https://github.com/matsuotakeshi/liner-notes/pull/300) に記録しています。

採番マージの `Release Set Verification` は、候補パッケージと同一SHAのリリースプロファイルの証跡を要求します。各OSの試験範囲と結果を `RELEASE-FLEET.json` に保存します。非採番時のパッケージ再利用と元SHAの記録は [非採番時の増分検証](../../../CI_CD.md#非採番時の増分検証) を参照してください。

## CI親機のAPT自動更新

`apt-daily-upgrade.timer` は既存の周期で動きます。`apt-daily-upgrade.service` の実行前に、Runner.Worker、VMリース、ブローカー接続、Windows側の稼働CI VMを確認します。稼働中か状態を確認できない場合は更新を見送り、次の定期実行を待ちます。空いている場合は、親機で稼働するActionsランナーとVMブローカーを一時停止して再確認します。更新中の新規試験はこの一時停止により待機します。

`needrestart` によるランナー・ブローカー・更新サービス自身の自動再起動を抑止します。パッケージが変わった場合は、更新終了後にブローカーを再起動し、受付ソケットの復帰を確認してからランナーを再起動します。更新の中止や失敗時も終了処理で一時停止を解除します。手動で親機のパッケージを更新する場合も、既存のジョブ、VM、リースが空いている時間に行います。

設定元は [ci/host-maintenance](../../../ci/host-maintenance) です。配置ファイルは次のとおりです。

| ファイル | 親機側の配置 |
| --- | --- |
| `apt_ci_guard.py` | `/usr/local/lib/ci-vm-platform/apt_ci_guard.py` |
| `apt-daily-upgrade.conf` | `/etc/systemd/system/apt-daily-upgrade.service.d/90-ci-maintenance.conf` |
| `needrestart-ci.conf` | `/etc/needrestart/conf.d/90-ci-maintenance.conf` |

更新との重複や一時停止の状態は `journalctl -u apt-daily-upgrade.service` と各ユニットの `FreezerState` で確認します。APTが停止していることを確認した上で、終了処理をやり直す場合は `sudo python3 /usr/local/lib/ci-vm-platform/apt_ci_guard.py leave` を実行します。設定を戻すときは、配置前のバックアップに戻してから `systemctl daemon-reload` を実行します。
