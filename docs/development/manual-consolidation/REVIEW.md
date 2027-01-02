# 統合マニュアルの確認記録

対象は安定版0.74、基準コードは `83c37679cc88abdf5d264ac044734f66f0a9a793`。文書改訂日は2026-11-05です。アプリの新バージョンではありません。

## 調査と分類

- 旧ルート文書86件・641見出しを棚卸しし、原文を `docs/development/archive/0.74/` に保存。基準コミットとのバイト一致を確認。
- ports内の説明2件も確認。READMEは導入先への案内、files/PORTS.mdは旧ルートPORTS.mdの重複説明として分類。
- 日本語・英語の実行時HELP各21件を確認。コマンド入口、権限、設定は実装・サンプル・正式リリースの説明と照合。
- 現行の操作・仕様は7章41ページへ統合。旧値、旧制限、開発環境固有パス、過去の試験件数・修正途中の手順は一般向け説明から除外。
- 旧版の記録は原本アーカイブと既存evidenceへ保存。変更の要点はCHANGELOGへ集約。

各ページの根拠は `docs/manual/manifest.json` のsources、確認した実装・設定の指紋はsource-lock.json。文書単位は[MAPPING.md](MAPPING.md)、見出し単位はinventory.json、公開から外す記録は[EXCLUDED.md](EXCLUDED.md)を参照してください。対応表は情報の所在を示すもので、原文の全文を現行説明として転載するものではありません。

## 照合で修正した主な説明

| 項目 | 現行説明 | 主な根拠 |
|---|---|---|
| 記事取り消し・題名 | 本人・全体管理者・継承した担当SIGOP。題名変更は投稿権限も必要 | src/board.c、src/catalog.c |
| 共通バッファ | 閲覧本文の取り込みを投稿開始と分離 | src/session.c |
| 下書き | 記事/SAVEは編集を継続、メール/SAVEは終了。記事の保存コピーは投稿・取消でも自動削除しない | src/session.c |
| ログアウト | LOGOUTはゲストへ戻る。主画面O/Qは確認して切断、QUITは確認なし | src/session.c |
| 新着巡回 | CHECKMODE AUTO/MANUAL、範囲別チェックポイント、完了前の取消では更新しない | src/session.c |
| トーク・チャット | /TALK OFF/ON、チャット退出は // または /LEAVE。/QUITは切断 | src/session.c、src/chat.c |
| 上限 | 累計件数・物理容量・実行時縮小上限を区別。0の意味は設定ごとに異なる | src/runtime_limit_config.c、src/runtime_limits.h、src/vault.h、設定サンプル |
| 保存 | schema 3も全保存領域を単一テーブルへ正規化した構成ではない。ファイル実体等は外部 | src/storage_sqlite.c、管理スクリプト |
| 転送 | 無通信タイムアウト・登録完了照合・バッチ個別完了・retained中断データを区別 | 転送スクリプト、src/runtime.c |
| 閲覧ログ | 掲示板側の保持0は記録停止、保管庫履歴の0は無制限 | src/catalog.c、保管庫設定処理 |
| Door端末サイズ | 現行の20〜240列・5〜100行を記載。特定ゲームの検証値を全体仕様にしない | src/doors.c、src/runtime.c |
| 導入 | 本体とWebの利用者・待受・設定優先順位・権限・更新前退避を明記 | ports/rc.d、Linuxインストーラー |

実行時HELPのcontent/settings/unread（日本語・英語、計6ファイル）にも、上記の古い要約と重複説明の訂正を行いました。機能・設定・DB形式は変更していません。既存の0.74リリース資産や稼働中サーバー内のHELPは書き換えていません。

## 公開・検索・旧URL

公開原稿はmanifestの許可リストだけです。ルートMarkdownや開発アーカイブを探索して公開する処理はありません。追加原稿のmanifest未登録、根拠ソース変更、原本アーカイブ破損、内部リンク切れを検査します。

旧文書86件に対し、HTML/Markdownの172 URLを維持。旧見出し622件は移行先を記録しました。細かな旧見出しは対応機能ページの先頭へ案内する場合があり、すべてが同名見出しへ移るわけではありません。HTMLは静的移転ページ（noindex/canonical付き）、Markdownは移転案内。必要な設置先にはMarkdown用の任意のApache 301設定を添えます。

検索は現行本文210節だけ、サイトマップはトップ等4 URLと本文41ページだけです。オフラインHTMLも同じ検索データを使い、ネットワークのfetchを要求しません。Markdown原本と生成本文、サイトとオフライン版のバイト一致を検査します。

## 検証の範囲

生成・リンク・旧URL・原本保存・検索ロジック・ZIP・ローカルHTTP配信を検査します。数値と結果は併置したvalidation JSONに記録します。ブラウザーの目視検査はツールのURL判定失敗で中断しており、完了と扱いません。設置先のHTTPS・Apache・キャッシュ・実URLは手動アップロード後に確認します。

今回、BBSの実行プログラム・設定サンプル・DB構造は変更していないため、アプリ全機能の実機回帰試験を再実行したとは報告しません。既存の検証記録と今回の文書検査を混同しません。

## Debian・Ubuntu検証先の追加

接続とLinux導入の章を `CI_CD.md`、`ci/native_ci.py`、`ci/native_remote.py`、`ci/native_ssh.py`、`.github/workflows/embedded-ssh-native.yml` と照合しました。Debian 13を定常CIに維持し、Debian 12とUbuntuを手動のソースビルド・内蔵SSH受入試験で選択できることを記載しました。Debian 13用DEBの他OSへの適用は未検証です。

`CI_CD.md` の公開済みタグ向け Solaris 試験と FreeBSD テスト専用テンプレート準備を、Solaris・FreeBSD の導入章と照合しました。変更は配備用の証跡収集に限られ、利用者の導入手順・検証済み範囲・パッケージの互換性は変わりません。
