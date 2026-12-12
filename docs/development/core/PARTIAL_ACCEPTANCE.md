# 部分実装項目と受入範囲

2026-12-11 の調査台帳で PARTIAL とした12件を対象に、開発版で変更した点と、判定に必要な証跡を整理する。元の調査結果は保存する。CIの緑色の表示だけで別のOS、別の版、別のゲームの動作を保証しない。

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

- **038 / 040**　`ci/deploy_release.py` の `ci_runs.rehearsals` で対象局別に版、パッケージのSHA-256、試験実行番号を照合する。FreeBSD 15では旧版の版番号と隔離更新・復元の成功を要求する。リンクは同じ候補を使う隔離2局でプロトコル2、双方向の記事伝播、返信、取り下げ、再起動を確認し、サービス試験の証跡が揃った場合だけ記録する。詳細のない過去の結果からは推定しない。Debian 13とRocky 10のパッケージ改訂試験だけでは旧版復元は未確認。各局の実際の開始版・配布物と一致する復元、実局の稼働確認は別途必要。`tests/test_freebsd_cd.py` は証跡の判定を検査する。
- **044**　`ci/native_receipts.py` の `compiler-smoke` はコンパイラ・ABIの確認。OpenBSD i386を正式配布対象に含めない。`core` と `x86-core` でもパッケージ試験は別。対象に追加する場合は、同一SHAでABI・依存関係、クリーン導入、起動停止、機能、旧版更新、再導入、削除後の設定・鍵・データ保持、旧版復元、Release Set照合まで実機証跡が必要。
- **053**　2ae8950 と `tests/test_deployment.py` で同一計画の再送と部分失敗後の再試行を分ける。完了済みの対象への重複適用と、未完了の対象の処理漏れを確認する。試験では実局に接続しない。

## 旧版からの復元と混在版の連結（038 / 040 / 086）

`Shared board visibility` のビルド対象時に、v0.77のコミット `2cff97172faaf45931c9a89f301352737923158c` と検証対象を別々にコンパイルする。開発版と旧版で表示版が同じ場合にも、`previous-release-rehearsal` の `previous-release.json` に双方のソースSHA、本体・DB変換ツール・リンクサービス・接続モジュールのSHA-256、実行番号と試行番号を残す。PRでの検証対象はチェックアウトしたマージ候補。記録の `scope` は `source-rehearsal` とし、CDの適用許可には使わない。

- `tests/test_previous_release.py` は旧版で会員、UI設定、親記事、返信、私信を作成する。ファイル、SQLite、構造化SQLiteの各方式で旧版バックアップを開発版へ復元し、ログイン、追記、次の自動ID、再バックアップと再復元を確認する。同じ旧版バックアップを旧版で別途復元し、更新後の追記が混入していないこと、元ファイルとバックアップのハッシュが変わらないことを確かめる。
- v0.77の `db-backup` は読み取り専用でもSQLiteの補助ファイルを生成し得る。旧版ツールには停止時の全ファイルを照合した複製を渡す。既存ファイルの変化、新規の空でないWAL、想定外の追加を失敗とする。開発版は複製の準備をツール側で行い、出力前後の元ディレクトリの全ファイルとハッシュの一致を要求する。`tests/test_backup_snapshot.py` では未チェックポイントの確定済みWAL、補助ファイルのリンク拒否、書き込み失敗時の後始末も検査する。
- `tests/test_link_service.py` は旧版の相手局で旧版の本体、デーモン、保守コマンドを使う。相互TLSとプロトコル2で双方向の投稿、返信、取り下げ、停止・再開、再送を確認してから、旧版側を停止して両サービスを開発版へ切り替える。局IDの保持、停止中の投稿の反映、取り下げ済み記事、返信先、両局の未処理件数を再確認する。
- 実行場所はGitHubホスト上の一時領域。保存データと鍵は試験専用。各OSの実配布物からの更新、別の開始版との互換性、実局の鍵や配送先を用いた疎通を判定しない。

## 認証付きDoor（020 / 047）

| 要求 | 判定に使用する記録 | 保証範囲の限界 |
|---|---|---|
| 独立レビュー | [Brokerのレビュー](../DOOR_BROKER_SECURITY_REVIEW_20261120.md) の対象SHA・容量・再利用条件、[SSH受入](../DOOR_SSH_ACCEPTANCE.md) | 当時の対象範囲に限る。現行版全体の独立レビューは別途必要 |
| FreeBSDの起動と専用経路 | `ci/freebsd_upgrade_jail.py` が通常と `--dedicated` を実行し `door_checks` に区別して記録 | 隔離jail内の模擬ゲーム。実ロビーでの同時出撃を含まない |
| RockyのEnforcing、DebianのEnforce | `ci/selinux_door_services.py` の模擬サーバー、`ci/apparmor_workloads.py` の `area_probe` は別に判定 | 後者は実際のAREA-PC88を使った該当実行の証跡が必要。他のゲームには適用しない |
| Solarisの拒否と復旧 | [旧4ケース](../solaris/evidence/door-acceptance-ee0c398-20261124.txt) と [当時のSMF](../solaris/evidence/door-main-smf-20261124.txt) を区別。現行の `ci/solaris_door_bbs_acceptance.py` は通常終了、切断、チケット保留、Broker停止、再起動後の再認証と監督停止・マウント解除を要求 | 隔離試験用。新5ケースの実機結果、正式パッケージでの導入・起動・復旧は旧証跡から認定しない |

実ゲームの受入では対象OS、BBSのSHA、ゲームの版、接続方式、起動経路、本人の復帰・再接続、拒否と実行枠回収を記録する。AREA-PC88ロビーの認証付き経路と単独版、StarRoute Traders、JNetHack、The Clans等の一般Doorは別々に扱う。本変更だけで実ゲームの現行版受入やLN-38全体の完了とは判定しない。
