# CI/CDの現行手順と保存資料

[2026-11-08の旧設計書](CI_CD.md)は[マニュアル統合時に保全した原本](../manual-consolidation/MAPPING.md)です。旧設計に書かれた「未実装」の範囲、実行順、当時の許可条件を現在の配備には適用しません。

**現行手順（2026-12-12 照合）**　運用時は[リポジトリ直下のCI/CD方針](../../../CI_CD.md)と[バージョンアップと切り戻し](../../manual/upgrade.md)を参照する。現在は承認付きの段階更新を実装している。`Approved staged production update` の既定はFreeBSD単局の計画確認。全局を選んだ場合はRocky Linux、Debian、FreeBSDの順に進む。実適用には対象局と実行ごとの承認が必要になる。障害後の復元を自動実行する運用ではない。

## 再試行の検証範囲

[段階更新試験](../../../tests/test_deployment.py)の `test_complete_three_node_sequence_and_repeated_apply` は成功済みの同じ計画を再送した場合の重複導入防止と初回・再送の承認記録を確認する。`test_repeated_rollout_after_midway_failure_rechecks_first_and_blocks_failed_host` は2局目の更新後確認に失敗してから再承認した場合に、1局目は再確認だけ、2局目は復旧待ちを維持し、3局目には進まないことを確認する。いずれも隔離した試験データを使う。実際の局での復元演習の証跡とは区別する。
