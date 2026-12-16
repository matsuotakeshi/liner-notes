# v0.79 工程C　Web整形と表示確認

## 対象と再現手順

準備の起点は #314 統合後の `f0e3a5de482c7675a3dd634a50a335aa8e50a005`。
[共通手順](V079_FORMAT.md) に従って Python の開発用環境を用意する。
Node.js は 22.13 以上の22系または24系、依存は `scripts/quality/web/package-lock.json` の版を使用する。
通常のビルド・配布・サービス起動に Node.js と npm パッケージを要求しない。

```sh
npm ci --prefix scripts/quality/web --ignore-scripts
python3 -B scripts/quality/test_web_format.py
make format-check PYTHON=/tmp/ln-quality/bin/python
```

未整形のファイルがあれば検査は失敗する（Python 側は終了値1、GNU make は終了値2）。作業ツリーがクリーンであることを確認し、
専用ブランチで `make format` を実行する。同じ環境で `make format-check` と `git diff --check` を実行する。
一括整形、照合記録、構造変更を分ける。マニュアルの参照対象に変更があれば、差分を審査して
`docs/development/manual-consolidation/source-lock.json` の該当項目だけを別コミットで更新する。

| 対象 | 初回整形範囲 |
|---|---|
| Web UI | app.js、reports-ui.js、terminal-ui.js、style.css、index.html、components.html |
| マニュアル | manual.js、manual.css、style.css、検索試験 test-search.cjs |
| ブラウザー試験 | 登録、掲示板の可視性、Web操作の3本の .cjs |
| 検査用コード | format.cjs と test.cjs にも同じ書式を適用。追加時点で整形済み |

対象は追跡ファイルと `scope.py` の分類から毎回決める。第三者配布の xterm.js、xterm-fit.js、
xterm.css は依存更新時に再確認する。証跡、翻訳、生成済みの検索インデックスは書き換えない。

## 内容の照合

- Prettier 3.10.3 を2回適用し出力を照合する。埋め込み言語の自動変換は無効。
  HTML は strict で空白を扱う。objectWrap は collapse に固定する。
  既定のままでは Web 操作試験で2回目にも改行が変わった。
- JavaScript は Espree の構文木で比較する。文字列の値とテンプレートの生文字列、
  コメント、式や引数の順序を保つ。ESLint 10 の重複引数・キー・case、定数再代入、
  finally 内の危険な制御移動、非同期 Promise executor の6規則を検査する。
- CSS は CSS Tree の解析結果を再直列化し、属性値の引用符と小数の先頭ゼロを正規化して比較する。
  セレクターと宣言の順序を保持する。
- HTML は parse5 で template 内まで辿り、属性、テキストと要素を比較する。通常の字下げは
  正規化する。pre・textarea 等の空白は保つ。アプリの差し込み位置 `{{components}}` は1個。
  構文だけでは空白による描画差を検出しきれないため、実際の描画も比較する。
- 対象言語の欠落、出力ファイル集合の違い、整形器の異常終了、再整形の差分はエラー。
  すべての言語の照合が終わるまで追跡ファイルに出力しない。

## 表示試験

GitHub-hosted の Shared board visibility で既存の Playwright と Chromium を共用する。
手元で同じ試験を行う場合は開発用の別ディレクトリに Playwright 1.56.1 と対応 Chromium を用意し、
その node_modules を NODE_PATH に指定する。手元の Chrome を使う場合は
`PLAYWRIGHT_CHROMIUM_EXECUTABLE_PATH` に実行ファイルを指定する。

```sh
node scripts/quality/web/test.cjs
# 整形ブランチ上で、整形直前のコミットから生成し直したHTMLとCSSも照合する
node scripts/quality/web/test.cjs "$BEFORE_FORMAT_SHA"
```

引数なしでは現在の内容とメモリ上の整形結果を比較する。SHA 指定時はそのコミットからの
整形結果が現在のファイルと一致することも要求する。外部通信とページのスクリプト実行を遮断し、
実際のテンプレートを組み立てて比較する。端末用の領域と5種類のダイアログを
390、760、761、1280 px で表示し、マニュアルの見本を390、1280 px で比較する。
計26組の可視テキスト、各要素の位置と寸法、画面の PNG ハッシュを照合する。
同じ入力でも閉じるボタンの輪郭が揺れる環境があったため、比較用ブラウザーでは GPU を無効化する。
画像の一部を隠したり許容差を設けたりしない。初回の Windows / Chrome 159 では3回連続一致した。

この比較は静的なレイアウトを対象とする。実際の通信、認可、申請操作は既存のブラウザー統合試験、
マニュアル本体は生成・リンク・オフライン版・検索の各試験で確認する。
