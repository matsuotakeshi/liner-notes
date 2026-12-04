# Board discovery and unread navigation

Baseline: main `4e1b5e7c557146e7c4c61613d9d0275ffca33ced` (PR #68).
This LN-23/24 slice moves BOARDS and NEXTBOARD selection/counting out of the
command adapter. It does not change the catalog format, article storage, wire
commands or UI profiles. Board selection/password entry remains in its existing
session/worker path at this baseline. The subsequent
[board entry and information extraction](BOARD_ENTRY.md) moves their access
decisions into Core while leaving password input and session state in the adapter.

## API and ownership

`article_boards(actor, start, children_only, out)` returns an owned page of up to
eight ArticleBoardRow values. Each row has ID, parent, depth, title, write
capability, unread count and a separate unread_known flag. start=0 means board 1;
next=0 means end, otherwise next is an inclusive catalog cursor. Catalog order,
including configured placement and hierarchy, is retained rather than ID order.

children_only retains the menu-node adapter's direct-child filter: its root is
the normalized start board. It is not a new independent subtree/pagination
contract. Ordinary BOARDS continuation uses next as the next start without this
filter. No recursive descent semantics or new command are introduced.

`article_next_board(actor, current, out)` requires membership and returns an
owned board row, or id=0 if no other accessible board has unread articles. It
starts after current, wraps to board 1 and stops on returning to current.
The caller retains the selected board on an empty result. Core does not select
a session board or acknowledge any article as read.

All pointers are borrowed for one synchronous call and inputs must not alias
outputs. The existing single-owner board worker serializes catalog, identity,
read-state and article access. These APIs are not a concurrent repository or
an authentication endpoint. Session identity and password grants are trusted
inputs, never caller-supplied visibility or administrator flags.

## Authorization and failure handling

Every request rechecks store health, member epoch/suspension and current catalog
ACL/password grants. Guests may list visible boards but do not read member seen
state. A visible, password-locked board can retain its title/write capability,
as before, but unread_known is false. NEXTBOARD skips unreadable boards entirely.
SIGOP write capability remains whatever catalog_write authorizes; it does not
make unread counts available without catalog_read.

Only readable, effectively visible articles contribute to unread counts. Hidden
ancestors and withdrawals are handled by the existing repository visibility
boundary. No body is loaded, no journal is written and no read mark changes.
Counts use catalog-sized scratch arrays and a metadata pass, preserving the
existing O(article count) scan rather than claiming a new indexing optimization.

Malformed article board IDs, failed metadata/visibility/seen-state reads,
out-of-range/missing catalog cursors and repeated catalog traversal IDs fail
closed. Errors erase the entire page/row, including partial results. Catalog
depth/parent consistency and order remain owned by the catalog loader; Core
also bounds returned parent/depth metadata and validates traversal results.
The per-call password context is cleared before returning.

## Adapter and validation

board.c keeps BOARDS/END NEXT, indentation, write=yes/no, unread=- versus zero,
BOARD and NEXTBOARD NONE text responses and session board changes. It no longer
enumerates articles or computes unread counts for these commands. Existing
error strings are reused for storage and revoked-access failures.

Local UCRT GCC C11 with -Wall -Wextra -Werror passes all eleven article Core
groups. New direct cases cover catalog order, eight-row continuation, child
filtering, owned titles, guest/locked/private boards, unseen counts, wrap/end,
revoked identity/grants, broken stores, bad IDs/cycles and result erasure after
partial output. Body/read-mark/write absence is asserted.

test_catalog.py adds actual command regressions for private-board exclusion,
NEXTBOARD wrap/order, guest refusal and unchanged read counts. Python syntax
passes locally; real socket execution and OS regression use existing hosted
PR CI and trusted-main native CI. No local full runtime result is claimed.

Reviewed docs/manual/boards.md, article-search.md and Japanese/English read and
unread HELP. Public operation remains unchanged, so those descriptions are
retained. CHANGELOG and this contract record the refactor; source-lock updates
only the three reviewed implementation source/header digests. Canonical manual
generation, links, search and offline parity remain required.

## 2026-12-04の端末一覧ポリシー

### 表示方針

ボードの配置と、ボード内の記事・返信の表示は別に扱う。例えばKTBBSではボード一覧と記事一覧がともに平面であり、BIG-ModelではSIGの階層の中で各ボードの記事を平面に表示する。

| UI | 通常の一覧 | 子ボードと復帰 | 分類根拠 |
| --- | --- | --- | --- |
| RTBBS | 平面。B／BOARDS、+ で続き | 表示のボードIDで直接選択。MENUノードを選んだ場合の振り分けは従来どおり | [現行RTBBS仕様](RTBBS_UI_ADAPTER.md) と通常一覧の安定ID選択を採用。MENUノードはLiner Notesのカタログ機能 |
| MMM | 階層。2／notes | 親の 3、. で上位 | [MMM仕様](MMM_UI.md) に記録した原典の階層メニューとノート操作 |
| MASH | 階層。bbs／map | 親の 3、. で上位 | [MASH仕様](MASH_UI.md) の原典局のボード入口とマップ。任意深度の木と親の 3 はLiner Notesでの表示・操作 |
| KTBBS | 平面。R → ?、L で続き | 表示された永続IDで直接選択。互換用の B は直下を表示し、0 で戻る | [KTBBS 6.21A](KTBBS_UI.md) の標準マニュアルではボード番号・ラベルで選択。追加階層ユニットは標準仕様から分け、B は共通階層への拡張として維持 |
| BIG-Model | 階層。B からSIG | 親の B、0 で上位 | [原典・互換版調査](BIG_MODEL_REFERENCE.md) のSIGと下位選択 |
| WANI-BBS | 階層。b／cd /board | 親で小文字 b、cd .. で上位 | [WANI-BBS資料](WANI_BBS_REFERENCE.md) の仮想ディレクトリ型操作。マルチノーツはボード内の別の表示方式 |
| NET-COCK | 階層。BREAD | ルートで表示文字、グループ内で GROUP 行番号、読書画面で GROUP。一覧の 0 で上位 | [原典調査](NET_COCK_REFERENCE.md) のグループ選択。再帰的な下位グループは共通階層への対応 |
| VS | 階層。B からメッセージツリー | 親の *、. で上位 | [VS原典調査](VS_REFERENCE.md) のメッセージツリーとボードの区別 |
| 絵理香K版風 | 階層。1／BM でボード・フォーラム | 親の SUB で下位、BX で親の記事。MA は可視マップ | [絵理香K版資料](ERIKA_K_REFERENCE.md) の Ver1.93 のフォーラムと BJ を参照 |
| WebUI | 全可視ボードをパス表記で表示 | 項目を直接選択 | 既存のWebコネクタからページを読み、取得済みの可視ボード名でパスを構成 |

### Coreとの境界

- 共通Article Coreの端末一覧は、カタログ順の平面取得と指定階層の取得を分ける。階層取得では全カタログの可視性を1回の一覧要求で照合し、表示行と直下の子ボード情報を返す。端末UIは取得方法と表示だけを決める。
- 閲覧ACLは通常、親から継承される。SIGOPの委任によって直上が不可視だが本人には可視のボードは、親の情報を含めずに最上位へ表示する。公開タイトルに共通パスワードがあるボードは従来どおり表示し、実際の入室時に解除を求める。ACLで非公開の子は目印の計算に含めない。
- 表示番号を使うUIはページに表示した永続IDを保持する。カタログの変更をまたいだ操作でも、そのIDの入室可否はCoreが再検査する。続きはカタログ順のカーソルで、カタログが更新されたときは一覧の再表示で新しい順序を取得する。RTBBSは既存の永続IDと未読表示を使い、端末での字下げを省く。
- BBS間連結ボードは通常ボードと同じカタログとACLを通る。RAWとWebのレスポンス、記事・ボードの保存関係、既読と巡回の設定は従来のAPIと保存方式を使う。

### 検証

`make test-article-core` に可視フラグ、委任ボード、階層・平面の取得、ページ境界、認証失効の検証を含める。`make test-board-reachability` は隔離SQLite上で、8端末UIの実接続、子・孫、同名、ACL変更、連結許可ボード、再起動、RAWの表示を確認する。連結先は設定しない。同じ試験でWebコネクタの構造化一覧・権限拒否・共有ボード内の本文取得、日本語40桁のMASH、UI切替後の再選択も確認する。ブラウザーのパス表示は既存のWeb試験の対象である。

ローカル検証では、MSYS2ビルドとループバック接続で8端末UI、RAW・Webコネクタ、新しい一連の操作が成功した。既存のRTBBS、MMM、MASH、VS、Catalog／Board Topologyの実接続試験、Article Core、Session境界、統合マニュアルの生成・照合も成功した。GitHub Hosted／Native CIとブラウザーの全体試験はこの時点では未実施。
