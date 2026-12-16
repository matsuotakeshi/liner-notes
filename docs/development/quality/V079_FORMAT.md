# v0.79 工程C　C・Pythonの機械整形

79-02・79-13 のうち、[工程A](V079_BASELINE.md) でバージョンを固定した
clang-format 21.1.8 と Ruff 0.15.12、[Web整形手順](V079_WEB_FORMAT.md) の範囲。出発点は工程Bの
`385b3027c3b6aa7ce465a67371741cb1ca3bd47b`。
一括整形の前提を整える変更と、実際に一括整形を行う変更は別々にレビューする。

## 準備

[工程Bの環境](V079_BEHAVIOR.md) と同じ仮想環境を指定する。
整形には Node.js 22.13 以降の22系または24系を用意する。通常ビルド、起動、インストールでは追加ツールを要求しない。

```sh
npm ci --prefix scripts/quality/web --ignore-scripts
make quality-baseline PYTHON=/tmp/ln-quality/bin/python
make format-check PYTHON=/tmp/ln-quality/bin/python
```

`format-check` は読み取り専用。未整形のファイルを列挙して非ゼロで終了する。
適用時だけ、作業ツリーがクリーンであることを確認して次を実行する。

```sh
make format PYTHON=/tmp/ln-quality/bin/python
make format-check PYTHON=/tmp/ln-quality/bin/python
git diff --check
make quality-baseline PYTHON=/tmp/ln-quality/bin/python
make behavior-check PYTHON=/tmp/ln-quality/bin/python
```

- `git ls-files` と `scripts/quality/scope.py` から、C、ヘッダー、手書きの
  .inc・.def、Python、Pythonの実行スクリプトを抽出する。
  第三者配布物、生成済みフィールド定義、翻訳・表示資源、保存済みの証跡を変更しない。
- 展開先は一時領域。2回整形して同一バイト列になること、Python の構文木、
  C の字句列、プリプロセッサ行の区切りと関数形式マクロを照合する。
  書き出し前に対象の変更やリンクを検査する。Git のステージングは行わない。
- この照合では条件付きコンパイル、文字列化、OSごとの実行結果まで保証できない。
  手元の差分確認、PRのコンパイル・実通信、統合後の Native CI を別に行う。
  マニュアルが参照している入力のハッシュは照合の上、整形だけのコミットと分けて記録する。
  PR #314 の統合後に履歴上で確認した整形コミット `c90a6567495134833447f921f0dad420d38f8f32` だけを `.git-blame-ignore-revs` に登録した。マージ、検査修正、参照ハッシュの更新は除外しない。`git blame --ignore-revs-file .git-blame-ignore-revs -- src/doors.c` で利用できる。
- JavaScript・HTML・CSS は DOM と空白の確認を含む別の整形単位で扱う。
  シェル、Make、CI設定などの検査も本コマンドの合格件数に含めない。

## 比較基準と警告

固定SHAの `baseline.json` は変更しない。Ruff が構文エラーを出していた
`tests/test_web_blocks.py` と `webui/app.py` の各1行は、セミコロンに続く
`match` 代入の前で改行し、構文木の一致を確認した。
解析が通った結果、従来見えなかった E401 が1件、E731 が2件見えるようになった。
3件とも元のコードにある。警告の修正は構造変更時に追跡する。

従来の警告照合には行のハッシュが含まれるため、空白と改行の変更でも指摘が増える。
`make quality-baseline` は元の基準値を再現後、固定SHAのコピーにも上記2行の改行を適用し、
整形済みの対象だけ同じツールを通した比較元を生成する。
各パスに対して比較元は1つ。候補側を正解として登録せず、ファイル・規則・メッセージ・
行ハッシュ・重複数の照合を保つ。異なる違反への入れ替わりと同じ違反の増加を試験する。
`build/quality/` の baseline は元の基準、comparison は判定用の基準、
candidate は審査対象、format-reference.csv は比較元の選択、new.csv は新規指摘を示す。

## 事前試行

Windows の隔離コピーで C 系364件、Python 478件を対象に実行した。
差分は355件と466件。2回目は差分ゼロ。表示資源台帳、セッション境界12件、SSHの
ソース検査3件、生成定義と積み残し台帳86件を再確認した。
80行を超える関数は68件から166件、1,000行を超えるファイルは11件から28件に増えた。
関数総数3,167、波括弧の検討箇所7,989、深さ3を超える関数106件は不変。
分割・命名・警告対応は工程Dで別に判断する。
