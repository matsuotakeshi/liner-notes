# v0.77候補の32bit受入記録

対象ソースは `af26f5a022e8bcdff26399e44f602eab7441e518`。各票は [32-bit Package CI](https://github.com/matsuotakeshi/liner-notes/actions/runs/47671576720) の候補ZIP、ジョブ、パッケージのSHA-256と、同じ候補を使った隔離環境でのサービス試験を突き合わせて作成した。検証器はRelease Setの実行時に元証跡から票を再生成する。ここに保存した票はこのSHAの履歴である。

| 対象 | 受入範囲と制約 |
| --- | --- |
| [FreeBSD 14 i386](freebsd14-i386/X86-ACCEPTANCE.json) | 14.5-RELEASE-p5。旧版検証用pkgからの更新を含む10項目を確認。局間リンクの対象は票に記載したPortsの3pkgを使う構成。各 `source_url` は固定Portsコミットのレシピ、`binary_path` は配布セット内の実バイナリ。実デーモンのライブラリと署名付き同期を照合した。 |
| [Debian 12 i386](debian12-i386/X86-ACCEPTANCE.json) | 新規8工程、検証用0.76.4-1~deb12からの更新9工程、論理バックアップの復元、SQLite往復、署名付き局間リンクを含む10項目を確認。標準Bookwormで本体・Web・リンクを受入。任意のAppArmor追加DEBは標準パーサーとの依存条件で導入を拒否した。 |
| [openSUSE Tumbleweed i586](opensuse-tumbleweed-i586/X86-ACCEPTANCE.json) | パッケージ作成時20261203、実サービス試験時20261205。新規導入、同版再導入、削除・復元を含む9項目を確認。0.76.4からの更新は未検証。配布範囲は新規導入。 |

[配布時に添付するリリースノート](../../../../docs/development/release-ci/RELEASE-NOTES-v0.77-x86.md)のSHA-256は各票の `release_notes.sha256` に記録している。ステータスが `unverified` の項目は成功件数に含めていない。

[全構成のローカル照合結果](RELEASE-SET.json)は隔離Linuxから実RPMヘッダーを検査して生成した。64bit向け10点・32bit向け9点・Portsの3点を照合した。この記録はGitHubでの公式ジョブの成功やリリース公開を表すものではない。
