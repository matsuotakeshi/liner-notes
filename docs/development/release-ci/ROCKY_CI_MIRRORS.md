# Rocky Linux 10 の公式ミラー一覧に障害がある場合（v0.79 開発中）

GitHub ホスト上の RPM 作成、旧版からの更新試験、SELinux ポリシー作成と旧版更新の各コンテナで、最初のインストール前に `ci/rocky_mirrors.py` が `dnf makecache` を実行する。通常時は既定のミラー一覧を使う。2027年1月1日の障害では、一覧の取得は HTTP 200 でも URL は 0 件だった。HTTP の結果だけで切り替えず、DNF が `Cannot prepare internal mirrorlist` を報告した場合に限って対処する。

- 対象は破棄前提の Rocky 10 x86_64 コンテナにある BaseOS、AppStream、extras、CRB。失敗したセクションの公式 `mirrorlist` 1 行だけを [公式の HTTPS 配布先](https://dl.rockylinux.org/pub/rocky/10/) の該当リポジトリに置き換える。署名、鍵、TLS、各リポジトリの有効状態は変えない。EPEL、検証機と本番の設定は対象外。
- 切り替えはリポジトリごとに 1 回まで。設定が不明または重複する場合、公式配布先でも失敗した場合、チェックサムや依存解決など別のエラーの場合は停止する。パッケージ操作を自動再実行しない。切り替え記録は標準エラーへ出し、更新試験の受領データには混ぜない。
- `python3 tests/test_rocky_mirrors.py` で通常時の設定保持、空の一覧とタイムアウト、複数リポジトリ、直接取得の失敗、対象外ホスト、署名エラー、試行回数と実行環境の制限を検査する。PR では Rocky 10 Package CI と Rocky SELinux policy のコンテナで実際の依存導入を確認する。main 限定の実機受入・旧版ポリシー更新とは分けて記録する。
