# v0.79 保管庫のパス境界と内部 API の契約検査

## 保管庫のパスを組み立てる前に長さを判定する

基準は #371 統合後の `fff1b383019c0e1875c1d75d494e225530861034`。
[Native CI の Solaris](https://github.com/matsuotakeshi/liner-notes/actions/runs/53303852043/job/165075651469)
と [openSUSE i586](https://github.com/matsuotakeshi/liner-notes/actions/runs/53303852043/job/165075651427)
ではともに、長すぎるルートを渡す拒否試験のコンパイル時に
`vault_paths.h` の `/index.dat` で GCC が切り詰めを検出した。
従来の実装は書き込み後に戻り値で拒否していた。

索引名と、番号を整形した本体・部分ファイル名について、終端を含めて収まる場合だけ
呼び出し元のバッファへコピーする。最小8桁のゼロ埋め、既存の拡張子、
容量、採番制限は維持する。呼び出し側は従来どおり戻り値を確認する。
`tests/test_vault_scan.c` に収まる最大長と1バイト超過の対を5種類追加した。
1バイト超過時には出力全体が変更されないことも検査する。

Windows UCRT64 の GCC 16.2.0 で変更前のコンパイルエラーと、新しい出力保持試験の
失敗をそれぞれ確認した。変更後は C11、`-O2 -g -Wall -Wextra -Werror` と、
これに `-Wformat-truncation=2` を加えた条件で各5回成功した。
別の一時試験でルート長0～4111バイトと6種類の末尾を組み合わせ、`-O0`、
`-O2`、`-O3` の各24,672件で成否・出力内容を照合した。
Solaris と openSUSE i586 の再試験は main への統合後に行う。

## 内部 API の登録と検査

`scripts/quality/test_api_docs.py` で必須ヘッダーを機能別に照合し、
重複、個別ページの生成、会員 API との独立性を個別に検査する。
各ヘッダーの登録前に必須リストの検査が失敗することを確認した。
`python scripts/quality/api_docs.py --extra-headers` で Doxygen の HTML と XML を検証する。

- `worker_thread.h` の7関数でスレッド開始、同期、待機、終了と OS ごとの入口を確認した。
  UCRT64 で `test_worker_start` と `test_worker_lifecycle` の通常・idle 経路を検証した。
- `db_index.h` の39関数で作業用 SQLite 索引の寿命、文の再利用、束縛値、
  失敗時の巻き戻しを確認した。構造体の連名宣言2組を個別に文書化した。
  変更前後で `test_db_search.c` の8ケースを実行し、同じコンパイル条件で
  オブジェクトファイルの一致も確認した。

- `doors.h` の12関数について、起動失敗時のエラー、PTY 出力バッファの借用期間、
  終了後の回収とハンドル所有権を `doors.c`、`door_isolation.inc`、
  `runtime_door.c` と照合した。変更前後の宣言を同じ翻訳単位でコンパイルし、
  Windows で未対応の起動や隔離設定が失敗することを一時試験で確認した。
  実際の PTY 起動・隔離・回収は POSIX 環境での確認が必要。
