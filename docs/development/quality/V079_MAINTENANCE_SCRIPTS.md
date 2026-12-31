# v0.79 maintenance and distribution scripts

## 統合マニュアルの生成手順（2026-12-31）

- 公開 ID の検査、出力先の用意、共通 HTML の組み立て、本文と目次、英語案内、検索用データ、旧 URL の転送、書籍情報とハッシュの出力を分離した。既存の出力先を拒否する順序を維持し、公開対象、本文、版、書庫作成の手順には手を加えていない。
- 変更前の 18304ee1 と展開後の build の構文が一致した。既存ディレクトリ、ID 重複、不正 ID、対象 Markdown との不一致の4条件で従来どおり生成前に拒否した。
- Windows で同じ出力名 out を使い、345ファイルを含む ZIP の SHA-256 は前後とも `650a2a19d211b551fb06cba1c9ed67b15263bbb7111567afdfa0fcac96d6315d`、bundle-hashes.json は `ea39340bc60cdef1db2aa2f22339e4fc01d79d0f77788974c663dcf4e27f1a5b`。ZIP は生成時に全ファイルを読み戻して照合した。
