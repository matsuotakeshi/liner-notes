# v0.78 開発積み残し台帳

[全件CSV](BACKLOG_V078.csv) の調査IDは固定。2026年12月11日の [main](https://github.com/matsuotakeshi/liner-notes/commit/b5726018b1d3c25df2cc4f8a7ae9d626584a3ec8) を基準にした85件と、翌日の追加要件086を含む。調査時の判定を残し、[#303](https://github.com/matsuotakeshi/liner-notes/pull/303) の統合後の判定を併記する。優先度は調査時の提案を維持した。

解消済みは行の要件に限る。リリースや本番反映は含まない。部分対応は実装・提供範囲が残る項目。試験待ちは実装済みで候補版の試験・独立レビュー・実画面照合などが残る項目。どちらも未完了として追跡する。証跡不足は未実装と断定できない項目。延期は今回の正式対応から外した項目で、解消済みには含めない。証跡の集め方と判定の詳細は[受入範囲](PARTIAL_ACCEPTANCE.md)と[画面棚卸し](DISPLAY_MENU_INVENTORY.md)を参照。

| 判定 | 調査時 | 現在 | P0 | P1 | P2 | P3 |
|---|---:|---:|---:|---:|---:|---:|
| 未解消 | 3 | 0 | 0 | 0 | 0 | 0 |
| 開発中 | 3 | 0 | 0 | 0 | 0 | 0 |
| 部分対応 | 12 | 0 | 0 | 0 | 0 | 0 |
| 試験待ち | 8 | 0 | 0 | 0 | 0 | 0 |
| 証跡不足 | 5 | 0 | 0 | 0 | 0 | 0 |
| 延期 | 22 | 31 | 0 | 1 | 30 | 0 |
| 解消済み | 27 | 49 | 0 | 15 | 29 | 5 |
| 対応不要 | 6 | 6 | 0 | 0 | 0 | 6 |
| 合計 | 86 | 86 | 0 | 16 | 59 | 11 |

## 実装・提供範囲が残る項目

該当なし。

## 試験・レビュー待ちの項目

該当なし。

## 証跡の追加が必要な項目

該当なし。

## 延期した項目と再開条件

| ID | 優先度 | 状態 | 照合先 | 判定理由・次の確認 |
|---|---|---|---|---|
| LN-SV-010 | P1 | 延期 | [増分成果物を実際に再利用した通し証跡](../../../tests/test_ci_scope.py) | 別管理。条件を満たす自然なマージで再利用元と評価先のSHA・試行・ダイジェストを候補に照合する。 |
| LN-SV-015 | P2 | 延期 | [openSUSE i586の0.76.4からの更新](../../../docs/manual/install-linux.md) | 別管理。旧版を正規導入した隔離スナップショットを用意できた時に更新する |
| LN-SV-020 | P2 | 延期 | [Solaris認証付きDoorの検証範囲と提供状態](../../../ci/solaris_door_bbs_acceptance.py) | 正式対応を再開する際に、隔離実機でBroker復旧を含む5ケースと後始末、配布物からの導入・SMF起動・復旧、実ゲームを段階別に確認。 |
| LN-SV-026 | P2 | 延期 | [FidoNet外部連携](../../../docs/manual) | 対象ボード・権限・再送・重複排除を合意してから着手 |
| LN-SV-042 | P2 | 延期 | [一般Door共通UIDの正式対応](../../../docs/manual/external-games.md) | 共通UIDで他ゲームを巻き込まない回収が証明された時に見直す |
| LN-SV-043 | P2 | 延期 | [FreeBSD i386の2038年境界](../../../scripts/x86_ports_acceptance.py) | 次の対応ABIで時刻幅を再検証し、旧ABIの制約を案内 |
| LN-SV-047 | P2 | 延期 | [独立レビュー・実ゲームを含むLN-38全体の完了判定](../../../docs/development/core/PARTIAL_ACCEPTANCE.md) | 本番確認へ延期。別途承認後に対象局での実ゲーム利用を確認。独立レビューとRocky・Debianの実ゲームは未確認。Solarisは020、一般Doorの2作品は057。 |
| LN-SV-055 | P2 | 延期 | [物理Hayesモデムの実回線試験](../../../scripts/serial_connector.py) | 別管理。実機を使う局が対象機種・回線・発着信・切断証跡を記録する |
| LN-SV-057 | P2 | 延期 | [JNetHack・The Clansの共通UIDでの実ゲーム受入](../../../docs/manual/external-games.md) | 本番確認へ延期。別途承認後の通常利用で2作品それぞれの共通UID起動・既存セーブ再開・保存・終了を確認する。 |
| LN-SV-063 | P2 | 延期 | [原版Door・一行会議との操作互換](../../../docs/development/core/KTBBS_UI.md) | 標準配布の説明か版を特定できる操作記録が得られたら、局独自の追加と分けて入口から復帰まで照合。 |
| LN-SV-064 | P2 | 延期 | [BigMAP・旧クライアントの通信互換](../../../docs/development/core/BIG_MODEL_UI.md) | 版と条件の分かる通信記録で送受信を比較。PC-98版自体は動作可能な実機か検証済みのエミュレータを確保してから照合。 |
| LN-SV-065 | P2 | 延期 | [旧アンケート・SIG付属サービス](../../../docs/development/core/BIG_MODEL_UI.md) | 各サービスの要否・保存方式を決めてから受付・表示を追加する |
| LN-SV-066 | P2 | 延期 | [ノート開放・閉鎖と作成者限定の書き込み](../../../docs/development/core/WANI_BBS_UI.md) | 両経路で同じ許可と拒否になること |
| LN-SV-068 | P2 | 延期 | [RNALLの旧メール管理・複数宛先](../../../docs/development/core/NET_COCK_UI.md) | 必要性の合意と、明示的な削除確認・宛先保護を必須とする |
| LN-SV-069 | P2 | 延期 | [チャットCSETと回線別表示](../../../src/session_net_cock.c) | 原典・互換実装の差を確認して共通チャットの役割と分ける |
| LN-SV-070 | P2 | 延期 | [一行ボードとニュースポインタ](../../../docs/development/core/VS_UI.md) | 新しいボード種別、ACL、ニュースポインタの受入条件を合意する |
| LN-SV-071 | P2 | 延期 | [ジャンプレスJ/DJ](../../../src/session_vs.c) | 原典の関連関係を確認し他UIでの返信保存と整合させる |
| LN-SV-072 | P2 | 延期 | [PDS巡回対象のディレクトリ選択](../../../docs/development/core/WWIV_UI.md) | 対象設定を保存し、ACL外ファイルを含めない巡回を検証 |
| LN-SV-073 | P2 | 延期 | [投票・アンケート](../../../docs/development/core/WWIV_UI.md) | 投票を提供するかを判断し、二重投票・権限の扱いを定める |
| LN-SV-074 | P2 | 延期 | [BBS名簿の登録・一覧](../../../docs/development/core/WWIV_UI.md) | 局情報の登録・公開範囲を合意する |
| LN-SV-075 | P2 | 延期 | [Auto-Msg](../../../docs/development/core/WWIV_UI.md) | 掲示範囲・更新権限とコマンドを決める |
| LN-SV-076 | P2 | 延期 | [操作マクロ](../../../docs/development/core/WWIV_UI.md) | 入力で許す操作と上限を確定する |
| LN-SV-077 | P2 | 延期 | [公開ファイル機能](../../../docs/development/core/WWIV_UI.md) | 保管庫との区別・閲覧権限を決定する |
| LN-SV-078 | P2 | 延期 | [自分の記事の一括削除](../../../docs/development/core/WWIV_UI.md) | 対象プレビュー・明示確認・各記事の権限を合意する |
| LN-SV-079 | P2 | 延期 | [同報メール](../../../docs/development/core/WWIV_UI.md) | 宛先制限・取消・一部失敗時の扱いを定義する |
| LN-SV-080 | P2 | 延期 | [PDSアーカイブ内容表示](../../../docs/development/core/WWIV_UI.md) | 対応形式・表示上限・安全な閲覧条件を決める |
| LN-SV-081 | P2 | 延期 | [JUNKの原版互換](../../../src/session_erika_k.c) | 追加史料で保存形式・既読・参加条件を確定する |
| LN-SV-082 | P2 | 延期 | [全員宛電報](../../../src/session_erika_k.c) | 受信拒否、上限、送信頻度を共通Coreで定義する |
| LN-SV-083 | P2 | 延期 | [複数リアルタイムチャット室](../../../docs/development/core/ERIKA_K_UI.md) | 定員・入退室・配送・会話の分離を共通Coreで確認する |
| LN-SV-084 | P2 | 延期 | [旧ASETの自動運転マクロ](../../../src/session_erika_k.c) | 原典の書式が判明してから互換性を再評価 |
| LN-SV-085 | P2 | 延期 | [原典固有のエディタと旧版コマンド引数](../../../docs/development/core/ERIKA_K_UI.md) | Ver1.93の正式マニュアルか操作記録が得られたら、編集・保存・破棄と旧版コマンド引数を照合。 |

## 今回の調査後に解消した項目

| ID | 優先度 | 状態 | 照合先 | 判定理由・次の確認 |
|---|---|---|---|---|
| LN-SV-001 | P1 | 解消済み | [完了記録と保持期間整理の冪等性](../../../tests/test_download_store.c) | 履歴確定後は整理だけを再試行。再起動後の同じ受領情報も再加算しない。過去の重複は変更しない。 |
| LN-SV-008 | P1 | 解消済み | [全UI・全階層の外部化とパッケージ更新](../../../docs/development/core/V078_FINAL_ACCEPTANCE.md) | 全階層を棚卸し。候補7種で各1963件の標準表示が一致。FreeBSD 15・Debian 13・Rocky 10で局別変更保持と旧版復旧を確認。PR試験用マージで両Linuxの標準一式と局別表示、FreeBSD 15の局別表示を再検証。公開版IPSの初回導入・削除・再導入・再削除で局別メニューと入力案内を保持。32bitは公開受入範囲に限定し、openSUSEの旧版更新は015で別管理。 |
| LN-SV-009 | P1 | 解消済み | [採番mainでの17環境通し受入](../../../ci/native_receipts.py) | 0.78採番時の49088725647（試行2）と候補49162038796で各17環境を照合。各回とも通常6・32bit 3・コンパイラ確認8。 |
| LN-SV-038 | P1 | 解消済み | [ホストごとの旧版更新・非互換時の復元](../../../docs/development/core/V078_FINAL_ACCEPTANCE.md) | v0.77からの更新と復元で公開パッケージ8点の一致を確認。FreeBSD 15は隔離jail、Debian 13とRocky 10はコンテナのパッケージ試験と別に、公開バイナリをsystemdと強制ポリシー下で試験。各3保存方式で旧版復元、再起動、再採番、再ログイン、両版原本の不変を確認。 |
| LN-SV-086 | P1 | 解消済み | [局の自動採番と全UIの入会案内・発行ID通知](../../../docs/development/core/V078_FINAL_ACCEPTANCE.md) | 公開版で発行ID通知と3環境×3保存方式の復旧後再採番を確認。#309統合後の通常CIの7環境と全構成CIの本体試験9環境で10 UIの日英入会を検査。各環境で受付40件、承認前拒否・承認・再起動後の再ログイン20件に合格。 |
| LN-SV-002 | P2 | 解消済み | [パーソナルファイルへの直接バイナリ受信](../../../tests/test_zmodem_menu.py) | MMM・MASHの -bin と -get で10 KiBまで全バイトを往復。上限超過時に旧内容を保持。-b はテキストを維持。 |
| LN-SV-006 | P2 | 解消済み | [専用フォームと文字コマンドの境界](../../../tests/test_web_form_routes.py) | Webの登録済み操作・権限・対応機能と通常・互換時の経路を表と照合。端末専用操作を明記。全操作のブラウザー実行は含まない。 |
| LN-SV-007 | P2 | 解消済み | [全UIの配色と端末能力](../../../tests/test_terminal_appearance.py) | 10 UIで日英、4幅、5設定の配色・装飾を確認。旧局メニューと標準画面を区別。 |
| LN-SV-016 | P2 | 解消済み | [Debian 12・UbuntuのAppArmor実サービス受入](../../../docs/development/core/V078_FINAL_ACCEPTANCE.md) | 配布対象のDebian 13 amd64で公開版の実サービス8役割のEnforceとNoNewPrivs、7系統の動作、本体の監査付き読取拒否を確認。Debian 12の標準parser 3.0.8は非対応、Ubuntuは構文確認まで。両OSは強制運用の対象外。 |
| LN-SV-027 | P2 | 解消済み | [ボード設定と保持期間整理の部分成功](../../../docs/development/core/VAULT_MANAGEMENT.md) | ボード設定確定後の履歴整理失敗を区別。保存値を確認し整理だけを再実行する手順を記載。 |
| LN-SV-028 | P2 | 解消済み | [コピー付随情報・削除後の実体の整合性](../../../tests/test_vault_core.c) | 登録前の失効時に複製を回収。削除中断や再起動後の突合・復旧を試験。複数処理を一括確定する保証は含まない。 |
| LN-SV-039 | P2 | 解消済み | [専用権限とGitHub Environmentの現行設定](../../../docs/development/core/PARTIAL_ACCEPTANCE.md) | 2026年12月13日、GitHub両環境のmain限定・オーナー承認と、本番3局の非root専用アカウント、引数なしの固定sudo許可、ヘルパーと設定の保護を確認。CIの17環境すべてと配備鍵の分離を照合。 |
| LN-SV-040 | P2 | 解消済み | [共有ボードの更新時プロトコル互換とヘルスチェック](../../../tests/test_previous_release.py) | 49143951078の隔離2局でv0.77とのプロトコル2の双方向投稿・返信・取り下げ、停止中の投稿、再起動後の同期と更新後の返信を確認。 |
| LN-SV-041 | P2 | 解消済み | [SMFのOS再起動後の自動起動](../../../docs/manual/install-solaris.md) | 0.78採番SHAの隔離SolarisでOS再起動、依存サービス後の試験用FMRI自動起動、設定保持と記事再読を確認。後のIPS検査と区別。 |
| LN-SV-044 | P2 | 解消済み | [i386本体ビルドと正式パッケージ対応の区別](../../../ci/native_receipts.py) | OpenBSD i386のC11・ABI検査と本体の過去の試験を区別。正式パッケージは対象外。 |
| LN-SV-048 | P2 | 解消済み | [doctorの原本非変更診断とOS差](../../../tests/test_doctor.py) | doctorの機能照会でOSとステージ別の検査範囲を明示。照会結果と実際の診断結果を区別。 |
| LN-SV-053 | P2 | 解消済み | [本番Release選択時の重複適用防止と監査記録](../../../tests/test_deployment.py) | 隔離試験で同一計画の再送と途中失敗後の再試行を区別。完了局の再適用を防ぎ失敗局で止める。実局への適用は含まない。 |
| LN-SV-056 | P2 | 解消済み | [最大転送規模での長時間運転](../../../tests/test_zmodem_soak.py) | 採番SHAの49088725650で実Telnet転送24枠の同時稼働915.029秒、1 GiB 1件と8 MiB 23件のハッシュ一致、残留なしを確認。全枠1 GiBは対象外。 |
| LN-SV-067 | P2 | 解消済み | [DOS/V巡回の無停止出力・旧端末互換](../../../docs/development/core/WANI_BBS_REFERENCE.md) | 適用範囲を確定。DOS/V版CONTの無停止出力は非対応。現行は新着一覧で停止し、中断・再巡回・個別既読と基準更新をTelnetで確認。旧クライアント自体は未検証。 |
| LN-SV-035 | P3 | 解消済み | [3局CDの旧計画と運用実績の記載差](../../../docs/development/release-ci/README.md) | 3局CDの旧計画から承認付きの現行手順へ案内。旧Issueの時点を区別。 |
| LN-SV-049 | P3 | 解消済み | [端末とWebの実画面の撮影版](../../../docs/development/core/V078_FINAL_ACCEPTANCE.md) | 端末120件・Web 8件を照合。英語画面で日本語の歓迎通知が残る問題を修正。Edgeの日英切替・自動消去と実Core接続時の英語ホーム・記事を確認。マニュアルの差分3枚を更新。公開版の端末120件・Web 8件を再照合。WWIV・絵理香K版の旧10枚は掲載時と撮影時を区別し、公開版の実Telnet出力で差し替えた。 |
| LN-SV-054 | P3 | 解消済み | [FidoNetを計画から除外とする旧案内](../../../docs/manual/links.md) | FidoNetを将来候補と明記。機能の追加判断は026に集約。 |

## 更新方法

CSVはヘッダー付きUTF-8（BOMあり）。調査時の列と既存IDを保持し、判定変更時は根拠のコミットを追記する。解消済み・対応不要の次の確認欄は空にする。リポジトリのルートで `python3 tests/check_backlog.py --write` を実行してこのページを再生成し、引数なしで整合性を検査する。
