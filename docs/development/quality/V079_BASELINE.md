# v0.79 工程A　規約の導入と変更前の計測

## 比較基準

2026年12月15日、[公開版 v0.78](https://github.com/matsuotakeshi/liner-notes/releases/tag/v0.78)
のタグは `a2a5cd0907d5abcb6910ca8ce4848d11a75727c6` のまま。
[受入記録](../core/V078_FINAL_ACCEPTANCE.md) と [台帳](../core/BACKLOG_V078.md) で
008・016・038・049・086 を照合し、全86件中49件解消、6件対応不要、31件延期、試験待ち0件を確認した。
#309 の試験対象から [#310](https://github.com/matsuotakeshi/liner-notes/pull/310) で変わったのは
台帳・検証記録・変更履歴の6ファイル。アプリ、テスト、依存関係に差分はない。

v0.79 では #310 統合後の検証済み main
[`6b1cfc71ee8fc246dbc6a823a2e11473c60fc03c`](https://github.com/matsuotakeshi/liner-notes/commit/6b1cfc71ee8fc246dbc6a823a2e11473c60fc03c)
を固定する。[Native CI](https://github.com/matsuotakeshi/liner-notes/actions/runs/49551149040)
は FreeBSD 15、Rocky 10、Debian 13、Solaris 11.4、FreeBSD 14 i386、Debian 12 i386、
openSUSE i586 と最終判定が成功。[Linux](https://github.com/matsuotakeshi/liner-notes/actions/runs/49551149038)
では条件付きの ZMODEM 長時間試験2件は対象外。
[FreeBSD](https://github.com/matsuotakeshi/liner-notes/actions/runs/49551148986)、
[RPM](https://github.com/matsuotakeshi/liner-notes/actions/runs/49551149041)、
[DEB](https://github.com/matsuotakeshi/liner-notes/actions/runs/49551149002)、
[マニュアル](https://github.com/matsuotakeshi/liner-notes/actions/runs/49551148984)、
[導入診断](https://github.com/matsuotakeshi/liner-notes/actions/runs/49551148942)、
[配備前の安全性検査](https://github.com/matsuotakeshi/liner-notes/actions/runs/49551148921)も成功。
[試行1の証跡](native.json) は7環境の個別 ZIP と各ログの SHA-256、日英での入会通知と
承認後再接続の成功行。各 results.json の SHA、対象、試験種別、成功、リース返却を照合した。
ZIP 内の NATIVE_STEP とコンパイル行を参照する。コンパイラと全依存版の固定、同じ初期データでの
比較は工程Bで追加する。採番、Release Set、本番での検証は含まない。

## 手元での再現とCI

[規約](../../../CODING_STYLE.md) と [ツールの固定版](../../../scripts/quality/requirements.txt)
を参照。通常のビルド・導入には追加依存なし。開発用に履歴付きのクローンと仮想環境を用意する。
作業コピーで追加したファイルは先に Git の追跡対象にする。既存ファイルは作業中の内容を読む。

```sh
git cat-file -e 6b1cfc71ee8fc246dbc6a823a2e11473c60fc03c^{commit}
python3 -m venv build/quality-env
build/quality-env/bin/python -m pip install --only-binary=:all: -r scripts/quality/requirements.txt
make quality-baseline PYTHON=build/quality-env/bin/python
```

Windows では仮想環境の Scripts/python.exe で `-B scripts/quality/test_quality.py` と
`-B scripts/quality/audit.py` を順に実行できる。初回は Windows x64、CPython 3.14.7 で計測。
GitHub-hosted の Linux compatibility では共通の範囲判定がビルドを要求した場合に同じ検査を実施する。
`build/quality/` を `quality-baseline-<SHA>` として保存する。PR の SHA はテスト用マージコミットの場合がある。

- `revisions.txt` は基準と検査した HEAD。手元の未コミット差分は HEAD に含まれない。
- `baseline/` は git archive で読んだ固定版、`candidate/` は git ls-files の各ファイル。
  各々の `files.csv` に対象、理由、ビルドとの対応、行数を記録する。Makefile、引用形式の include、
  テスト・CI からのファイル名参照を順に分類する。参照だけで実行を保証しない。
- `functions.csv` は C 関数本体の開始行、物理行数、最大の制御構造の深さ。else if は同じ段で数える。
  `headers.csv` は文書化候補。マクロを展開しないため、コンパイラや Doxygen と照合する前の概数である。
- `warnings.csv` は規則と位置、`format.csv` は整形差分または解析保留、`counts.json` は全体集計。
  [初回集計](../../../scripts/quality/baseline.json) が再現できなければ失敗する。固定値の更新は根拠をレビューする。
- `new.csv` は基準にない指摘。警告はパス・規則・メッセージ・該当行の SHA-256 と重複数、
  書式はファイルと整形器で比較する。警告の行移動だけでは増加しない。同一行内容での入れ替わりや、
  既に書式差分があるファイル内の追加の崩れはこの比較だけでは識別できず、変更行のレビューが必要。
  新規指摘、解析対象の欠落、ツール異常は失敗。検査は一時コピーを使い、ソースを変更しない。

## 初回計測と例外

3,626 ファイル中、規約対象965件は適合性未確認。対象外2,661件の内訳は、表示資源2,036、
記録87、外部配布8、生成物1、文書・設定・素材529。ファイル別の分類は上記 CSV で再生成できる。
対象外は機械整形による破損を防ぐため。配布元・生成元や用途が変われば再判定する。
`src/storage_normalized_fields.inc` は `python3 scripts/normalized_fields.py --check` で検査する。
手書きの取込断片16件と `src/display_guides.def` を含める。拡張子なしの起動処理は先頭行も調べる。

- C 系363件、関数3,164件。80行超68件、深さ3段超106件。対象全体の1,000行超11件には
  FreeBSD のファイル一覧もある。規模だけで分割を決めない。最初に runtime.c の main、
  board.c の execute、session_mmm.c の result の責務と失敗時の戻り先を確認する。
- ヘッダ候補は関数宣言1,314、typedef 388、マクロ219、列挙値1,886、名前付き構造体定義1。
  無名型、条件付き定義、内部API、重複、ガードを含むため文書の欠落件数とは区別する。
- 波括弧の検討箇所7,989。C 構文木で不確定な箇所20件は OS 別の関数先頭と
  MESSAGE・DISPLAY_GUIDE のマクロ取込周辺。前処理後の解析で再確認する。
- Ruff 10,940件。うち tests/test_web_blocks.py の39行目と webui/app.py の770行目は
  セミコロンに続く match への代入で Ruff の解析が停止する。CPython 3.14.7 の compile は成功。
  2件は当初の整形成功数に含めない。[工程Cの準備と再試験](V079_FORMAT.md) を参照。
- clang-format 355件、Ruff format 464件が差分あり。現段階では一括書き換えを行わない。

## 工程別の判定

| ID | 状態 | 根拠または次の確認 |
|---|---|---|
| 79-01 | 規約導入 | 規約原本、AGENTS、CONTRIBUTING、対象別台帳 |
| 79-02 | 整形差分なし | 下記 #367 の再確認。C・Python の自動整形対象を比較。他の言語の目視確認は別に扱う |
| 79-03 | 一部確認 | 下記の命名変更と現在の入口を参照。端末入力、MMM 転送開始、Z 操作 17 件を再照合 |
| 79-04 | 一部確認 | 解析できた C の深さ 3 段超とブロック不足は各 0 件。マクロ・OS 別の経路と短絡評価の確認は継続 |
| 79-05 | 維持箇所を分類 | 下記 #367 の再確認。80 行超は C 1 件、Python 23 件から Door 試験用設定の分離後に 22 件。規模と実際の変更可否を区別する |
| 79-06 | 一部確認 | [端末メニューの共通処理](V079_TERMINAL_COMMANDS.md) は日英の幅・折り返し、パネルと切替を照合。[NET-COCK・VS の画面採取](V079_TEST_SCENARIOS.md)は日英 2 役・4 幅の実行順を比較。全 UI の全操作の順序は未確認 |
| 79-07 | 一部確認 | 以下の参照元調査で UI 登録・OS 別入口・別プロセスを確認。旧プロフィール検索と[バッチの旧応答用 2 関数](V079_BATCH_SELECTION_SIZE.md)の外部利用は未確認 |
| 79-08 | 一部確認 | [ストリームの契約とヘッダの調査](V079_STORAGE_ROWS.md)で 16 宣言を実装と照合。さらに[描画](V079_DISPLAY_RESOURCES.md) 4 件・[ページ送り](V079_TEST_SCENARIOS.md) 7 件・[バッチ](V079_BATCH_SELECTION_SIZE.md) 15 件・[一覧の継続](V079_TEST_SCENARIOS.md) 21 件・[メールと巡回](V079_TEST_SCENARIOS.md) 24 件・個人巡回 8 件・接続管理 31 件・コネクタ 14 件・ダウンロードと転送 11 件を確認。他のヘッダと重要な内部関数は精査を継続 |
| 79-09 | 一部確認 | [Web のセッションと転送](V079_WEB_OPERATIONS.md)、[Door の監督](V079_DOOR_ISOLATION.md)、[SQLite の異常時解放](V079_STORAGE_ROWS.md)、[バックアップ復旧と局間連結試験の異常時解放](V079_TEST_SCENARIOS.md)。全 OS の全障害経路は未確認 |
| 79-10 | 試験追加 | MMM の数値・範囲入力、[SQLite の更新情報が欠けた場合の復旧](V079_STORAGE_ROWS.md)と未確定書込みの区別。[バッチの置換](V079_BATCH_SELECTION_SIZE.md)・[ページの再試行](V079_TEST_SCENARIOS.md)・[描画の出力不足](V079_DISPLAY_RESOURCES.md)と [CHECK 保存失敗後の再試行](V079_TEST_SCENARIOS.md)も検査。全体の永続化失敗は未確認 |
| 79-11 | 試験追加 | [境界検査](V079_BEHAVIOR.md)で固定版・整形済み固定版・候補版ごとに禁止経路 12 件、UI 登録先・メッセージ順・SSH の 3 例を検出 |
| 79-12 | 一部計測 | Ruff、構文木、UCRT64 の GCC 静的解析。下記の C 解析保留 18 件はマクロ展開と実際の文面を照合。ビルド条件別の clang-tidy・Cppcheck 等は未実施 |
| 79-13 | 比較実施 | 固定版と整形後の基準を区別し、候補の新規指摘は 0 件。既存の 72 件と他言語の検査は下記参照 |
| 79-14 | 一部実施 | [会員 API 文書](V079_MEMBER_API.md)。生成後の宣言との照合を 4 ファイル・61 関数から会員関連の全 18 ファイル・140 関数へ拡大。79-08 の 19 ヘッダー・151 関数は `--extra-headers` で別途照合できる。通常の生成対象と成果物は維持 |
| 79-15 | 一部確認 | [全 UI と 3 保存方式の比較](V079_BEHAVIOR.md) は 223 件一致。下記の個別試験と統合後の実機試験は別に確認する |

工程Bでは固定SHAと変更前のソースで操作試験を先に通す。コンパイラ・依存版・ビルド引数、
入力、出力、終了値、永続化後の値を保存する。日時や一時パスの例外は個別に理由と変換方法を記録する。
空白や制御文字を一括除去しない。工程Cの整形と工程Dの構造変更を同じPRに含めない。
実害のある不具合は再現試験を添えて独立した修正に分ける。

## #362 の途中計測（2026-12-30）

本体の `4ae9963b` までを、従来と同じ `6b1cfc71` に対して手元で比較した。
規約検査の新規指摘は 0 件、残る指摘は 92 件。検査対象と基準値は変更していない。

| 分類 | 件数 | 確認結果 |
|---|---:|---|
| C-parse | 18 | `messages.c` 10 件、`messages.h` 2 件、`display_resources.c` 2 件、`display_resources.h` 1 件、`display_guides.def` 3 件。マクロで列挙子と初期化子を組み立てている |
| E402 | 59 | `scripts/doctor.py` 22 件は Python 3.11 未満に案内を出して終了し、バイトコードの生成を止める初期処理の後にある。`linux/rpm/optional.py` 1 件はリポジトリ側のモジュールを選ぶため検索先を先に設定している。他の 36 件は CI 関連で、個々の必要性は未判定 |
| E401 | 2 | CI と Ports の試験に残る同一行の import。テストコードの整理時に扱う |
| F401 | 13 | CI 関連 8 件、配備用スクリプト 3 件、Solaris の Door 監督処理 2 件。外部からの参照や対象 OS での動作を確認せずに削除しない |

C の指摘は Windows UCRT64 の GCC 16.2.0 で追加確認した。
`-std=c11 -Wall -Wextra -Werror -Isrc -fsyntax-only` で
`messages.c`、`display_resources.c`、`display_stock.c` が成功した。
前二者をそれぞれ `-E` で展開し、行マーカーで `src/` 由来の行を順に取り出して
既存の `c_metrics.measure` に通した。日英の定義を含む前者で 3 関数、
ガイド定義を含む後者で 51 関数を認識し、いずれも解析の指摘は 0 件だった。
この構成では未展開のマクロに起因すると判断した。他 OS の条件付き分岐は未確認。

計測した C 関数のうち 80 行を超える 6 件の内訳はテスト 5 件と
`src/display_stock.c` の `stock_rtbbs` 1 件。後者は個別の画面と範囲全体を扱う
画面群を区別する宣言表を含む 106 行で、範囲外の値を除外してから参照する。
対象の重複や範囲の境界を一覧で確認できるよう、この表は維持する。
制御の深さが 3 を超える 1 件は `tests/fault_write.c` の障害注入用関数だった。

## #362 の再計測と分割候補（2026-12-30）

`55e4470e` で同じ基準から再計測した。検査対象の C 関数は 7,369 件。
80 行超は 6 件、深さ 3 段超は 1 件で前節の内訳から変化なし。診断は 92 件で新規 0 件。
ファイルの行数はテスト等を含めて 1,000 行超が 22 件。うち `src/`、`scripts/`、
`webui/` 配下でこの集計に載る 5 件について、次の点を分割前に確認する。

| ファイル | 行数 | 境界を決める際の注意点 |
|---|---:|---|
| `scripts/doctor.py` | 2,104 | 依存を読み込む前の版検査と読み取り専用の動作を保つ。単独で起動する構成を確認する |
| `scripts/door_isolation.py` | 1,129 | 子孫の回収を確認してから実行枠を解放する。親の異常終了と OS ごとの回収方法を合わせて検証する |
| `src/members.c` | 1,100 | 履歴の再生と書き込みで対応する検査を突合し、成功後にだけ公開する索引を特定する |
| `webui/static/app.js` | 2,836 | フォーム、接続、進捗を引き継ぐ範囲とイベント登録順を実ブラウザで確認する |
| `webui/static/style.css` | 1,370 | 画面幅と指定順による上書きを保つ。配布物への収録と局独自の装飾も確認する |

この一覧は計測時点の確認候補であり、ファイル分割の完了判定には使わない。

## #362 の本体変更範囲の再確認（2026-12-30）

`7d992166` から `3a39e2ba` までの差分に含まれる `scripts/` と `webui/` の
Python ファイルを両時点の Git オブジェクトから読み、Python の構文木で関数の
定義行から終了行までを集計した。非同期関数、メソッドと内側の定義も個別に含めた。

| 項目 | 変更前 | 変更後 |
|---|---:|---:|
| 各時点に存在する対象 Python ファイル | 32 | 39 |
| 対象内で 80 行を超える Python 関数 | 20 | 0 |
| `webui/app.py` の `create_app` | 889 | 74 |
| `scripts/vault_zmodem.py` の `runtime_receive` | 208 | 69 |
| `scripts/zmodem_connector.py` の `_run` | 169 | 68 |

ブラウザー側は別に `webui/static/app.js` を Espree で集計した。関数宣言、
関数式とアロー関数を含めて 323 件から 346 件になり、最長は `authDialog` の 72 行から
`navigate` の 55 行になった。いずれの時点も 80 行超は 0 件。

既存の規約検査は C 関数 7,369 件、80 行超 6 件、深さ 3 段超 1 件、診断 92 件で
新規 0 件。前節の本体 5 ファイルは同じ順で 2,118、1,117、1,100、2,870、1,370 行。
変更対象外の Python スクリプトや障害時の動作は、この集計から完了とは判断できない。

## 導入と実行準備の処理境界（2026-12-30）

#362 統合後の `5344f8ca` を基準にした。関数の行数は Python の構文木で
定義行から終了行までを数え、内側の関数定義も範囲に含めた。

| 変更 | 入口 | 変更前 → 変更後 | 順序と失敗時の扱い |
|---|---|---:|---|
| `9db96656` | Linux の install | 200 → 29 | 旧見本との一致を確認してから新見本を配置する。実行ファイル、表示資源、設定、文書、サービスの配置順を維持 |
| 同上 | Solaris の install | 217 → 30 | 実ルート・リンク親の検査を先に行う。SMF は無効のまま。Door の配置は明示指定時のみ |
| 同上 | Web の install | 102 → 21 | ディレクトリの準備とファイル置換の両方で同じ祖先検査を実行。設定は 0640、既存設定と見本のみの指定を優先 |
| `b88a6b1a` | Solaris の read_policy | 82 → 38 | 全枠の UID、実行先、補助プログラムを照合した後に Broker 情報を反映。対応 OS の変更なし |
| `5b9173d5` | build-lrzsz の main | 138 → 36 | 展開、CRC 補正、ILP32 補正、ビルド、受領記録と実行確認の順。取得専用時は従来どおり早期終了 |

各配置処理はファイル単位で一時ファイルを置き換える。途中で失敗した際に、
既に配置した別ファイルまで取り消す動作はない。ファイル記述子で権限を変更する
Linux・Web と、閉じた後に一時ファイルの権限を変更する Solaris の違いを保った。

### 検証

- Windows、UCRT Python 3.14 で変更前後とも lrzsz 取得 15 件、Solaris サービス 5 件が成功。
  取得試験のハードリンク作成は制限された一時領域で拒否されたため、前後とも通常の一時領域で再実行した。
  Solaris の試験には設定を編集した後の再配置、局別表示資源の保持、実ルートの拒否を含む。
- 3 導入スクリプトと build-lrzsz の `--help` が前後とも成功。
  5 ファイルの Ruff 検査と書式確認に成功。抽出先の本体を呼び出し位置に戻し、
  共通化した Web の変数名を対応付けると構文木が一致する。
  Solaris 監督部の未使用 import 2 件（select、stat）は外部参照がないことを確認して除外した。
- Windows では Unix の権限・リンク 2 件と監督部 2 件は既存条件でスキップ。
  POSIX の配置、ソケットと子プロセス、実ビルドは対象環境の CI で確認する。
  本番への導入、サービスの有効化、Solaris 認証付き Door の正式受入は行っていない。

### 本体と次工程の境界

- `scripts/`、`webui/`、`solaris/` の追跡対象 Python で 80 行を超える関数は
  17 件から 12 件に減った。内訳は配備 4、マニュアル生成・検査 2、Release Set 2、
  32 bit 受入 4。BBS の運転や導入から独立した工程なので、配備・検証の条件をこの変更で動かさない。
- 本体の大きなファイルについては、`doctor.py` の単体診断と依存検査の順序、
  `door_isolation.py` の起動資源と子孫回収の所有者、`members.c` の永続化後の索引公開を
  それぞれ一か所で追えるようにした。Web の `app.js` はイベント登録と接続状態を共有し、
  `style.css` は同一優先度の規則が記述順に依存する。配布単位は維持する。
  `stock_rtbbs` の対応表は前節の理由で維持する。
- 本体の構造整理と、すべての公開 API の文書化、全障害経路の網羅、試験自体の整理は別に追跡する。
  当時の会員 API の生成対象は 18 ファイル、CI での突合は 4 ファイル。#367 で突合も 18 ファイルに拡大した。
  この変更に試験コードの修正は含めない。

## 保存データ・Door と書き込み障害の試験整理（2026-12-30）

本体の #363 を統合した `c15c5425` から試験用のブランチを作成した。
本体、実行対象、終了判定、タイムアウト、OS ごとの試験条件は変更していない。

- `3388dbcb` で会員イベントの生成と下書きのフィールド、メールの生成、
  添付 0〜16 件の往復、破損前の出力、旧版の属性と新版の添付関係の拒否を分離。
  試験側で作るレコードは引き続き製品のエンコーダーから独立させる。
- `f0296925` で枠の独立性、通常の継承、親の突然の終了、プロセスグループ停止を
  個別に追えるようにした。最初の枠は獲得したまま継承試験に渡す。
  準備完了の通知、停止要求、回収待ちを共通化し、最後の枠だけ明示的に解放する違いを維持した。
- `b402f698` で試験用の短い書き込みを発生させる処理から位置の取得を分離。
  追記時はファイル末尾を使い、通常ファイル以外、位置不明、長さゼロのときは元の write に渡す。
  限度に達したら EFBIG、途中なら残りバイト数までの書き込みとなる。
- `a1351e86` は切り出した SQLite 試験の改行と字下げのみ。

Windows UCRT64 の GCC で C11、Wall、Wextra、Werror を有効にし、変更前・分割後・
整形後に保存試験 2 本と関連 Python 試験を実行した。各回とも Python は 12 件成功、
POSIX のディレクトリ同期 1 件は既存条件でスキップ。正規化フィールドの生成元との
照合にも成功した。C の検査式は正規化 152 件、関係 186 件のまま。
同一環境でスキーマ 2〜5 の SQLite 4 件、正規化 SQLite 1 件、記事・会員・
保管庫の生データ 3 件、標準出力 2 件を直接比較し、前後とも全バイトが一致した。

Windows で実行できないロック継承と障害注入は GitHub の POSIX 試験で確認する。
変更前の [ロック試験](https://github.com/matsuotakeshi/liner-notes/actions/runs/52761863759/job/163304370931)
では通常方式とレコードロック方式の両方の成功を確認した。
Solaris 固有の contract と jail の検証用プログラムは、この整理には含めていない。

## 参照元と静的解析の再確認（2027-01-01）

#367 の `07adf774` を Windows で調べた。関数名が現れないという理由で削除せず、生成後のコード、別プロセス、OS 別の入口を確認した。ソース変更を伴わない確認であり、OS ごとの実行や全経路の到達性を保証するものではない。

### C の定義と利用箇所

品質検査の `files.csv` にある C 系 697 ファイルを同じ Tree-sitter で解析し、7,392 定義のうち `main` 123 件を除いて調べた。宣言、仮引数、ポインタ宣言、マクロ定義名などを除いた識別子を参照の候補とした。`.c` の static 関数は同じファイルで探し、ヘッダーなどは他のファイルも調べた。直接の呼び出しがなくても名前が使われる 256 件には関数ポインタの登録がある。同名の別関数や条件付きビルドはこの集計だけでは区別できない。

| 構文木で参照候補がなかった 39 定義 | 件数 | 確認結果 |
|---|---:|---|
| `session_mmm.c` と個人用ファイル・転送の処理 | 24 | GCC の `-std=c11 -E -P -Isrc` で `session_mmm.c` を展開。`NOTES_ADAPTER` を使う 9 UI それぞれの初期化子に全 24 関数の代入を確認 |
| `test_vault_publication.c` などの試験 | 13 | 保管庫の OS 別関数 9 件、保存初期化と ZMODEM の各 1 件はマクロで差し替える。Solaris jail の進捗 1 件もマクロ経由。`fault_write.c` の `setup` は constructor 属性で登録 |
| `vaultctl.c` の `wmain` | 1 | Windows のワイド文字用開始点。UCRT64 のオブジェクトにも定義あり |
| `extras_profile_match` | 1 | Git 追跡範囲で宣言と定義しか見つからなかった。ヘッダーに宣言があり、リポジトリ外からの利用は未確認。削除は保留 |

プロフィールの検索は `member_profile_core.c` の `matches_profile` から `profile_store.c` の `profile_match` に進む。フィールドを検索するときは `profile_visible` を経由する。旧データを読む `extras_field` は引き続き必要であり、上記の参照不明な関数と区別する。

Windows UCRT64、GCC 16.2.0 の `-std=c11 -Wall -Wextra -Werror -fanalyzer -Isrc -c` で `session_mmm.c`、`vaultctl.c`、`member_profile_core.c`、`profile_store.c`、`extras.c` を検査し、`nm` で定義と外部参照を照合した。最後の 2 件は Windows のヘッダーに `struct flock` がなくそのままでは警告がエラーとなるため、検査時だけ前方宣言 `struct flock;` を読み込ませた。5 件ともこの条件で診断なし。POSIX のロック処理と実際のリンク動作は検査対象外。

### Python と別の入口

Git が追跡する 523 本の `.py` で、モジュール直下の同期・非同期関数（`__` で始まる名前を除く）4,119 件を調べた。読み出しの名前、属性名、from import の対象名が全ファイルで見つからなかったのは次の 2 件。同名の別スコープでの参照は区別していない。

- `ci/deploy_release.py` の `resolve_published_source` は `.github/workflows/solaris-build-test.yml` の埋め込み Python から利用する。
- `tests/test_zmodem_cleanup_wait.py` の `interrupted_receiver` は POSIX の試験で同じファイルの `run_interrupted_receiver` が子プロセスの `-c` に渡す。

## #367 の規模と整形の再確認（2027-01-01）

Windows で `3d396328` の検査結果を `build/quality/revisions.txt` で照合した。
固定版は `6b1cfc71`。整形後の比較用コピーは同じコードでも物理行数が変わるため、
初期値と区別した。数値は対象の増減を含む。個々の関数の動作確認には使えない。

| 条件 | C 関数 | 80 行超 | 深さ 3 段超 | ブロック不足の指摘 | 対象ファイルのうち 1,000 行超 |
|---|---:|---:|---:|---:|---:|
| 固定版そのまま | 3,164 | 68 | 106 | 7,989 | 11 |
| 固定版の比較用コピー | 3,164 | 166 | 106 | 7,989 | 28 |
| 今回 | 7,392 | 1 | 0 | 0 | 24 |

- `candidate/format.csv` は見出しのみ。自動整形の対象に差分はない。C で 80 行を超えるのは上記の画面対応表 `stock_rtbbs`。マクロ等で解析が保留された 18 件と、条件コンパイルで選ばれない経路の確認は別に扱う。
- `candidate/files.csv` で 1,000 行を超えるのは試験 17 件、先に挙げた本体側 5 件、Makefile と Ports の pkg-plist。今回の試験追加で `tests/test_native_ci.py` も 1,005 行になった。関数とファイルの目安を区別し、試験一覧や配布物一覧の行数だけを理由にファイルを分けない。
- `candidate/warnings.csv` は 72 件で、比較基準にない指摘は 0 件。C の解析保留以外は E402 が 47 件、F401 が 6 件、E401 が 1 件。E402 のうち `scripts/doctor.py` の 22 件は起動時の版確認などが先行する。残り 25 件は AppArmor 試験 4、配備判定 3、FreeBSD 更新 jail 15、同テンプレート準備 2、RPM 1 で、いずれもモジュールの検索先を先に定める。特にテンプレート準備では所有者と書込権限の検査も先行する。機械的な import の移動は行わない。
- F401 は FreeBSD 更新 jail 1、Solaris の Door 試験 2、配備関連 3。E401 は `ci/solaris_door_boundary.py` の 1 件。設置済みファイルとの照合、管理者が用意した環境での試験、外部利用の確認が必要な箇所を含むため、今回の変更から分けた。

### Python 関数の内訳

`candidate/files.csv` の kind が python の 523 本を `ast.parse` で解析し、
`ast.walk` で同期・非同期の関数定義を数えた。先の参照元調査とは異なり、
メソッドと入れ子の定義も対象に含める。定義行から末尾まで
（`end_lineno - lineno + 1`）が 80 行を超えるのは 6,367 件中 23 件。

| 区分 | 件数 | 維持する範囲と次の確認 |
|---|---:|---|
| Python 試験 | 3 | 起動拒否の入力表、The Clans、Broker。[試験記録](V079_TEST_SCENARIOS.md) に維持理由を記録 |
| FreeBSD の導入・更新 | 5 | jail 内の初回導入と連結、更新、ホスト側の管理、テンプレート準備。隔離環境と復旧手順を併せて確認する |
| Solaris の Door | 3 | BBS の試験と境界・jail の監督。固定ファイルとマウントの管理があるため、模擬試験と設置後の実機試験を分ける |
| Linux の追加制約 | 6 | AppArmor の Door 準備、SELinux の SSH・連結・保守・実行管理。設定や実行ユーザーの変更を伴う操作は今回の対象外 |
| 配備 | 6 | `ci/deploy_release.py` の通信・実行 2 件、`scripts/` の事前検査、バックアップ、配備、復元確認 4 件。承認や復旧の境界を保つ |

その後の `dad238d7` で Git 追跡下の Python 523 本を同じ方法で再集計した。
6,381 定義中 22 件が 80 行超。[AppArmor 試験の設定生成](V079_TEST_SCENARIOS.md)を
分離して Linux の追加制約が 5 件になり、他の区分の件数は変わらない。

[Hosted の品質検査](https://github.com/matsuotakeshi/liner-notes/actions/runs/53015195892/job/164154628188)
は先端 `41ce5176` と main を合わせた `11cc21c8` の結果。新規指摘 0 件、
全 UI と 3 保存方式で 223 件の比較一致、会員 API 140 関数を確認した。
その後に加えたサービス試験・入力選択の変更はこの実行には含まない。

## 命名変更と現在の入口の照合（2027-01-01）

`8a57385e` で過去の変更箇所と現在の参照を突き合わせた。改名時の確認では、
親コミットの対象ファイル名と内容に該当の名前の置換だけを施し、変更直後とバイト単位で比較した。

- [端末入力](V079_RUNTIME.md) は `3d962e55` の 7 ファイルで `runtime_input` から `runtime_interactive` への置換と一致した。ヘッダーガードの大文字も同様。現行の呼出し元は `src/runtime_watch.c`。Makefile の試験入口は `test-runtime-stream` で、改名前のファイルや関数の参照は Makefile・src・tests に残っていない。
- [MMM 転送開始画面](V079_MEMBER_PASSWORD.md) は `0a8686ca` の 1 ファイルで内部関数の `transfer_notice` から `transfer_screen` への置換と一致した。その後 `f39a72ae` で共通化され、現在は `src/session_mmm_results.c` の `transfer_result` が `session_display_prepare_transfer` に MMM 用の指定を渡す。Core の `transfer_notice` は `src/session_policy_core.h` に残り、転送結果を扱う。
- [拡張操作](V079_BOARD_SERVICES.md) では `7269b81d` 時点の `src/board.c` と現行の `src/operation.h` の `EXTRA_*` 17 組で、名前と Z 操作の番号 1～17 が一致した。Windows UCRT64 の GCC 16.2.0 で Makefile の `test-board-request` と同じ 2 ソース、C11、警告設定でコンパイルし、番号の固定値、拒否応答と署名境界の検査が成功した。

この照合は全公開シンボルの ABI 比較や外部クライアントでの実通信を含まない。

### 個別試験と通常の比較の範囲

[動作比較](V079_BEHAVIOR.md) の 223 件と、個別に実行する試験は分けて扱う。
Makefile・CI スクリプト・ワークフローで以下の試験名を照合した。

- `tests/test_stage67_mail_transfer.py` は選択した方式での私信転送で、通常経路の `test_zmodem_mail.py` の結果からは判断できない。`tests/test_stage71_load.py` は実行時間を指定する混合負荷、`tests/test_rpm_link_web.py` は使い捨て環境の指定を要する。これら 3 本の直接起動は通常の試験定義に見当たらず、この照合では実行していない。
- `test-stage74` が局間連結、`test-stage74-scale` が規模と走査の試験で、実行するファイルが異なる。過去の `evidence/stage74/freebsd-final.log` 11～14 行には後者の実行記録がある。今回の変更後に同じ規模で動作したかは未確認。

### 解析保留箇所のコンパイラによる補足確認（2027-01-01）

`188cf91f` の調査で C-parse 18 件をファイル別に確認した。
`src/display_guides.def` 3 件、`src/display_resources.c` 2 件、同ヘッダー 1 件、
`src/messages.c` 10 件、同ヘッダー 2 件。いずれも表または列挙のマクロ展開箇所だった。
解析器の出力と合否の基準は維持し、Windows UCRT64 の GCC 16.2.0 で次を確認した。

- 実装 2 ファイルそれぞれに `-std=c11 -Wall -Wextra -Werror -Isrc -fanalyzer -c` を適用し診断なし。
  `-E -P` の展開結果では表示メッセージ 549 件（明示 16、共通定義 533）と列挙値が順に一致した。
  [台帳の反例試験](V079_BEHAVIOR.md)は明示したメッセージの順序変更も検出する。
- 内蔵文面の ID は英語の定義順で確定し、日英のテーブルはそれぞれ 515 件が ID 指定で対応する。
  手元の一時 C プログラムで `message_text` の 1,030 件を `test_i18n.py` が読んだ各原文と照合した。
  日本語の先頭 1 件だけを省き、残りを逆順にした一時コピーでは、欠落した 1 件だけが英語になった。
  標準リソースは変更していない。
- `test-display-template`、`test-display-catalog`、`test-ui-format` 相当の 3 本を個別ビルドして実行した。
  この確認には全 OS の条件分岐、外部言語ファイル全体の欠落、実通信での切替を含まない。

## 診断行と整形対象の照合（2027-01-01）

- `dae9196e` で検査と整形が同じ関数でファイル種別を決めるようにした。先頭 160 バイト内の先頭行を使う条件は維持した。固定版 `6b1cfc71` の 3,626 ファイルと `e45da9cd` の 4,188 ファイルで分類と行数を照合し、C・Python・Web の対象に変更がないことを確認した。
- `80644ea1` で Python の CR 単独改行も Ruff と同じ行として数える。LF のみで切り分けると、解析が途中で止まる場合と、異なる警告行を同じ空行として比較する場合があった。CRLF の CR は従来どおり比較に含める。C では構文木の LF に基づく行番号を維持した。行番号が 1 以上の整数でない場合や範囲外の場合は対象名を示して失敗する。
- Windows の Ruff 0.15.12 で、先頭 2 行の改行 3 種類ずつ、警告行の末尾 4 種類（改行なしを含む）、同じ未定義名を使う異なる 2 文の計 72 入力を比較した。変更前の行数誤り 40 件、範囲外の参照 24 件、変更を見逃した 8 組はいずれも変更後に 0 になった。これらの件数には重複がある。実際の固定版 18,949 件と候補 72 件では、整形指摘を除く診断の識別値が変更前後で一致した。
- 品質検査 18 件、整形 5 件、Web 整形 3 件、API 文書 18 件が成功した。既存の集計基準や CI の対象は変更していない。

### 追加 API 関連のコンパイル結果（2027-01-01）

Windows UCRT64 の GCC 16.2.0 で `-std=c11 -Wall -Wextra -Werror -Isrc` と
`-fanalyzer` または `-O2` を使い、次の 25 ファイルをそれぞれ個別にコンパイルした。いずれも診断はなかった。

- [追加 API](V079_MEMBER_API.md) 19 ヘッダーのうち、同名の実装があるものから POSIX の SQLite 実装を除いた 14 本、さらに `session_policy_core.c`、`download.c`、`connector_protocol.c`。この 17 本は `4ab65798` と `e45da9cd` のソースを別のディレクトリに展開し、最適化したオブジェクトの SHA-256 がすべて一致した。
- 同じ範囲で変更した C の試験のうち、バッチ、接続、コネクタ、表示、一覧、メール、端末ポリシー、巡回の 8 本。Solaris 専用の 2 本と POSIX の同期を使う `test_storage_init_failure.c` はこの 8 本には含まない。

この結果は特定のコンパイラと引数によるもので、OS 固有の条件分岐やリンク後の動作を保証しない。

## 79-13/15 品質記録の改行と失敗時の出力（2027-01-01）

- `fda380d7` で集計と動作比較の JSON に共通の書き出しを使い、改行を CSV と同じ LF にした。`revisions.txt` も LF にした。集計の UTF-8 表記とキー順、動作比較の文字エスケープと出力順、ファイル末尾の改行は維持した。
- `be01bf98` の試験で集計のキー順と非 ASCII 文字、比較失敗時の例外伝播と `matched=false`、値の中の改行の保存をバイト単位で確認した。失敗時の出力試験は Windows で変更前に CRLF 差を検出し、変更後に成功した。品質 20、整形 5、Web 整形 3、API 文書 18 件が成功した。
- [Hosted の品質検査](https://github.com/matsuotakeshi/liner-notes/actions/runs/53044122814/job/164250573546) の対象は PR 先端 `e45da9cd`、統合候補 `09840701`。成果物 `18363135158` の SHA-256 を照合し、基準版・比較用コピー・候補の各 `warnings.csv`、`format.csv`、`counts.json` を Windows と比較した。`6ea38383` では JSON 3 ファイルに改行差があり、`be01bf98` では 9 ファイルすべてがバイト単位で一致した。識別用の SHA は各実行の値で確認した。
- 同じ成果物で比較ドライバーのハッシュ、固定版・統合候補の識別子、観測 223 件の名前とハッシュの一致を再確認した。`behavior.json` の内容を Windows で再出力してもバイト列は変わらなかった。Windows で端末操作 223 件を再実行したという意味ではない。
