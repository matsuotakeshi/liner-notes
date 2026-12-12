# Authentication and login bootstrap Core boundary

Base: `8705a904af68cc911a3b2987754d281bcc11157c` (PR #106 merge).
Grouped LN-23/24 increment: registration admission, credential verification,
application persistence and the authenticated session's initial snapshot.
This is not SSH, Door Broker, MMM implementation or completion of Core separation.
MMM remains deferred until the refactor, SSH, Broker and DB work; announce before
starting MMM.

## Responsibilities and trust

- `authentication_core.c/.h`: typed requests/results, storage-health precedence,
  registration mode, form validation before account creation, existing password
  verifier, application writes, pending/suspended refusal and login bootstrap.
- `authentication_form.c/.h`: existing `FIELD|value\n` request decoder. The Core
  receives ordered fields, not terminal commands. It validates typed callers too.
- `board.c`: trusted serialized worker entry, existing board-password grant
  context, repository health/unread callbacks and unchanged wire formatting.
- `members.c`, profile/application repositories and moderation remain the
  authoritative verifier, persistence and account-state implementations. Existing
  hashing, ID allocation, schema, suspension epochs and ACLs are unchanged.
- Session/transport still own password prompts, attempt pacing, connection limits,
  credential cleansing, delivery of login results, session registration and
  subsequent epoch checks. The Core is not a network authentication endpoint.

Calls must run synchronously on the existing account/board worker after its
policy context has been installed. Do not call this store-backed API concurrently
from a new SSH or Web thread. Results own all strings; repository pointers do not
escape. Input strings and form entries are borrowed until return, must not alias
the output, and must be cleansed by their owner. The legacy adapter also cleanses
its decoded application copy. No password, hash or form data is returned.

Only `AUTHENTICATED` yields a nonzero user and current epoch. That snapshot does
not bypass later ACL/epoch checks. Pending applications and reserved-account
errors may return the login name but have an empty authenticated session.
The result is cleared before each call, including failure after earlier success.

## Compatibility and deliberate limits

Health checks precede policy/form/credential work. Closed registration is checked
before invalid forms. The serialized form remains at most 8192 bytes with at most
320 bytes per value, even for fields accepting longer values in other editors.
Repeated fields retain order, empty values and additional `|` in values remain
valid. Unknown keys, missing line terminators and invalid profile values fail
before account creation. Login does not interpret registration forms.

Account creation and subsequent profile/note writes are still separate durable
operations. A later failed field write can leave a reserved account and earlier
fields. Output clearing does not roll them back, and callers must not blindly
retry REGISTER. This increment preserves the existing error and ID behavior;
transactional registration belongs to a separately reviewed persistence change.
Pending status is returned before suspension for a new application, as before.

Bootstrap copies existing preferences, chat identity/settings, moderation epoch,
mail notice settings, draft revisions, unread article/board totals and local-time
birthday result. The unread callback uses existing board ACL and effective article
visibility without acknowledging reads. Optional mail/menu lookup failures keep
the existing empty-notice/standard-menu behavior; they are not newly treated as
credential failures. The full unread scan is preserved, not a performance change.

## Verification

- `make test-authentication-core`: real Core/decoder with repository doubles;
  health ordering, rejection, typed/wire form boundaries, pending registration,
  partial writes, bootstrap/defaults and cleared failure results (six groups).
- `python3 tests/test_authentication_core.py ./runtime`: real sockets and password
  verifier in journal and authoritative SQLite modes; wrong password, unknown
  login, pending/approved/suspended accounts, explicit admin bootstrap, preferences,
  article persistence, restart and closed registration without ID consumption.
- Existing `check` includes both targets and existing members, rights, preferences,
  detailed-application, login-notice and moderation coverage. PR hosted CI executes
  integration tests; native machines run trusted main only.

Local validation used the Windows UCRT compiler for the isolated six-group test
and syntax checks. It does not establish native FreeBSD/Linux/Solaris or Windows
runtime support. Native and real-socket outcomes must be tied to CI's exact SHA.

## 自動発行と入会結果（LN-SV-086、#303）

局の会員ポリシーを参照し、共通の `members_auth` だけで採番する。`members.c` は初回指定がない場合に会員数+1から候補を作り、既存名と衝突した場合の探索を `MEMBER_MAX+1` までに制限する。桁数は最小幅。退会記録も名前を保持する。会員上限とIDの接尾番号は独立している。

| 入口 | 自動発行時の初期操作 |
| --- | --- |
| RTBBS | REGISTER から共通認証へ。RAWの応答文は維持 |
| MMM、MASH | 引数なしの register。詳細フォームも同じ受付 |
| KTBBS、WANI-BBS、VS、WWIV | 各ログイン画面から REGISTER |
| BIG-Model | 自動発行時に単独の REGISTER を入会として処理 |
| NET-COCK | JOIN または REGISTER |
| 絵理香K版 | 0 でID入力を省略 |
| Web | 接続先の設定で入力欄を切り替え、結果ダイアログに表示 |

既存のID付き要求も自動時は希望名で採番しない。自由IDは希望名の検証と重複検査を維持する。詳細フォームは確認前に確保しない。認証Coreは会員記録の作成直後に確定名を保持し、申請項目保存失敗を区別する。`OperationResult.registration` は `RegistrationReceipt` として自動発行フラグ、確定名、状態（active、pending、reserved、closed、invalid、storage、rejected）を伝える。確保前は名前を空にする。pending と reserved ではログインを確定しない。保存は単一トランザクションではないため自動再試行しない。

外部表示の `AUTO_ID` と `REGISTRATION_CLOSED` は案内の条件。日英共通カタログの `GUIDE_REG_AUTO/ACTIVE/PENDING/RESERVED/CLOSED/INVALID/STORAGE/FAILED` で表示し、発行結果の名前には `${ISSUED_ID}` を使う。ACTIVE・PENDING・RESERVED には条件の外に幅指定なしで必ずこの変数を置く。欠落・切り詰め・条件内だけの配置はリソース検査で拒否する。ローカルの登録・HELP案内も確認すること。登録者のコネクタに限り次回同期で結果を渡す。Webは `registration` をその応答にだけ付け、継続状態にはID通知を残さない。表示文から発行名を取り出さない。

検証は `tests/test_automatic_registration.py`、`tests/test_authentication_core.c`、`tests/test_session_ui.c`、`tests/test_web_http.py` を参照。OS別の指定例は[設定](../../manual/configuration.md)に掲載。
