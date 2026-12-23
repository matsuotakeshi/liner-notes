# チャット・個別トーク・Gather・一行会議

## チャット

`CHAT` で共用チャットへ入ります。会員限定です。UTF-8の1発言は512バイト、連投間隔は0.5秒です。入室時はメモリ内の直近20件を表示します。ログ保存が有効なら、全員退出時も公開発言だけを履歴に残し、再起動時は保存ログから直近の公開発言を読み戻します。保存を無効にした場合は、全員退出または終了で履歴が消えます。`/QUIT` はチャット退出ではなく接続終了です。入退室や個別トークは永続ログの保存対象ではありません。公開発言の保存に失敗した場合、その発言は配信しません。

`//` / `/LEAVE` で退出、`/SAY 文章` で命令に似た文をそのまま発言します。Wは室外も含む接続者、`#` は時刻・接続時間・人数・本人集計、DはSYSOP呼び出し、`\` または二重バッククォートは接続者メモです。Tは一言トーク後に元画面へ戻り、`/TALK` は継続会話、`//` でチャットへ戻ります。

RTBBSの一言トークで相手が切断し、同じ番号に別の人が接続しても、その人には届きません。宛先のエラーが出たら、相手を確認してから指定し直してください。書いた内容が共用チャットへ自動で流れることはありません。

If a connection number is reassigned during a one-shot TALK, RTBBS does not deliver your message to the new occupant or post it in public chat. Check the recipient before selecting a new target.

RTBBS風の端末メニューでは、チャットの通知後にプロンプトが出ると入力途中の行も再表示します。
再表示だけで発言が送信されることはありません。パスワード入力、バイナリ転送、Doorの実行中はこの再表示を行いません。

In the RTBBS terminal menu, the prompt after a chat notice can redisplay a partially typed
line. The line stays unsent. Password entry, binary transfers and Door sessions suppress this redraw.

## 個別トークと接続者

MMM・MASHでも、宛先を選んだ後で相手が切断すると、同じ番号に接続した別の人には届きません。送れなかった個別メッセージが公開発言に変わることもありません。

In MMM and MASH, a private message cannot go to someone who takes over the selected line after a disconnect. Failed private messages stay private.

主画面からも `ONLINE`、`TALK` を使えます。接続番号で相手を指定し、その接続だけに送ります。同じ会員が複数接続している場合も混同しないでください。相手が編集中・転送中など受信できない状態では拒否されます。

RTBBSの主画面から `TALK` を宛先なしで始めると、相手を選ぶ画面になります。共用チャットに入ると、それまでの個別トークの返信先は解除されます。

In RTBBS, enter `TALK` without a connection number at the main menu to select a recipient. Entering the shared chat room clears the previous private reply target.

RTBBSで相手が切断したときは、接続番号が同じでも以前の宛先には送れません。接続者一覧で相手を確認し、もう一度 `/TALK 接続番号` で指定してください。チャット内の個別トークを `//` で終了すると共用チャットに戻り、その後の通常発言は公開されます。

`/TALK OFF` で個別トークの受信を停止します。設定は同じ会員のほかの接続にも反映され、再接続後も有効です。受信を再開するには `/TALK ON` を入力してください。

RTBBSのチャットで受信設定やミュートを変更するときは、コマンドを大文字で入力します。コマンドの書き方を相手に伝える場合は、たとえば `/SAY /TALK OFF` と入力すると、受信設定を変えずに `/TALK OFF` と発言できます。個別トーク中は指定した相手に、共用チャット中は参加者に届きます。

`/MUTE ログイン名`、`/UNMUTE ログイン名`、`/MUTES` で最大32人を管理します。ミュートは私信と共通発言を非表示にしますが、入退室は表示します。`/REPLY` は直近の私信相手へ返信します。個別トークの本文を共通チャットログへ記録しません。保存して後で読む連絡には会員間メールを使います。

相手が接続していなくても、登録されたログイン名を指定できます。同じ相手をもう一度指定しても、使用枠は増えません。

Use the registered login name even when the member is offline. Muting the
same name again does not consume another slot.

チャットの受信設定とミュートの変更は、メールの通知設定には影響しません。

Chat reception and mute settings leave mail notifications unchanged.

同じ相手をもう一度ミュートしても、人数は増えません。32人に達したときは、別の相手を追加する前に不要なミュートを解除してください。メールの新着通知は別に設定できます。

Muting the same member twice uses one slot. At the 32-member limit, unmute someone before adding another member. Mail notifications are a separate setting.

`MEMO 一言` で接続者一覧用のメモ、`CALL` でSYSOP呼び出しです。CALLの再呼び出し間隔は30秒で、チャット機能が無効な場合は利用できません。管理者不在時の返答を保証する機能ではありません。

## Gather伝言板

`GATHER` は古い伝言から読んで、その後に宛先を指定しない伝言を書きます。閲覧だけなら `GATHER READ` です。ログイン会員が使います。

1行70 Unicode文字・最大10行。`//` で保存、10行目で自動保存、`/CANCEL` で書かずに終了します。一覧の継続待ちで `//` またはQを押すと残りを省略して入力へ進みます。閲覧専用ではそのまま終了します。

入力せずに `//` を押すと投稿せず終了します。空行は1行に数えます。Qと `+` は閲覧中の操作ですが、本文入力中はそのまま文字として記録します。閲覧専用は末尾まで読むと通常のコマンド入力へ戻ります。

既定は直近16件を保持し、再接続後も読めます。設置者の `--gather-count` で変更でき、0はGather無効です。個人宛ての非公開連絡ではありません。保持対象の伝言を古い順に表示し、投稿者の現在のログイン名とハンドルを添えます。保持件数の設定は表示対象を決めるもので、保存ファイルの物理的な容量回収とは別です。

## 一行会議

一行会議とTOPICには投稿時のハンドルが発言と一緒に保存されます。ハンドルが空の場合や、80バイトを超えるなど表示に使えない場合はログイン名が記録されます。あとでハンドルを変更しても、過去の発言の表示名は変わりません。

一行会議は番号付きの部屋に発言を保存します。会員はMMM風・MASH風・RTBBS風・WebUIから同じ部屋を利用でき、既読位置は会員と部屋ごとに保存されます。接続中に受信した個別トークとチャットはそれぞれ従来の経路で扱われます。

MMM風UIとMASH風UIは `talk` で部屋を一覧し、番号で入室します。部屋で通常の1行を入力すると投稿します。`/r` は履歴、`/n` は部屋の未読巡回、`/l` は部屋一覧へ戻る、`/q` は終了です。主メニューの `talk -n` は部屋一覧を挟まず全室の未読を連続表示します。表示を終えた後、`a`（入室中は `/a`）で表示分までを既読にします。確認せず退出・切断した場合は、次回の巡回にも表示されます。

一覧の続きは部屋一覧で `more`、入室後の履歴では `/more` で表示します。未読巡回では自動で次のページへ進みます。最後のページに発言がなくても、直前までに表示した未読分は既読確認の対象に残ります。

In MMM and MASH, use `more` for the next page of rooms and `/more` for the next page of history in the current room. An unread scan advances automatically. An empty final page still lets you acknowledge the unread lines already shown.

RTBBS風UIは `LINECONF` で部屋一覧、`LINECONF HISTORY 部屋` で履歴、`LINECONF POST 部屋 本文` で発言します。`LINECONF NEW [部屋]` で未読、`LINECONF POSITION 部屋` で本人の既読位置、`LINECONF SEEN 部屋 発言番号` で指定番号までを既読にします。NEWとSEENは部屋0で全室を対象にできます。履歴や未読の結果に `NEXT` があれば、その値をコマンドの末尾に渡すと続きを取得できます。

会員は部屋1から利用できます。管理者は `LINECONF CREATE 部屋番号 題名` で追加できます。発言はUTF-8の1行で最大512バイトです。

RTBBS風UIの `TOPIC` は未読の伝言をページ単位で表示し、そのページの最後の伝言まで既読にします。既読位置を動かさずに履歴を確認するときは `TOPIC ALL` を使います。

WANI-BBS・NET-COCK・VS風UIでも、`TOPIC` は未読、`TOPIC ALL` は履歴を表示します。
続きがある場合は `TOPIC MORE` を使います。未読一覧からは未読の続き、履歴からは履歴の続きが開きます。伝言の投稿・削除や既読の応答を受けても、直前の一覧の続きは保持されます。本文はUTF-8で最大512バイトです。
WANI-BBS風UIでは投稿に `topic -w 本文`、自分の伝言の削除に `topic -d 番号` と小文字のオプションを使います。
NET-COCK・VS風UIでは `TOPIC -W 本文`、`TOPIC -D 番号` です。

NET-COCKとVSでは、半角英字の大文字と小文字を区別せずに `TOPIC more` などを入力できます。投稿本文の大文字と小文字はそのまま残ります。続きがない場合は、NET-COCKでは使い方、VSでは入力エラーを表示します。

In NET-COCK and VS, TOPIC accepts uppercase and lowercase ASCII commands and preserves the case of posted text. If no page follows, `TOPIC MORE` shows usage in NET-COCK and an input error in VS.

一行会議とTOPIC伝言板の既読位置は別々に保存されます。同じ発言番号でも、一行会議で既読にしただけではTOPICの未読は消えません。再ログイン後もこの区別は維持されます。

## 管理とログ

管理者のチャット内 `/KICK ログイン名` はそのチャット接続を終了します。同じ会員が複数の端末でチャットに参加している場合、入室待ちを含めて対象となります。その会員が掲示板を読んでいるだけの別の接続は維持されます。全接続の強制切断はCONNECTIONSとDISCONNECTを使います。ログ保存先・保持方法は[運用管理](operations.md)を参照してください。Webでは会話欄の上に補助操作の結果を表示します。
