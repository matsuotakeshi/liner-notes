import { reportView, actionCategory } from './reports-ui.js';
import { openTerminal, closeTerminal } from './terminal-ui.js';
const $ = (s) => document.querySelector(s);
let lang = localStorage.getItem('ln-web-language') || 'ja';
let state = {},
  actions = [],
  csrf = '',
  secretChallenge = '',
  connected = false,
  view = 'home',
  boards = [],
  notes = [],
  mail = [],
  files = [],
  next = 0,
  selectedBoard = 1,
  selectedTitle = '',
  messages = {},
  socket,
  busy = 0;
let selectedFileBoard = '-';
let currentArticle = null,
  currentMessage = null,
  draftDirty = false;
const notices = [],
  chatHistory = [];
const words = {
  loginGreeting: ['ようこそ、', 'Welcome, '],
  home: ['ホーム', 'Home'],
  board: ['掲示板', 'Boards'],
  mail: ['メール', 'Mail'],
  files: ['ファイル保管庫', 'Files'],
  chat: ['チャット・トーク', 'Chat & talk'],
  gather: ['Gather伝言板', 'Gather'],
  conference: ['一行会議', 'Line conference'],
  topic: ['TOPIC伝言板', 'TOPIC notices'],
  people: ['会員・プロフィール', 'Members'],
  settings: ['個人設定', 'Settings'],
  admin: ['管理', 'Administration'],
  games: ['ゲーム', 'Games'],
  terminal: ['端末', 'Terminal'],
  help: ['ヘルプ', 'Help'],
  workspace: ['ワークスペース', 'WORKSPACE'],
  theme: ['表示テーマ', 'Appearance'],
  write: ['投稿する', 'Write a note'],
  notifications: ['お知らせ', 'Notifications'],
  guest: ['ゲスト', 'Guest'],
  online: ['接続中', 'Connected'],
  offline: ['未接続', 'Disconnected'],
  login: ['ログイン', 'Sign in'],
  logout: ['ログアウト', 'Sign out'],
  register: ['会員登録', 'Register'],
  cancel: ['キャンセル', 'Cancel'],
  execute: ['実行する', 'Apply'],
  confirm: ['内容を確認して実行', 'Confirm and apply'],
  empty: ['表示する項目はありません。', 'There is nothing to show yet.'],
  load: ['読み込み中…', 'Loading…'],
  more: ['続きを表示', 'Show more'],
  reply: ['返信する', 'Reply'],
  title: ['題名', 'Subject'],
  body: ['本文', 'Body'],
  send: ['投稿・送信', 'Publish / send'],
  draft: ['下書きに保存', 'Save draft'],
  recipient: ['宛先のログイン名', 'Recipient login'],
  search: ['検索', 'Search'],
  result: ['操作結果', 'Result'],
  refresh: ['更新', 'Refresh'],
  operations: ['その他の操作', 'More actions'],
  browse: ['掲示板をひらく', 'Explore boards'],
  recent: ['会話のある場所', 'Places to connect'],
  news: ['システムからのお知らせ', 'From the system'],
  welcome: ['おかえりなさい', 'Welcome back'],
  boardSub: [
    'ひとつのことばから、会話が枝分かれしていく。',
    'A note becomes a thread. A thread becomes a conversation.',
  ],
  mailSub: [
    'あなたと相手だけの、静かなやりとり。',
    'A private conversation, just between you and the recipient.',
  ],
  filesSub: ['共有ファイルを探す、届ける、受け取る。', 'Find, share and collect community files.'],
  settingsSub: ['いつもの使い方を、あなたに合わせて。', 'Make this space work your way.'],
  unknown: [
    '完了を確認できません。結果を確認してから再操作してください。',
    'Completion was not confirmed. Check the result before trying again.',
  ],
  leave: [
    '現在の入力を完了または中止してから移動してください。',
    'Finish or cancel the current dialogue before navigating.',
  ],
  connection: ['接続する', 'Connect'],
  save: ['保存', 'Save'],
  close: ['閉じる', 'Close'],
  count: ['件', 'items'],
  upload: ['登録する', 'Upload'],
  download: ['ダウンロード', 'Download'],
  description: ['説明', 'Description'],
  selection: ['選択したファイルを取得', 'Download selected'],
  contact: ['管理者へ連絡', 'Contact SYSOP'],
  viewProfile: ['投稿者のプロフィール', 'Author profile'],
  markRead: ['既読にする', 'Mark read'],
  tools: ['操作を選ぶ', 'Choose an action'],
  input: ['入力を続ける', 'Continue dialogue'],
  preview: ['プレビュー', 'Preview'],
  back: ['一覧へ戻る', 'Back to list'],
  fileBoard: ['登録先ボード（ルートは -）', 'Destination board (- for root)'],
  attachments: ['添付ファイル', 'Attachments'],
  loginName: ['ログイン名', 'Login name'],
  password: ['パスワード', 'Password'],
  attachmentHint: [
    'ここで選んだファイルを送信・下書き保存時にアップロードします。最大16ファイル。',
    'Selected files are uploaded when sending or saving a draft. Up to 16 files.',
  ],
  plainTextHint: ['本文はプレーンテキストで保存します。', 'The body is saved as plain text.'],
  uploadFiles: ['ファイルを登録する', 'Upload files'],
  uploadHint: [
    '一度に16ファイルまで。各1GiB。登録先と説明を確認してください。',
    'Up to 16 files, 1 GiB each. Check the destination and description.',
  ],
};
const t = (key) => words[key]?.[lang === 'en' ? 1 : 0] || key;
const label = (text) => {
  if (/^[A-Z0-9_-]+(?: \/ [A-Z0-9_-]+)+$/.test(text)) return text;
  const parts = text.split(' / ');
  return lang === 'en' && parts.length > 1 ? parts.slice(1).join(' / ') : parts[0];
};
const icons = {
  home: '⌂',
  board: '▤',
  mail: '✉',
  files: '▱',
  chat: '◌',
  gather: '▥',
  conference: '≡',
  topic: '▣',
  people: '♧',
  settings: '⚙',
  admin: '◇',
  games: '♧',
  terminal: '›_',
  help: '?',
};
function el(tag, attrs = {}, ...children) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k.startsWith('on')) e.addEventListener(k.slice(2).toLowerCase(), v);
    else if (k === 'class') e.className = v;
    else if (k === 'text') e.textContent = v;
    else if (k === 'checked') e.checked = !!v;
    else if (v !== null && v !== undefined) e.setAttribute(k, String(v));
  }
  for (const c of children.flat())
    if (c !== null && c !== undefined)
      e.append(c instanceof Node ? c : document.createTextNode(String(c)));
  return e;
}
function button(text, handler, kind = 'secondary-button') {
  return el('button', { class: kind, type: 'button', onClick: handler }, text);
}
function toast(text, error = false) {
  const node = el('div', { class: 'toast' + (error ? ' error' : '') }, text);
  $('#toasts').append(node);
  setTimeout(() => node.remove(), error ? 11000 : 5000);
}
function empty(text = t('empty')) {
  return el('div', { class: 'empty' }, el('span', { class: 'empty-icon' }, '↗'), text);
}
function heading(key, sub = '', controls = []) {
  return el(
    'div',
    { class: 'page-header' },
    el(
      'div',
      {},
      el('div', { class: 'eyebrow' }, 'LINER NOTES / ' + key.toUpperCase()),
      el('h1', {}, t(key)),
      sub ? el('p', {}, sub) : null,
    ),
    el('div', { class: 'button-row' }, controls),
  );
}
function card(...children) {
  return el('section', { class: 'card' }, ...children);
}
function messageResult(text, report = null) {
  if (report)
    return reportView(report, {
      el,
      button,
      lang,
      action: runAction,
      more: () => api('input', { line: '+' }).then(handleResult),
      available: (id) => actions.some((a) => a.id === id),
    });
  return el(
    'section',
    { class: 'card result' },
    el('div', { class: 'section-heading' }, el('h2', {}, t('result'))),
    el('pre', {}, text || t('empty')),
  );
}
function formField(text, name, value = '', type = 'text') {
  return el(
    'label',
    {},
    text,
    el('input', {
      name,
      type,
      value,
      autocomplete: type === 'password' ? 'current-password' : 'off',
    }),
  );
}
function formValues(form) {
  return Object.fromEntries(new FormData(form));
}
function main(...children) {
  $('#main').replaceChildren(...children.flat().filter((x) => x !== null && x !== undefined));
}
function translate() {
  document.documentElement.lang = lang;
  document.querySelectorAll('[data-i18n]').forEach((e) => (e.textContent = t(e.dataset.i18n)));
}
function clearPrivateView() {
  notices.length = 0;
  chatHistory.length = 0;
  boards = [];
  notes = [];
  mail = [];
  files = [];
  currentArticle = null;
  currentMessage = null;
  selectedBoard = 1;
  selectedTitle = '';
  $('#notice-count').textContent = '0';
  $('#notices').replaceChildren();
  $('#notice-drawer').hidden = true;
}
function setStatus() {
  const user = state.user;
  $('#account-name').textContent = user ? state.username : t('guest');
  $('#avatar').textContent = user ? state.username[0].toUpperCase() : 'G';
  $('#account-detail').textContent = connected
    ? user
      ? (state.admin ? 'SYSOP' : state.sigop || state.vault_sigop ? 'SIGOP' : 'MEMBER') +
        ' · #' +
        user
      : t('online')
    : t('offline');
  $('#status').textContent = connected ? t('online') : t('offline');
  $('#connection-dot').classList.toggle('online', connected);
  $('#login-button').hidden = !!user;
  $('#logout-button').hidden = !user;
  $('#new-post').textContent = lang === 'ja' ? '投稿先を選ぶ' : 'Choose board & post';
  breadcrumbs();
}
function nav() {
  const root = $('#navigation');
  root.replaceChildren();
  for (const key of [
    'home',
    'board',
    'mail',
    'files',
    'chat',
    'gather',
    'conference',
    'topic',
    'people',
    'settings',
    'games',
    'terminal',
    'help',
    'admin',
  ]) {
    if (key === 'conference' && state.core_conference !== 1) continue;
    if (key === 'topic' && state.core_topic !== 1) continue;
    if (key === 'games' && !state.games?.length) continue;
    if (key === 'admin' && !state.admin && !state.sigop && !state.vault_sigop) continue;
    if (
      ['mail', 'chat', 'files'].includes(key) &&
      state.features?.[key === 'files' ? 'vault' : key] === 0
    )
      continue;
    root.append(
      button('', () => navigate(key), 'nav-item' + (view === key ? ' active' : '')).appendChild(
        el('span', {}, icons[key]),
      ).parentNode,
    );
    const last = root.lastChild;
    last.append(
      el(
        'span',
        {},
        t(key) +
          (!state.user &&
          ['mail', 'files', 'chat', 'gather', 'conference', 'topic', 'settings'].includes(key)
            ? ' 🔒'
            : ''),
      ),
    );
    if (
      !state.user &&
      ['mail', 'files', 'chat', 'gather', 'conference', 'topic', 'settings'].includes(key)
    )
      last.title = lang === 'ja' ? 'ログインが必要です' : 'Sign-in required';
    last.setAttribute('aria-current', view === key ? 'page' : 'false');
  }
  setStatus();
}
async function api(path, data, { showError = true, ...options } = {}) {
  const requestedCsrf = csrf;
  busy++;
  try {
    const headers = { ...options.headers };
    if (data !== undefined) {
      headers['Content-Type'] = 'application/json';
      if (requestedCsrf) headers['X-CSRF-Token'] = requestedCsrf;
    }
    const r = await fetch('api/' + path, {
      method: data === undefined ? 'GET' : 'POST',
      credentials: 'same-origin',
      body: data === undefined ? undefined : JSON.stringify(data),
      ...options,
      headers,
    });
    const type = r.headers.get('Content-Type') || '';
    const result = type.includes('json') ? await r.json() : { error: await r.text() };
    if (!r.ok) throw Object.assign(new Error(result.error || r.statusText), { code: result.code });
    if (requestedCsrf !== csrf) throw new Error(t('refresh'));
    if (state.user && result.state && !result.state.user) {
      clearPrivateView();
      csrf = '';
      state = {};
      await connect();
      return result;
    }
    if (result.csrf && result.csrf !== csrf) {
      csrf = result.csrf;
      if (requestedCsrf) listen();
    }
    if (typeof result.secret_challenge === 'string') secretChallenge = result.secret_challenge;
    if (result.state) {
      if (state.user !== result.state.user) clearPrivateView();
      state = result.state;
      actions = result.actions || actions;
      connected = true;
      nav();
    }
    return result;
  } catch (error) {
    if (showError) toast(error.message, true);
    throw error;
  } finally {
    busy--;
  }
}
async function handleResult(r, { show = true } = {}) {
  if (currentArticle && /^(?:HIDDEN |WITHDRAWN |WITHDRAW SAVED )/m.test(r.text || '')) {
    currentArticle = null;
    main(heading('board', selectedTitle, [button('← ' + t('back'), () => boardPage())]));
  }
  if (
    (r.mutation?.ok === false || (r.text && /^(ERR |MAIL ERROR|CHAT ERROR)/m.test(r.text))) &&
    !r.data?.article &&
    !r.data?.message
  )
    toast(r.text.trim(), true);
  if (show && (r.text || r.data?.report)) {
    const target = $('#chat-results') || $('#main');
    target.querySelector(':scope > .result')?.remove();
    target.append(collectionResult(r) || messageResult(r.text, r.data?.report));
  }
  dialogue(r.text);
  return r;
}
function showDialog(title, content) {
  $('#dialog-title').textContent = title;
  $('#dialog-body').replaceChildren(content);
  if (!$('#dialog').open) $('#dialog').showModal();
}
async function closeDialog() {
  if (composing) {
    toast(
      lang === 'ja'
        ? '送信処理の完了をお待ちください。'
        : 'Please wait for the current submission.',
    );
    return;
  }
  if (
    draftDirty &&
    !confirm(lang === 'ja' ? '未保存の入力を閉じますか？' : 'Close without saving?')
  )
    return;
  if (state.editing) await api('input', { line: '/CANCEL' });
  draftDirty = false;
  $('#dialog').close();
}
$('#dialog-close').onclick = closeDialog;
$('#dialog').addEventListener('cancel', (e) => {
  e.preventDefault();
  closeDialog();
});
function dialogue(text = '') {
  $('#main > .dialogue')?.remove();
  if (!state.secret && !state.input && !state.confirmation && !state.gather && !state.pager) return;
  const secret = !!state.secret;
  const challenge = secretChallenge;
  const mode = String.fromCharCode(state.password_mode || 0);
  const newPassword = 'cpvwg'.includes(mode);
  const passwordLabels = {
    o: ['現在のパスワード', 'Current password'],
    p: ['新しいパスワード', 'New password'],
    v: ['新しいパスワード', 'New password'],
    c: ['パスワードの確認', 'Confirm password'],
    w: ['パスワードの確認', 'Confirm password'],
  };
  const label = secret
    ? (passwordLabels[mode] || ['パスワード', 'Password'])[lang === 'ja' ? 0 : 1]
    : t('input');
  const input = el('input', {
    name: 'line',
    type: secret ? 'password' : 'text',
    autocomplete: secret ? (newPassword ? 'new-password' : 'current-password') : 'off',
    'aria-label': label,
  });
  const submit = el('button', { class: 'primary-button', type: 'submit' }, t('input'));
  const send = async (cancel) => {
    submit.disabled = true;
    try {
      const line = input.value;
      input.value = '';
      const result = secret
        ? await api('secret', cancel ? { challenge, cancel: true } : { challenge, password: line })
        : await api('input', { line: cancel ? '/CANCEL' : line });
      if (result.registration) {
        $('#main > .dialogue')?.remove();
        showRegistration(result.registration);
        if (state.user) {
          await loadBoards();
          await navigate(view, true);
        }
      } else await handleResult(result);
    } finally {
      submit.disabled = false;
    }
  };
  const form = el(
    'form',
    {},
    input,
    submit,
    button(t('cancel'), () => send(true)),
  );
  form.onsubmit = (e) => {
    e.preventDefault();
    return send(false);
  };
  $('#main').prepend(
    el(
      'section',
      { class: 'dialogue' },
      el('h3', {}, label),
      text ? el('pre', {}, text) : null,
      form,
    ),
  );
}
function registrationLanguage(root) {
  for (const span of root.querySelectorAll('span[lang]'))
    span.hidden = span.lang !== (lang === 'ja' ? 'ja' : 'en');
}
function showRegistration(receipt) {
  const panel = template('registration');
  const status = ['active', 'pending', 'reserved', 'closed'].includes(receipt.status)
    ? receipt.status
    : 'failed';
  for (const row of panel.querySelectorAll('[data-status]'))
    row.hidden = row.dataset.status !== status;
  registrationLanguage(panel);
  panel.querySelector('[data-issued-id]').textContent = receipt.login || '';
  showDialog(t('register'), panel);
}
function configureRegistrationFields(form, login, password) {
  for (const [field, flag, hint] of [
    [login, state.auto_id, '[data-auto-id]'],
    [password, state.registration_detailed, '[data-detailed]'],
  ]) {
    if (!flag) continue;
    field.required = false;
    field.disabled = true;
    field.closest('label').hidden = true;
    form.querySelector(hint).hidden = false;
  }
  registrationLanguage(form);
}

function authFeedback(alert, login, password, ownsDialog) {
  const validation = {
    invalid_login: [
      login,
      'ログイン名は半角小文字・数字・_・- を使い、1〜32文字で入力してください。',
      'Use 1–32 lowercase letters, digits, underscores or hyphens for the login name.',
    ],
    invalid_password: [
      password,
      'パスワードは8〜128バイトで入力してください。制御文字は使えません。',
      'Use a password of 8–128 bytes without control characters.',
    ],
  };
  function showValidation(message, field) {
    if (!ownsDialog()) return;
    alert.hidden = false;
    alert.textContent = message;
    if (field) {
      field.setAttribute('aria-invalid', 'true');
      field.setAttribute('aria-errormessage', alert.id);
      field.focus();
    }
  }
  function showError(error) {
    const known = Object.hasOwn(validation, error.code) ? validation[error.code] : null;
    showValidation(known ? known[lang === 'ja' ? 1 : 2] : error.message, known?.[0]);
  }
  function reset() {
    alert.hidden = true;
    alert.textContent = '';
    for (const field of [login, password]) {
      field.removeAttribute('aria-invalid');
      field.removeAttribute('aria-errormessage');
    }
  }
  return { reset, showError, showValidation };
}

function authDialog(register = false) {
  if (register && state.registration_closed) {
    showRegistration({ status: 'closed' });
    return;
  }
  const form = template('auth');
  const dialog = $('#dialog'),
    alert = form.querySelector('#auth-error');
  const submit = form.querySelector('[type=submit]'),
    switchMode = form.querySelector('[data-switch]');
  const { login, password } = form.elements;
  if (register) configureRegistrationFields(form, login, password);
  const ownsDialog = () => dialog.open && form.isConnected;
  const feedback = authFeedback(alert, login, password, ownsDialog);
  password.autocomplete = register ? 'new-password' : 'current-password';
  switchMode.textContent = register ? t('login') : t('register');
  switchMode.onclick = () => authDialog(!register);
  submit.textContent = register ? t('register') : t('login');
  form.onsubmit = async (e) => {
    e.preventDefault();
    if (submit.disabled) return;
    submit.disabled = switchMode.disabled = true;
    feedback.reset();
    const values = formValues(form);
    password.value = '';
    let r;
    try {
      r = await api('auth', { ...values, register }, { showError: false });
    } catch (error) {
      feedback.showError(error);
      return;
    } finally {
      submit.disabled = switchMode.disabled = false;
    }
    if (register && r.registration) {
      if (ownsDialog()) showRegistration(r.registration);
      if (state.user) {
        await loadBoards();
        await navigate(view, true);
      }
      return;
    }
    const rejected = r.text?.match(/^ERR .+/m);
    if (!state.user && !state.input && !state.secret && rejected) {
      const message = rejected[0].trim();
      feedback.showValidation(
        message === 'ERR authentication'
          ? lang === 'ja'
            ? 'ログイン名とパスワードを確認してください。'
            : 'Check the login name and password.'
          : message,
      );
      return;
    }
    if (ownsDialog()) dialog.close();
    if (state.user) {
      // Keep the live greeting translatable without interpreting the member name.
      toast(
        el(
          'span',
          {},
          el('span', { 'data-i18n': 'loginGreeting' }, t('loginGreeting')),
          state.username,
        ),
      );
      await loadBoards();
      await navigate(view, true);
    } else await handleResult(r);
  };
  showDialog(register ? t('register') : t('login'), form);
  translate();
}

async function connect() {
  try {
    let r;
    const res = await fetch('api/session');
    if (res.ok) {
      r = await res.json();
      state = r.state;
      csrf = r.csrf;
      secretChallenge = r.secret_challenge || '';
      actions = r.actions;
      connected = true;
    } else r = await api('session', {});
    nav();
    listen();
    if (state.secret) {
      view = 'home';
      main(heading('home'));
      dialogue();
    } else await navigate('home', true);
  } catch {
    connected = false;
    nav();
    main(
      heading('home'),
      empty(
        lang === 'ja'
          ? 'BBSへ接続できません。サーバーが対応版か確認してください。'
          : 'Unable to connect. Check the BBS connector version.',
      ),
      button(t('connection'), connect),
    );
  }
}
function listen() {
  socket?.close();
  const url = new URL('api/events', location.href);
  url.protocol = location.protocol === 'https:' ? 'wss:' : 'ws:';
  const token = csrf;
  socket = new WebSocket(url, ['liner-notes-v1', 'csrf.' + csrf]);
  socket.onmessage = (e) => {
    if (csrf !== token) return;
    const event = JSON.parse(e.data);
    if (event.closed) {
      connected = false;
      setStatus();
      toast(t('offline'));
      return;
    }
    if (event.text) {
      notices.push({ at: new Date(), text: event.text });
      if (notices.length > 100) notices.shift();
      $('#notice-count').textContent = notices.length;
      if (view === 'chat') appendChat(event.text);
      if (view === 'terminal') $('#terminal-output')?.append(document.createTextNode(event.text));
    }
  };
  socket.onerror = () => {
    /* HTTP actions remain available; status is checked on next request. */
  };
}
async function navigate(key, force = false) {
  if (
    !state.user &&
    ['mail', 'files', 'chat', 'gather', 'conference', 'topic', 'settings', 'games'].includes(key)
  ) {
    loginRequired(t(key));
    return;
  }
  if (
    !force &&
    (state.editing || state.secret || state.input || state.confirmation || state.gather)
  ) {
    toast(t('leave'), true);
    return;
  }
  if (!force && state.chat && key !== 'chat') {
    if (!confirm(lang === 'ja' ? 'チャットを退出して移動しますか？' : 'Leave chat and continue?'))
      return;
    await api('input', { line: '/LEAVE' });
  }
  if (view === 'terminal') closeTerminal();
  view = key;
  document.body.classList.remove('menu-open');
  nav();
  main(heading(key), el('div', { class: 'loading' }, t('load')));
  try {
    if (key === 'home') await home();
    else if (key === 'board') await boardPage();
    else if (key === 'mail') await mailPage();
    else if (key === 'files') await filesPage();
    else if (key === 'chat') chatPage();
    else if (key === 'gather') await gatherPage();
    else if (key === 'conference' || key === 'topic') await conferencePage(key === 'topic');
    else if (key === 'terminal') terminalPage();
    else if (key === 'games') {
      actionPage('games');
      $('#main').append(
        button(
          lang === 'ja' ? 'ゲーム用端末を開く' : 'Open game terminal',
          () => navigate('terminal'),
          'primary-button',
        ),
      );
    } else if (key === 'help') helpPage();
    else if (key === 'settings') {
      actionPage(key);
      await execute('settings.prefs');
    } else actionPage(key);
  } catch (error) {
    main(
      heading(key),
      empty(error.message),
      button(t('refresh'), () => navigate(key, true)),
    );
  }
  setStatus();
}
function boardPath(board, byId) {
  const path = [],
    seen = new Set();
  for (let b = board; b && !seen.has(+b.id); b = byId.get(+b.parent)) {
    path.push(b);
    seen.add(+b.id);
  }
  return path.reverse();
}
function boardList(items, handler) {
  const byId = new Map(boards.map((b) => [+b.id, b]));
  return el(
    'div',
    { class: 'list' },
    items.length
      ? items.map((b) =>
          el(
            'button',
            {
              class: 'list-item' + (+b.id === selectedBoard ? ' active' : ''),
              onClick: () => handler(b),
            },
            el('span', { class: 'board-symbol' }, '#'),
            el(
              'span',
              { class: 'item-copy' },
              el(
                'strong',
                {},
                boardPath(b, byId)
                  .map((node) => node.title)
                  .join(' / '),
              ),
              el(
                'small',
                {},
                '#' +
                  b.id +
                  ' · ' +
                  (b.write === 'yes'
                    ? lang === 'ja'
                      ? '投稿できます'
                      : 'Posting allowed'
                    : lang === 'ja'
                      ? '閲覧'
                      : 'Read only'),
              ),
            ),
            +b.unread
              ? el('span', { class: 'badge' }, b.unread)
              : el('span', { class: 'muted' }, '›'),
          ),
        )
      : empty(),
  );
}
async function loadBoards() {
  let cursor = 1,
    r;
  const collected = new Map(),
    seen = new Set();
  do {
    r = await api('query', { kind: 'boards', cursor });
    for (const b of r.data.boards) collected.set(+b.id, b);
    seen.add(cursor);
    cursor = r.data.next;
  } while (cursor && !seen.has(cursor) && collected.size < 1024);
  boards = [...collected.values()];
  return r;
}

async function home() {
  messages = await api('messages?lang=' + lang);
  $('#site-name').textContent = messages.name;
  document.title = messages.name;
  await loadBoards();
  if (view !== 'home') return;
  const hero = el(
    'section',
    { class: 'hero' },
    el(
      'div',
      { class: 'hero-copy' },
      el('div', { class: 'eyebrow' }, messages.name + ' / COMMUNITY'),
      el('h2', {}, messages.banner),
      el('p', {}, messages.welcome),
      el(
        'div',
        { class: 'button-row' },
        button(t('browse') + ' ↗', () => navigate('board'), 'primary-button'),
        !state.user ? button(t('login'), () => authDialog(), 'text-button') : null,
      ),
    ),
    el(
      'div',
      { class: 'note-art', 'aria-hidden': 'true' },
      el('div', { class: 'note-sheet' }, el('i'), el('i'), el('i')),
      el('div', { class: 'art-ring' }, '↗'),
    ),
  );
  const quick = el(
    'div',
    { class: 'quick-links' },
    ...['board', 'mail', 'files']
      .filter((k) => k === 'board' || state.features?.[k === 'files' ? 'vault' : k] !== 0)
      .map((k) =>
        el(
          'button',
          { class: 'card quick-card', onClick: () => navigate(k) },
          el('span', { class: 'quick-icon' }, icons[k]),
          el(
            'div',
            {},
            el('strong', {}, t(k)),
            el(
              'small',
              {},
              k === 'board'
                ? 'READ & WRITE'
                : k === 'mail'
                  ? 'PRIVATE MESSAGES'
                  : 'SHARE & DISCOVER',
            ),
          ),
          el('span', { class: 'arrow' }, '↗'),
        ),
      ),
  );
  main(
    el(
      'div',
      { class: 'page-header' },
      el(
        'div',
        {},
        el(
          'div',
          { class: 'eyebrow' },
          new Intl.DateTimeFormat(lang, { dateStyle: 'long' }).format(new Date()),
        ),
        el('h1', {}, state.user ? t('welcome') + '、' + state.username : messages.greeting),
        el('p', {}, state.user ? messages.greeting : messages.tagline),
      ),
    ),
    hero,
    quick,
    el(
      'div',
      { class: 'two-column' },
      el(
        'section',
        {},
        el(
          'div',
          { class: 'section-heading' },
          el('h2', {}, t('recent')),
          button(t('board') + ' →', () => navigate('board'), 'text-button'),
        ),
        card(boardList(boards, (b) => openBoard(b))),
      ),
      el(
        'aside',
        {},
        el('div', { class: 'section-heading' }, el('h2', {}, t('news'))),
        el(
          'div',
          { class: 'card notice-card' },
          el('div', { class: 'eyebrow' }, 'INFORMATION'),
          el('p', {}, messages.news),
        ),
        el(
          'div',
          { class: 'sidebar-info' },
          el('strong', {}, messages.name),
          el('p', {}, messages.system),
          button(t('contact'), () => runAction('mail.sysop'), 'text-button'),
        ),
      ),
    ),
  );
}
async function openBoard(b) {
  selectedBoard = +b.id;
  selectedTitle = b.title;
  await navigate('board', true);
}
async function boardPage(cursor = 1) {
  currentArticle = null;
  selectedTitle = boards.find((b) => +b.id === selectedBoard)?.title || selectedTitle;
  if (!boards.length) await loadBoards();
  const r = await api('query', { kind: 'notes', board: selectedBoard, cursor });
  if (view !== 'board') return;
  notes = r.data.notes;
  next = r.data.next;
  main(
    heading('board', t('boardSub'), [
      button(t('operations'), () => actionDialog('board')),
      button('+ ' + t('write'), () => composeDialog(), 'primary-button'),
    ]),
    el(
      'div',
      { class: 'board-layout' },
      card(
        el('div', { class: 'card-pad section-heading' }, el('h2', {}, t('board'))),
        el(
          'div',
          { class: 'board-picker' },
          boardList(boards, (b) => openBoard(b)),
        ),
      ),
      el(
        'section',
        {},
        el(
          'div',
          { class: 'section-heading' },
          el('h2', {}, selectedTitle || '#' + selectedBoard),
          button(t('refresh'), () => boardPage(), 'text-button'),
        ),
        card(
          el(
            'div',
            { class: 'list' },
            notes.length
              ? notes.map((n) =>
                  el(
                    'button',
                    { class: 'list-item', onClick: () => readArticle(n.id) },
                    el('span', { class: 'board-symbol' }, '▤'),
                    el(
                      'span',
                      { class: 'item-copy' },
                      el('strong', {}, n.title),
                      el(
                        'small',
                        {},
                        n.updated +
                          ' · #' +
                          n.id +
                          ' · ' +
                          n.replies +
                          ' ' +
                          (lang === 'ja' ? '返信' : 'replies'),
                      ),
                    ),
                    +n.unread
                      ? el('span', { class: 'badge' }, n.unread)
                      : el('span', { class: 'muted' }, '›'),
                  ),
                )
              : empty(),
          ),
        ),
        next ? button(t('more') + ' →', () => boardPage(next)) : null,
      ),
    ),
  );
  setStatus();
  dialogue(r.text);
  if (!notes.length && r.text.startsWith('ERR')) await handleResult(r);
}
async function articleTree(id, cursor = 0) {
  const r = await api('query', { kind: 'tree', id, cursor });
  const result = collectionResult(r, (next) => articleTree(id, next));
  if (!result) return handleResult(r);
  $('#main > .result')?.remove();
  $('#main').append(result);
}
async function readArticle(id, global = false) {
  const r = await api('query', { kind: global ? 'readglobal' : 'read', id: +id });
  return renderArticle(r);
}
function renderArticle(r) {
  selectedBoard = state.board;
  selectedTitle = boards.find((b) => +b.id === selectedBoard)?.title || '#' + selectedBoard;
  if (!r.data.article) {
    currentArticle = null;
    main(heading('board', selectedTitle, [button('← ' + t('back'), () => boardPage())]));
    return handleResult(r);
  }
  currentArticle = r.data.article;
  const a = currentArticle;
  main(
    heading('board', selectedTitle, [button('← ' + t('back'), () => boardPage())]),
    card(
      el(
        'article',
        { class: 'article' },
        el('div', { class: 'eyebrow' }, 'NOTE #' + a.id),
        el('h2', {}, a.title),
        el(
          'div',
          { class: 'article-meta' },
          el('span', {}, a.meta),
          el('span', {}, a.parent ? '↳ #' + a.parent : ''),
        ),
        el('div', { class: 'article-body' }, a.body),
        el(
          'div',
          { class: 'article-footer button-row' },
          button(
            t('reply'),
            () => composeDialog({ parent: a.id, title: 'Re: ' + a.title }),
            'primary-button',
          ),
          button(t('markRead'), () => execute('board.seen', { id: String(a.id) })),
          button(t('viewProfile'), async () => {
            const author = a.author || /AUTHOR (\S+)/.exec(a.meta)?.[1];
            if (author) await execute('profile.view', { login: author });
          }),
          button(lang === 'ja' ? '返信ツリー' : 'Reply tree', () => articleTree(a.id)),
          ...['parent', 'prev', 'next', 'child'].map((k) =>
            button(label(actions.find((x) => x.id === 'board.' + k)?.label || k), () =>
              execute('board.' + k),
            ),
          ),
          button(t('operations'), () => actionDialog('board')),
        ),
      ),
    ),
  );
  setStatus();
}
async function mailPage(cursor = 0) {
  if (!state.user) {
    main(
      heading('mail', t('mailSub')),
      empty(
        lang === 'ja' ? 'メールの利用にはログインが必要です。' : 'Sign in to read private mail.',
      ),
      button(t('login'), () => authDialog(), 'primary-button'),
    );
    return;
  }
  const r = await api('query', { kind: 'mail', cursor });
  mail = r.data.mail;
  next = r.data.next;
  main(
    heading('mail', t('mailSub'), [
      button(t('operations'), () => actionDialog('mail')),
      button('+ ' + t('write'), () => composeDialog({ kind: 'mail' }), 'primary-button'),
    ]),
    el(
      'div',
      { class: 'tabs' },
      ...['inbox', 'sent', 'unread', 'draft'].map((k) =>
        button(
          label(actions.find((a) => a.id === 'mail.' + k)?.label || k),
          () => execute('mail.' + k),
          'tab',
        ),
      ),
    ),
    card(
      el(
        'div',
        { class: 'list' },
        mail.length
          ? mail.map((m) =>
              el(
                'button',
                { class: 'list-item', onClick: () => readMail(m.id) },
                el('span', { class: 'avatar' }, m.sender[0].toUpperCase()),
                el(
                  'span',
                  { class: 'item-copy' },
                  el('strong', {}, m.title),
                  el('small', {}, m.sender + ' → ' + m.recipient + ' · #' + m.id),
                ),
                m.read === '0'
                  ? el('span', { class: 'badge' }, lang === 'ja' ? '未読' : 'Unread')
                  : null,
              ),
            )
          : empty(),
      ),
    ),
    next ? button(t('more'), () => mailPage(next)) : null,
  );
  dialogue(r.text);
}
async function readMail(id) {
  const r = await api('query', { kind: 'mail_read', id: +id });
  return renderMail(r);
}
function renderMail(r) {
  if (!r.data.message) return handleResult(r);
  const m = r.data.message;
  currentMessage = m;
  const allAttachments = m.attachments || [];
  main(
    heading('mail', t('mailSub'), [button('← ' + t('back'), () => mailPage())]),
    card(
      el(
        'article',
        { class: 'article' },
        el('div', { class: 'eyebrow' }, 'PRIVATE MESSAGE #' + m.id),
        el('h2', {}, m.title),
        el('div', { class: 'article-meta' }, m.sender + ' → ' + m.recipient),
        el('div', { class: 'article-body' }, m.body),
        allAttachments.length > 1
          ? button(lang === 'ja' ? '添付をすべて取得' : 'Download all attachments', async () => {
              for (const f of allAttachments) await download(f.id, 'mail', f.name);
            })
          : null,
        ...allAttachments.map((f) => button('↓ ' + f.name, () => download(f.id, 'mail', f.name))),
        el(
          'div',
          { class: 'article-footer button-row' },
          button(
            t('reply'),
            () =>
              composeDialog({
                kind: 'reply_mail',
                parent: m.id,
                title: 'Re: ' + m.title,
                recipient: m.sender,
              }),
            'primary-button',
          ),
          button(label(actions.find((a) => a.id === 'mail.delete').label), () =>
            runAction('mail.delete', { id: String(m.id) }),
          ),
          button(t('operations'), () => actionDialog('mail')),
        ),
      ),
    ),
  );
}
async function composeDialog(initial = {}) {
  if (!connected) {
    await connect();
    if (!connected) return;
  }
  const kind = initial.kind || 'article';
  if (!state.user && kind !== 'editing' && !initial.guestConfirmed) {
    const board = boards.find((b) => +b.id === (initial.board || selectedBoard));
    loginRequired(
      t('write'),
      kind === 'article' && board?.write === 'yes'
        ? () => composeDialog({ ...initial, guestConfirmed: true })
        : null,
    );
    return;
  }
  if ((state.editing && kind !== 'editing') || state.secret || state.input || state.confirmation) {
    toast(t('leave'), true);
    return;
  }
  if (kind === 'article') {
    if (!boards.length) await loadBoards();
    const writable = boards.filter((b) => b.write === 'yes');
    if (!writable.length) {
      toast(
        lang === 'ja'
          ? '投稿できるボードがありません。'
          : 'No board allows posting for this account.',
        true,
      );
      return;
    }
    const chosen = boards.find((b) => +b.id === (initial.board || selectedBoard));
    if (chosen?.write !== 'yes') {
      if (!initial.selectBoard) {
        toast(
          lang === 'ja'
            ? 'このボードには投稿できません。'
            : 'Posting is not allowed in this board.',
          true,
        );
        return;
      }
      initial = { ...initial, board: +writable[0].id };
    }
  }
  const form = template('compose');
  form._initial = { ...initial, returnView: initial.returnView || view };
  form._attachments =
    initial.attachmentItems ||
    String(initial.attachments || '')
      .split(',')
      .filter(Boolean)
      .map((id) => ({ id: +id, name: '#' + id }));
  form._resume = new Map();
  const mailKind = ['mail', 'reply_mail'].includes(kind);
  form.querySelector('[data-recipient]').hidden = !mailKind;
  form.elements.recipient.required = mailKind;
  form.elements.recipient.value = initial.recipient || '';
  form.elements.recipient.readOnly = kind === 'reply_mail';
  form.elements.title.value = initial.title || '';
  form.elements.body.value = initial.body || '';
  if (kind === 'article') {
    const select = el(
      'select',
      { name: 'board' },
      ...boards.map((b) =>
        el(
          'option',
          {
            value: b.id,
            ...(+b.id === (initial.board || selectedBoard) ? { selected: '' } : {}),
            ...(b.write !== 'yes' ? { disabled: '' } : {}),
          },
          b.title + ' (#' + b.id + ')',
        ),
      ),
    );
    if (initial.parent) select.disabled = true;
    form
      .querySelector('[data-destination]')
      .append(el('label', {}, lang === 'ja' ? '投稿先ボード' : 'Destination board', select));
  }
  const attach = state.user && (mailKind || (kind === 'editing' && state.editor_kind === 109));
  form.querySelector('[data-attachments]').hidden = !attach;
  renderAttachments(form);
  form.querySelector('[data-cancel]').onclick = closeDialog;
  form.querySelector('[data-draft]').hidden =
    kind === 'editing' && [40, 41, 63, 89].includes(state.editor_kind);
  form.querySelector('[data-draft]').onclick = () => submitCompose(form, form._initial, true);
  const count = () =>
    (form.querySelector('.body-count').textContent =
      new TextEncoder().encode(form.elements.body.value.replace(/\r?\n/g, '\r\n')).length +
      ' / 262144 bytes');
  count();
  form.oninput = () => {
    draftDirty = true;
    count();
  };
  form.onsubmit = (e) => {
    e.preventDefault();
    submitCompose(form, form._initial, false);
  };
  showDialog(kind === 'article' ? t('write') : t('mail'), form);
  translate();
}

async function submitCompose(form, initial, draft) {
  if (composing || !form.reportValidity()) return;
  const values = formValues(form),
    chosen = [...form.elements.attachmentFiles.files];
  const controls = [...form.querySelectorAll('button,input,select,textarea')];
  if (chosen.length + form._attachments.length > 16) {
    toast(lang === 'ja' ? '添付は合計16ファイルまでです。' : 'Up to 16 attachments.', true);
    return;
  }
  composing = true;
  controls.forEach((b) => (b.disabled = true));
  try {
    for (const file of chosen) {
      const key = file.name + ':' + file.size + ':' + file.lastModified;
      if (form._attachments.some((a) => a.key === key)) continue;
      try {
        const r = await uploadOne(
          file,
          { kind: 'mail', resume: form._resume.get(key) || 0 },
          form.querySelector('[data-transfers]'),
        );
        form._attachments.push({ id: r.id, name: file.name, key });
        form._resume.delete(key);
        renderAttachments(form);
      } catch (error) {
        if (error.resume_id) form._resume.set(key, error.resume_id);
        throw error;
      }
    }
    form.elements.attachmentFiles.value = '';
    const r = await api('compose', {
      ...initial,
      title: values.title,
      body: values.body,
      recipient: values.recipient,
      kind: initial.kind || 'article',
      board: +(values.board || initial.board || selectedBoard),
      attachments: form._attachments.map((a) => a.id),
      draft,
    });
    if (r.mutation ? !r.mutation.ok : state.editing || /^(ERR |MAIL ERROR)/m.test(r.text)) {
      await handleResult(r);
      return;
    }
    draftDirty = false;
    $('#dialog').close();
    toast(r.text.trim(), !!r.mutation?.audit_failed);
    await navigate(
      ['mail', 'reply_mail'].includes(initial.kind) ? 'mail' : initial.returnView || 'board',
      true,
    );
  } catch (error) {
    toast(error.message, true);
  } finally {
    composing = false;
    controls.forEach((b) => (b.disabled = false));
    if (initial.parent && form.elements.board) form.elements.board.disabled = true;
  }
}

function previewFields(text) {
  const title = /\r?\nTITLE ([^\r\n]*)/.exec(text)?.[1] || '';
  const m = /BODY (\d+)\r\n/.exec(text);
  const body = m
    ? new TextDecoder().decode(
        new TextEncoder().encode(text.slice(m.index + m[0].length)).slice(0, +m[1]),
      )
    : '';
  return { title, body };
}
function actionDialog(group) {
  const box = el('div', {});
  const search = el('input', { placeholder: t('search'), type: 'search' });
  const list = el('div', { class: 'action-grid' });
  function fill() {
    list.replaceChildren(
      ...actions
        .filter(
          (a) =>
            a.group === group && label(a.label).toLowerCase().includes(search.value.toLowerCase()),
        )
        .map((a) => button(label(a.label) + ' ›', () => runAction(a.id), 'card action-card')),
    );
  }
  search.oninput = fill;
  box.append(el('div', { class: 'action-search' }, search), list);
  fill();
  showDialog(t('tools'), box);
}
function runAction(id, defaults = {}) {
  if (id === 'file.batch_match') defaults = { path: selectedFileBoard, ...defaults };
  if (id === 'profile.set') {
    if (!state.user) return loginRequired(t('people'));
    return profileEditor();
  }
  const action = actions.find((a) => a.id === id);
  if (!action) {
    if (!state.user) return loginRequired(t('operations'));
    toast(
      lang === 'ja'
        ? 'この操作にはログインまたは権限が必要です。'
        : 'This action requires sign-in or additional permission.',
      true,
    );
    return;
  }
  if (!action.fields.length && !action.confirm) {
    $('#dialog').close();
    return execute(id, {});
  }
  const form = el(
    'form',
    {},
    ...action.fields.map((f) => actionField(f, defaults[f.name] ?? f.default, action.id)),
    action.confirm
      ? el(
          'p',
          { class: 'danger' },
          lang === 'ja'
            ? '対象と内容を確認してください。この操作をBBSへ送信します。'
            : 'Check the target and details before sending this operation to the BBS.',
        )
      : null,
    el(
      'div',
      { class: 'button-row' },
      button(t('cancel'), closeDialog),
      el(
        'button',
        { class: 'primary-button', type: 'submit' },
        action.confirm ? t('confirm') : t('execute'),
      ),
    ),
  );
  form.onsubmit = async (e) => {
    e.preventDefault();
    const b = form.querySelector('[type=submit]');
    b.disabled = true;
    try {
      const values = formValues(form);
      $('#dialog').close();
      await execute(id, values, action.confirm);
    } finally {
      b.disabled = false;
    }
  };
  showDialog(label(action.label), form);
}
const discoveryActions = new Set([
  'board.search',
  'board.author',
  'board.news',
  'mail.search',
  'mail.news',
  'mail.inbox',
  'mail.sent',
  'mail.unread',
  'file.boards',
  'file.list',
  'file.subtree',
  'file.search',
  'file.search_in',
  'file.news',
  'profile.list',
  'profile.search',
  'profile.find',
  'profile.group',
]);
const sessionLists = new Set(['userlog', 'admin.userlog']);
const operationLists = new Set([
  'board.unread',
  'mail.attachments',
  'file.children',
  'file.audit',
  'file.text',
  'file.history',
  'file.stats',
  'admin.audit',
  'admin.audit_article',
  'admin.audit_actor',
  'admin.members',
  'admin.applications',
]);
async function scanAction(id, values, confirmed, cursor, board) {
  const r = await api('action', { action: id, values, confirmed, cursor, search_board: board });
  if (r.data.article) renderArticle(r);
  else if (r.data.message) renderMail(r);
  else return handleResult(r);
  if (r.data.next)
    $('#main').append(
      card(button(t('more'), () => scanAction(id, values, confirmed, r.data.next, board))),
    );
  return r;
}
function checkResult(r) {
  const check = r.data.check;
  const can = (id) => actions.some((a) => a.id === id);
  const more = () => execute('check.next');
  const result =
    collectionResult(r, more) ||
    el(
      'section',
      { class: 'card result' },
      el(
        'p',
        {},
        r.text.trim() || (lang === 'ja' ? '該当する新着はありません。' : 'No new items.'),
      ),
    );
  if (check.active)
    result.append(
      el(
        'div',
        { class: 'button-row' },
        check.finished && can('check.done')
          ? button(lang === 'ja' ? '確認日時を保存' : 'Save checkpoint', () =>
              execute('check.done'),
            )
          : null,
        !check.finished && !r.data.next && can('check.next') ? button(t('more'), more) : null,
        can('check.cancel') ? button(t('cancel'), () => execute('check.cancel')) : null,
      ),
    );
  $('#main > .result')?.remove();
  $('#main').append(result);
  if (/^ERR /m.test(r.text)) toast(r.text.trim(), true);
  return r;
}
async function searchAction(id, values, confirmed, cursor, searchBoard) {
  const r = await api('action', {
    action: id,
    values,
    confirmed,
    cursor,
    search_board: searchBoard,
  });
  if (/^(ERR |MAIL ERROR)/m.test(r.text)) return handleResult(r);
  const more = (next) => searchAction(id, values, confirmed, next, searchBoard);
  const empty = el('p', {}, lang === 'ja' ? '該当する結果はありません。' : 'No matching results.');
  const result =
    collectionResult(r, more) ||
    el(
      'section',
      { class: 'card result' },
      empty,
      r.data.next ? button(t('more'), () => more(r.data.next)) : null,
    );
  $('#main > .result')?.remove();
  $('#main').append(result);
  return r;
}
async function execute(id, values = {}, confirmed = false) {
  if (state.core_operations === 1 && ['board.scan', 'mail.scan'].includes(id))
    return scanAction(id, values, confirmed, 0, +state.board || 0);
  if (
    discoveryActions.has(id) ||
    (state.core_operations === 1 && operationLists.has(id)) ||
    (state.core_session_controls === 1 && sessionLists.has(id)) ||
    (state.core_runtime_controls === 1 && id === 'usertable')
  )
    return searchAction(id, values, confirmed, 0, +state.board || 0);
  const r = await api('action', { action: id, values, confirmed });
  if (r.data.check) return checkResult(r);
  if (r.data.draft && state.editing) {
    const draft = r.data.draft;
    composeDialog({
      kind: 'editing',
      title: draft.title,
      body: draft.body,
      returnView: view,
      attachmentItems: draft.attachments,
    });
    return r;
  }
  if (
    r.mutation &&
    state.core_session_controls === 1 &&
    /^file\.batch_(add|remove|clear|copy|match)$/.test(id)
  ) {
    if (!r.mutation.ok) toast(r.text.trim(), true);
    await execute('file.batch_list');
    return r;
  }
  if (r.mutation?.ok && id === 'mail.delete' && +values.id === +currentMessage?.id) {
    currentMessage = null;
    toast(r.text.trim());
    await mailPage();
    return r;
  }
  if (r.preview && state.editing) {
    const p = previewFields(r.preview);
    composeDialog({
      kind: 'editing',
      title: p.title || t('body'),
      body: p.body,
      returnView: view,
      attachmentItems: [
        ...r.preview.matchAll(/^MAIL ATTACHMENT (\d+) SIZE (\d+) NAME (.*)\r?$/gm),
      ].map((m) => ({ id: +m[1], size: +m[2], name: m[3].trim() })),
    });
    return r;
  }
  if (r.data.article) {
    renderArticle(r);
    return r;
  }
  if (r.data.message) {
    renderMail(r);
    return r;
  }
  if (r.data.tree?.length || r.data.matches?.length) {
    const rows = r.data.tree?.length ? r.data.tree : r.data.matches;
    $('#main > .result')?.remove();
    $('#main').append(
      el(
        'section',
        { class: 'card result' },
        ...rows.map((n) =>
          button(
            '↳ '.repeat(Math.min(6, +n.depth || 0)) + n.title + ' · #' + n.id,
            () => readArticle(+n.id, !!n.board),
            'list-item',
          ),
        ),
        r.data.next
          ? button(t('more'), () => api('input', { line: '+' }).then(handleResult))
          : null,
      ),
    );
    return r;
  }
  if (id === 'chat.open' || id === 'talk') {
    view = 'chat';
    chatPage();
    appendChat(r.text, true);
    return r;
  }
  if (r.data.file_boards?.length) {
    $('#main > .result')?.remove();
    $('#main').append(
      el(
        'section',
        { class: 'card result' },
        ...r.data.file_boards.map((b) =>
          button(
            b.title + ' · ' + b.path,
            () => {
              selectedFileBoard = b.path;
              filesPage();
            },
            'list-item',
          ),
        ),
      ),
    );
    return r;
  }
  if (r.data.profile) {
    const p = r.data.profile;
    showDialog(
      p.fields.HANDLE || p.login,
      el(
        'dl',
        { class: 'profile-fields' },
        ...Object.entries(p.fields).flatMap(([key, value]) => [
          el('dt', {}, key),
          el('dd', {}, value),
        ]),
      ),
    );
    return r;
  }
  if (r.data.profiles?.length) {
    $('#main > .result')?.remove();
    $('#main').append(
      card(
        ...r.data.profiles.map((p) =>
          button(
            (p.handle || p.login) + ' · #' + p.id,
            () => execute('profile.view', { login: p.login }),
            'list-item',
          ),
        ),
      ),
    );
    return r;
  }
  if (r.data.mail?.length) {
    const existing = $('#main .mail-results');
    existing?.remove();
    $('#main').append(
      el(
        'div',
        { class: 'card mail-results result' },
        ...r.data.mail.map((m) =>
          el(
            'button',
            { class: 'list-item', onClick: () => readMail(m.id) },
            el(
              'span',
              { class: 'item-copy' },
              el('strong', {}, m.title),
              el('small', {}, m.sender + ' → ' + m.recipient),
            ),
          ),
        ),
      ),
    );
    return r;
  }
  await handleResult(r);
  return r;
}
function actionPage(group) {
  const list = actions.filter((a) => a.group === group);
  const search = el('input', {
    type: 'search',
    placeholder: t('search'),
    'aria-label': t('search'),
  });
  const grid = el('div', { class: 'operation-sections' });
  const labels = {
    board: ['掲示板・記事', 'Boards & articles'],
    files: ['保管庫', 'Files'],
    people: ['会員・申請', 'Members & applications'],
    connections: ['接続・システム', 'Connections & system'],
    history: ['利用履歴', 'Usage history'],
  };
  const fill = () => {
    grid.replaceChildren();
    const visible = list.filter((a) =>
      label(a.label).toLowerCase().includes(search.value.toLowerCase()),
    );
    for (const category of group === 'admin' ? Object.keys(labels) : ['all']) {
      const rows = visible.filter((a) => category === 'all' || actionCategory(a.id) === category);
      if (!rows.length) continue;
      const cards = rows.map((a) =>
        el(
          'button',
          { class: 'card action-card', onClick: () => runAction(a.id) },
          el('strong', {}, label(a.label)),
          el('span', { class: 'muted' }, '↗'),
        ),
      );
      grid.append(
        el(
          'section',
          {},
          category !== 'all' ? el('h2', {}, labels[category][lang === 'en' ? 1 : 0]) : null,
          el('div', { class: 'action-grid' }, ...cards),
        ),
      );
    }
    if (!visible.length) grid.append(empty());
  };
  search.oninput = fill;
  fill();
  main(
    heading(group, group === 'settings' ? t('settingsSub') : ''),
    group === 'admin'
      ? el(
          'p',
          { class: 'compose-info' },
          lang === 'ja'
            ? '権限に応じた操作を表示します。バックアップ・復元は外部管理ツールを使用します。'
            : 'Actions reflect your permissions. Backup and restore use the external administration tool.',
        )
      : null,
    el('div', { class: 'action-search' }, search),
    grid,
    !state.user ? button(t('login'), () => authDialog(), 'primary-button') : null,
  );
  if (group === 'admin' && state.admin && state.link_management)
    $('#main').prepend(
      button(lang === 'ja' ? 'BBS間リンクの管理' : 'Shared-board links', linkPage),
    );
}
async function linkPage() {
  const r = await api('link');
  const ja = lang === 'ja';
  const rows = r.peers.map((p) =>
    el(
      'section',
      { class: 'card card-pad' },
      el('h3', {}, p.id),
      el(
        'p',
        {},
        (ja ? '状態: ' : 'State: ') +
          (p.paused ? (ja ? '停止中' : 'Paused') : p.error || (ja ? '同期可能' : 'Available')),
      ),
      el(
        'p',
        {},
        (ja ? '最終成功: ' : 'Last success: ') +
          (p.success ? new Date(p.success * 1000).toLocaleString() : '—'),
      ),
      el('p', {}, 'Cursor: ' + p.cursor + ' / Boards: ' + p.boards.join(', ')),
      el(
        'div',
        { class: 'button-row' },
        button(p.paused ? (ja ? '再開' : 'Resume') : ja ? '一時停止' : 'Pause', async () => {
          await api('link', { action: p.paused ? 'resume' : 'pause', peer: p.id });
          await linkPage();
        }),
        button(ja ? '再試行' : 'Retry', async () => {
          await api('link', { action: 'retry', peer: p.id });
          await linkPage();
        }),
      ),
    ),
  );
  main(
    el('h1', {}, ja ? 'BBS間リンク' : 'Shared-board links'),
    el(
      'p',
      {},
      `${ja ? '交換履歴' : 'Events'}: ${r.events} / ${ja ? '反映待ち' : 'Pending'}: ${r.pending} / ${ja ? '保留' : 'Deferred'}: ${r.deferred} / ${r.bytes.toLocaleString()} bytes`,
    ),
    button(t('refresh'), linkPage),
    ...rows,
    el('h2', {}, ja ? 'ボード巡回位置' : 'Board scan progress'),
    ...r.scans.map((s) => el('p', {}, s.board + ' : ' + s.next_id)),
    ...r.retry_reasons.map((s) => el('p', {}, s.sequence + ' : ' + s.reason)),
  );
}
function chatPage() {
  if (!state.user) return loginRequired(t('chat'));
  nav();
  const log = el('div', { class: 'chat-log', id: 'chat-log', 'aria-live': 'polite' });
  for (const row of chatHistory) log.append(chatBubble(row.text, row.own));
  const input = el('input', {
    name: 'line',
    placeholder: lang === 'ja' ? 'メッセージを入力…' : 'Write a message…',
    autocomplete: 'off',
  });
  const form = el(
    'form',
    { class: 'chat-form' },
    input,
    el('button', { type: 'submit', class: 'primary-button' }, lang === 'ja' ? '送る' : 'Send'),
  );
  form.onsubmit = async (e) => {
    e.preventDefault();
    const line = input.value;
    if (!line.trim()) return;
    input.value = '';
    try {
      if (!state.chat) await api('action', { action: 'chat.open', values: {} });
      const r = await api('chat', { body: line });
      if (r.mutation && !r.mutation.ok) {
        input.value = line;
        await handleResult(r);
        return;
      }
      appendChat(r.text, true);
    } catch {
      input.value = line;
    }
  };
  main(
    heading(
      'chat',
      lang === 'ja'
        ? 'ここにいる人と、今の会話を。'
        : 'A conversation with the people here, right now.',
      [button(t('operations'), () => actionDialog('chat'))],
    ),
    el(
      'div',
      { class: 'toolbar' },
      button(
        label(actions.find((a) => a.id === 'chat.open')?.label || 'Join'),
        () => execute('chat.open'),
        'primary-button',
      ),
      button(lang === 'ja' ? '退出' : 'Leave', () => execute('chat.exit')),
      button(lang === 'ja' ? '個別トーク' : 'Private talk', () => runAction('talk')),
    ),
    el('div', { id: 'chat-results' }),
    card(log, form),
  );
}
function chatBubble(text, own) {
  text = text
    .split('\r\n')
    .map((line) => {
      const m = /^CHAT (SAY|PRIVATE FROM|PRIVATE TO) (\d+) (\d+) ([^\t]+)\t([^\t]*)\t(.*)$/.exec(
        line,
      );
      return m
        ? (m[1] === 'SAY' ? '' : lang === 'ja' ? '[個別] ' : '[Private] ') +
            (m[5] || m[4]) +
            ': ' +
            m[6]
        : line;
    })
    .join('\n');
  return el(
    'div',
    { class: 'chat-message' + (own ? ' own' : '') },
    el('small', {}, new Intl.DateTimeFormat(lang, { timeStyle: 'short' }).format(new Date())),
    text,
  );
}
function appendChat(text, own = false) {
  if (!text.trim()) return;
  chatHistory.push({ text, own });
  if (chatHistory.length > 200) chatHistory.shift();
  const log = $('#chat-log');
  if (log) {
    log.append(chatBubble(text, own));
    while (log.children.length > 200) log.firstChild.remove();
    log.scrollTop = log.scrollHeight;
  }
}
async function filesPage(cursor = 1) {
  if (!state.user) return loginRequired(t('files'));
  const r = await api('query', { kind: 'files', cursor, path: selectedFileBoard });
  files = r.data.files || [];
  const area = template('upload');
  area.querySelector('[name=category]').value = selectedFileBoard;
  area.querySelector('[data-upload]').onclick = () => uploadFiles(area);
  const filter = el(
    'form',
    { class: 'toolbar' },
    formField(
      lang === 'ja' ? '表示するボード（配下も含む）' : 'Board to browse (including children)',
      'path',
      selectedFileBoard,
    ),
    el('button', { type: 'submit', class: 'secondary-button' }, t('refresh')),
  );
  filter.onsubmit = (e) => {
    e.preventDefault();
    selectedFileBoard = filter.elements.path.value || '-';
    filesPage();
  };
  main(
    heading('files', t('filesSub'), [
      button(lang === 'ja' ? 'ファイルボード' : 'File boards', () => execute('file.boards')),
      button(t('operations'), () => actionDialog('files')),
    ]),
    filter,
    area,
    card(
      el(
        'div',
        { class: 'section-heading card-pad' },
        el('h2', {}, t('files')),
        button(t('selection'), () => downloadSelection()),
      ),
      el(
        'div',
        { id: 'file-list', class: 'list' },
        files.length
          ? files.map((file) =>
              el(
                'div',
                { class: 'list-item' },
                el('input', {
                  type: 'checkbox',
                  value: file.id,
                  'data-file-name': file.name,
                  'aria-label': file.name,
                }),
                el(
                  'span',
                  { class: 'item-copy' },
                  el('strong', {}, file.name),
                  el(
                    'small',
                    {},
                    (file.description || '') + ' · ' + file.size.toLocaleString() + ' bytes',
                  ),
                ),
                button('↓', () => download(file.id, 'public', file.name), 'icon-button'),
              ),
            )
          : empty(),
      ),
    ),
    r.data.next ? button(t('more'), () => filesPage(r.data.next)) : null,
  );
  translate();
  await refreshResumes(area);
  dialogue(r.text);
}

function encoded(s) {
  return btoa(String.fromCharCode(...new TextEncoder().encode(s)));
}
async function uploadFiles(area) {
  if (!state.user) return loginRequired(t('upload'));
  const chosen = [...area.querySelector('[type=file]').files],
    resume = +area.querySelector('[name=resume]').value;
  if (!chosen.length || chosen.length > 16 || (resume && chosen.length !== 1)) {
    toast(
      lang === 'ja'
        ? '1〜16ファイルを選択してください。再開時は対象の1ファイルを選択します。'
        : 'Choose 1–16 files, or one file to resume.',
      true,
    );
    return;
  }
  const options = {
    kind: 'public',
    category: area.querySelector('[name=category]').value,
    description: area.querySelector('[name=description]').value,
    resume,
  };
  const controls = [...area.querySelectorAll('input,button')];
  controls.forEach((e) => (e.disabled = true));
  try {
    for (const file of chosen) {
      try {
        await uploadOne(file, options, area.querySelector('[data-transfers]'));
        if (resume) {
          area.querySelector('[name=resume]').value = '';
          area.querySelector('[data-resume-selected]').hidden = true;
        }
      } catch (error) {
        toast(error.message, true);
      }
    }
  } finally {
    controls.forEach((e) => (e.disabled = false));
    await refreshResumes(area);
  }
}

async function download(id, kind = 'public', name = 'file-' + id + '.bin') {
  try {
    const result = await api('download-ticket', { id: +id, kind, name });
    const link = el('a', { href: result.url, download: name });
    document.body.append(link);
    link.click();
    link.remove();
    toast(
      (lang === 'ja'
        ? '取得を開始しました。完了はブラウザーのダウンロード一覧で確認してください: '
        : 'Download started. Check completion in the browser: ') + name,
    );
    return true;
  } catch {
    return false;
  }
}
async function downloadSelection() {
  const selected = [...document.querySelectorAll('#file-list input:checked')];
  if (!selected.length || selected.length > 16) {
    toast(lang === 'ja' ? '1〜16ファイルを選択してください。' : 'Select 1–16 files.', true);
    return;
  }
  for (const box of selected) {
    await download(+box.value, 'public', box.dataset.fileName);
  }
}
function terminalPage() {
  const holder = el('div', { class: 'browser-terminal' });
  let escape = () => {};
  const description =
    lang === 'ja'
      ? '別のBBS接続を開きます。端末内でログインしてください。ゲームはGAMESで一覧、DOOR 番号で開始します。画面を離れると端末接続を閉じます。'
      : 'This is a separate BBS connection. Sign in inside the terminal. Use GAMES and DOOR number. Leaving this page closes the terminal.';
  main(
    heading('terminal', '', [
      button(lang === 'ja' ? 'ゲームを中断 (Ctrl+])' : 'Interrupt game (Ctrl+])', () => escape()),
    ]),
    el('p', { class: 'compose-info' }, description),
    holder,
  );
  escape = openTerminal(holder, csrf);
}
function helpPage() {
  main(
    heading('help'),
    card(
      el(
        'div',
        { class: 'card-pad' },
        el('h2', {}, messages.name || 'Liner notes'),
        el('p', {}, messages.system || ''),
        el(
          'p',
          { class: 'muted' },
          lang === 'ja'
            ? 'Webの操作は各画面のボタンから。BBSの詳しい機能説明は以下から参照できます。'
            : 'Use each page’s controls. Detailed BBS help is available below.',
        ),
      ),
    ),
    el(
      'div',
      { class: 'action-grid result' },
      ...[
        'READ',
        'POST',
        'MAIL',
        'FILES',
        'CHAT',
        'GATHER',
        'PROFILE',
        'SETTINGS',
        'EDITOR',
        ...(state.admin
          ? ['ADMINMEMBERS', 'ADMINBOARDS', 'ADMINFILES', 'ADMINCONNECTIONS', 'ADMINSTORAGE']
          : state.sigop
            ? ['SIGOP']
            : []),
      ].map((topic) => button(topic, () => execute('help', { topic }), 'card action-card')),
    ),
  );
}
$('.brand').onclick = (e) => {
  e.preventDefault();
  navigate('home');
};
async function signOut() {
  const button = $('#logout-button');
  if (!state.user || button.disabled || !confirm(t('logout') + '?')) return;
  button.disabled = true;
  try {
    await api('logout', {});
  } catch {
    return;
  } finally {
    button.disabled = false;
  }
  closeTerminal();
  socket?.close();
  clearPrivateView();
  draftDirty = false;
  state = {};
  actions = [];
  csrf = '';
  secretChallenge = '';
  connected = false;
  view = 'home';
  main(heading('home'));
  nav();
  toast(messages.goodbye || t('logout'));
  await connect();
}
$('#logout-button').onclick = signOut;
$('#account-button').onclick = () =>
  !connected ? connect() : state.user ? signOut() : authDialog();
$('#login-button').onclick = () => authDialog();
$('#new-post').onclick = () => composeDialog({ selectBoard: true });
$('#menu-toggle').onclick = () => document.body.classList.toggle('menu-open');
$('#help-footer').onclick = () => navigate('help');
$('#language').onclick = async () => {
  lang = lang === 'ja' ? 'en' : 'ja';
  localStorage.setItem('ln-web-language', lang);
  translate();
  messages = await api('messages?lang=' + lang);
  await navigate(view, true);
};
$('#theme').onclick = () => {
  const theme = document.documentElement.dataset.theme === 'dark' ? 'light' : 'dark';
  document.documentElement.dataset.theme = theme;
  localStorage.setItem('ln-web-theme', theme);
};
$('#notification-button').onclick = () => {
  $('#notice-drawer').hidden = false;
  $('#notices').replaceChildren(
    ...notices.map((n) =>
      el(
        'div',
        { class: 'notice-item' },
        el('small', {}, n.at.toLocaleTimeString()),
        el('p', {}, n.text),
      ),
    ),
  );
};
$('#close-notices').onclick = () => ($('#notice-drawer').hidden = true);
window.addEventListener('beforeunload', (e) => {
  if (draftDirty) {
    e.preventDefault();
    e.returnValue = '';
  }
});
document.documentElement.dataset.theme = localStorage.getItem('ln-web-theme') || 'light';
translate();
connect();

async function conferencePage(topic = false) {
  const actor = state.user;
  const pageView = topic ? 'topic' : 'conference';
  const withinPage = () => view === pageView && state.user === actor;
  const tr = (ja, en) => (lang === 'ja' ? ja : en);
  async function read(action, values = {}) {
    const result = await api('conference', { topic, action, ...values });
    if (!result.data.conference) throw new Error(result.text.trim() || t('empty'));
    return result.data.conference;
  }
  async function change(action, values) {
    const result = await api('conference', { topic, action, ...values });
    if (!result.mutation?.ok) {
      toast(result.text.trim() || t('unknown'), true);
      return false;
    }
    return true;
  }
  const roomSelector = el('select', { 'aria-label': tr('会議室', 'Conference room') });
  const rows = el('div', { class: 'card-pad' });
  let roomCursor = 0,
    unread = false,
    loading = false;
  async function rooms() {
    const page = await read('rooms', { cursor: roomCursor });
    if (!withinPage()) return;
    for (const room of page.rooms)
      roomSelector.append(el('option', { value: room.id }, room.title));
    roomCursor = page.next;
    moreRooms.hidden = !roomCursor;
  }
  const moreRooms = button(tr('会議室をさらに表示', 'More rooms'), async () => {
    moreRooms.disabled = true;
    try {
      await rooms();
    } finally {
      moreRooms.disabled = false;
    }
  });
  if (!topic) await rooms();
  if (!withinPage()) return;
  const tabs = el(
    'div',
    { class: 'button-row' },
    topic ? null : roomSelector,
    topic ? null : moreRooms,
    button(tr('履歴', 'History'), () => load(false)),
    button(tr('未読', 'Unread'), () => load(true)),
  );

  function mutationForm(fields, label, action, values, completed) {
    const form = el(
      'form',
      {},
      ...fields,
      el('button', { type: 'submit', class: 'primary-button' }, label),
    );
    form.onsubmit = async (event) => {
      event.preventDefault();
      const submit = form.querySelector('button');
      submit.disabled = true;
      try {
        if ((await change(action, values(form))) && withinPage()) {
          form.reset();
          await completed();
        }
      } finally {
        submit.disabled = false;
      }
    };
    return form;
  }
  const post = mutationForm(
    [
      el(
        'label',
        {},
        tr('発言（512バイトまで）', 'Message (up to 512 bytes)'),
        el('input', { name: 'body', required: true, autocomplete: 'off' }),
      ),
    ],
    t('send'),
    'post',
    (form) => ({ room: Number(roomSelector.value), body: form.elements.body.value }),
    () => {
      toast(tr('発言を保存しました。', 'Message saved.'));
      return load(unread);
    },
  );
  const manage =
    !topic && state.admin
      ? mutationForm(
          [
            el(
              'label',
              {},
              tr('会議室番号', 'Room number'),
              el('input', { name: 'room', type: 'number', min: 1, max: 1500, required: true }),
            ),
            el('label', {}, t('title'), el('input', { name: 'title', required: true })),
          ],
          tr('会議室を追加', 'Create room'),
          'create',
          (form) => ({ room: Number(form.elements.room.value), body: form.elements.title.value }),
          conferencePage,
        )
      : null;

  async function load(mode, cursor = 0) {
    if (loading) return;
    loading = true;
    tabs.querySelectorAll('button,select').forEach((item) => (item.disabled = true));
    const room = Number(roomSelector.value);
    unread = mode;
    try {
      const page = await read(mode ? 'unread' : 'history', { room, cursor });
      if (!withinPage()) return;
      const lines = page.lines.map((line) =>
        el(
          'article',
          { class: 'article' },
          el('div', { class: 'article-meta' }, line.name + ' · ' + line.time),
          el('div', { class: 'article-body' }, line.text),
          topic && (line.user === actor || state.admin)
            ? button(tr('削除', 'Delete'), async () => {
                if (
                  !withinPage() ||
                  !confirm(tr('この伝言を削除しますか？', 'Delete this notice?'))
                )
                  return;
                if ((await change('delete', { cursor: line.id })) && withinPage())
                  await load(mode, cursor);
              })
            : null,
        ),
      );
      const controls = [];
      if (mode && page.through)
        controls.push(
          button(tr('ここまで既読にする', 'Mark read through here'), async () => {
            if ((await change('seen', { room, cursor: page.through })) && withinPage())
              await load(true);
          }),
        );
      if (page.next) controls.push(button(t('more'), () => load(mode, page.next)));
      rows.replaceChildren(
        ...(lines.length ? lines : [empty()]),
        el('div', { class: 'button-row' }, controls),
      );
    } finally {
      loading = false;
      tabs.querySelectorAll('button,select').forEach((item) => (item.disabled = false));
    }
  }
  roomSelector.onchange = () => load(unread);
  main(
    heading(
      pageView,
      tr(
        '投稿・履歴・未読を端末版と共有します。',
        'Messages, history and unread positions are shared with terminal users.',
      ),
    ),
    card(el('div', { class: 'card-pad' }, tabs)),
    card(rows),
    card(el('div', { class: 'card-pad' }, post)),
    manage ? card(el('div', { class: 'card-pad' }, manage)) : null,
  );
  if (topic || roomSelector.value) await load(false);
}

async function gatherPage(cursor = 0) {
  if (!state.user) {
    actionPage('gather');
    return;
  }
  const r = await api('gather', { cursor });
  const form = el(
    'form',
    {},
    el(
      'label',
      {},
      lang === 'ja' ? '伝言（1行70文字・10行まで）' : 'Message (70 characters × 10 lines)',
      el('textarea', { name: 'body', rows: 5 }),
    ),
    el('button', { type: 'submit', class: 'primary-button' }, t('send')),
  );
  form.onsubmit = async (e) => {
    e.preventDefault();
    const submit = form.querySelector('button');
    submit.disabled = true;
    try {
      const result = await api('gather', { body: form.elements.body.value });
      if (result.mutation?.ok ?? result.text.includes('GATHER SAVED')) {
        toast(lang === 'ja' ? '伝言を保存しました。' : 'Message saved.');
        await gatherPage();
      } else await handleResult(result);
    } finally {
      submit.disabled = false;
    }
  };
  if (r.data.gather) {
    const rows = r.data.gather.map((row) =>
      el(
        'article',
        { class: 'card-pad' },
        el('strong', {}, row.handle || row.author),
        el('time', {}, row.date),
        el('div', { class: 'article-body' }, row.body),
      ),
    );
    main(
      heading('gather'),
      card(
        ...rows,
        rows.length ? null : empty(),
        r.data.next ? button(t('more'), () => gatherPage(r.data.next)) : null,
      ),
      card(el('div', { class: 'card-pad' }, form)),
    );
    return;
  }
  const retained = r.text
    .replace(/^Gather world\r\n/, '')
    .replace(/GATHER END NEXT \d+\r\n$/, '')
    .trim();
  main(
    heading('gather'),
    card(
      el(
        'div',
        { class: 'card-pad' },
        retained ? el('pre', { class: 'article-body' }, retained) : empty(),
      ),
    ),
    card(el('div', { class: 'card-pad' }, form)),
  );
  dialogue(r.text);
}

function actionField(field, value, action) {
  const profile = [
    'HANDLE',
    'BIO',
    'LOCATION',
    'OCCUPATION',
    'INTERESTS',
    'WEBSITE',
    'CONTACT',
    'MACHINE',
    'BIRTHDAY',
    'REALNAME',
    'KANA',
    'ADDRESS',
    'PHONE',
    'FROMBBS',
    'SYSOPNOTE',
  ];
  const names = {
    HANDLE: 'ハンドル',
    BIO: '自己紹介',
    LOCATION: '地域',
    OCCUPATION: '職業',
    INTERESTS: '趣味',
    WEBSITE: 'Web',
    CONTACT: '公開連絡先',
    MACHINE: '使用機種',
    BIRTHDAY: '誕生日',
    REALNAME: '氏名',
    KANA: '氏名カナ',
    ADDRESS: '住所',
    PHONE: '電話番号',
    FROMBBS: '紹介元BBS',
    SYSOPNOTE: '管理者宛てメモ',
  };
  const options =
    field.name === 'field'
      ? action === 'admin.application_set'
        ? profile
        : profile.slice(0, 13)
      : /^[A-Z0-9_-]+(?: \/ [A-Z0-9_-]+)+$/.test(field.label)
        ? field.label.split(' / ')
        : null;
  if (!options) return formField(label(field.label), field.name, value);
  return el(
    'label',
    {},
    label(field.label),
    el(
      'select',
      { name: field.name },
      ...options.map((option) =>
        el(
          'option',
          { value: option, ...(value === option ? { selected: '' } : {}) },
          field.name === 'field' && lang === 'ja' ? names[option] : option,
        ),
      ),
    ),
  );
}

let composing = false;
function collectionResult(r, more = null) {
  const data = r.data || {},
    rows = [];
  if (data.file_text)
    return el(
      'section',
      { class: 'card result' },
      el('pre', { class: 'article-body' }, data.file_text.body),
      data.next ? button(t('more'), () => more(data.next)) : null,
    );
  if (data.report)
    return reportView(data.report, {
      el,
      button,
      lang,
      action: runAction,
      available: (id) => actions.some((a) => a.id === id),
      more: () => (more ? more(data.report.next) : api('input', { line: '+' }).then(handleResult)),
    });
  for (const b of data.file_boards || [])
    rows.push(
      button(
        b.title + ' · ' + b.path,
        () => {
          selectedFileBoard = b.path;
          filesPage();
        },
        'list-item',
      ),
    );
  for (const f of data.files || [])
    rows.push(
      el(
        'div',
        { class: 'list-item' },
        el(
          'span',
          { class: 'item-copy' },
          el('strong', {}, f.name),
          el('small', {}, (f.description || '') + ' · ' + f.size.toLocaleString() + ' bytes'),
        ),
        button(t('download'), () => download(f.id, 'public', f.name)),
        button(lang === 'ja' ? '詳細' : 'Details', () =>
          execute('file.detail', { id: String(f.id) }),
        ),
      ),
    );
  for (const n of data.notes || [])
    rows.push(button(n.title + ' · #' + n.id, () => readArticle(+n.id), 'list-item'));
  for (const n of data.matches || [])
    rows.push(button(n.title + ' · #' + n.id, () => readArticle(+n.id, true), 'list-item'));
  for (const n of data.tree || [])
    rows.push(
      button(
        '↳ '.repeat(Math.min(6, +n.depth || 0)) + n.title + ' · #' + n.id,
        () => readArticle(+n.id),
        'list-item',
      ),
    );
  for (const p of data.profiles || [])
    rows.push(
      button(
        (p.handle || p.login) + ' · #' + p.id,
        () => execute('profile.view', { login: p.login }),
        'list-item',
      ),
    );
  for (const m of data.mail || [])
    rows.push(
      button(m.title + ' · ' + m.sender + ' → ' + m.recipient, () => readMail(+m.id), 'list-item'),
    );
  if (!rows.length) return null;
  return el(
    'section',
    { class: 'card result' },
    rows,
    data.next
      ? button(t('more'), () =>
          more ? more(data.next) : api('input', { line: '+' }).then(handleResult),
        )
      : null,
  );
}
function template(name) {
  const root = $('#template-' + name);
  if (!root) throw new Error('Missing HTML template: ' + name);
  return root.content.firstElementChild.cloneNode(true);
}
function loginRequired(feature, guestContinue = null) {
  const box = el(
    'div',
    {},
    el(
      'p',
      { class: 'access-notice' },
      lang === 'ja'
        ? feature + 'を利用する前にログインしてください。'
        : 'Please sign in before using ' + feature + '.',
    ),
    el(
      'div',
      { class: 'button-row' },
      button(t('login'), () => authDialog(), 'primary-button'),
      button(t('register'), () => authDialog(true)),
    ),
  );
  if (guestContinue)
    box.append(
      button(
        lang === 'ja' ? 'このボードへゲストとして投稿' : 'Continue as guest in this board',
        () => {
          $('#dialog').close();
          guestContinue();
        },
        'text-button',
      ),
    );
  showDialog(t('login'), box);
}
function breadcrumbs() {
  const root = $('#breadcrumb');
  if (!root) return;
  root.replaceChildren();
  const add = (name, handler) => {
    if (root.children.length)
      root.append(el('span', { class: 'slash', 'aria-hidden': 'true' }, '/'));
    root.append(
      handler
        ? button(name, handler, 'breadcrumb-link')
        : el('span', { 'aria-current': 'page' }, name),
    );
  };
  add(t('home'), view === 'home' ? null : () => navigate('home'));
  if (view !== 'home')
    add(
      t(view),
      view === 'board'
        ? () => {
            currentArticle = null;
            boardPage();
          }
        : null,
    );
  if (view === 'board') {
    const byId = new Map(boards.map((b) => [+b.id, b]));
    for (const node of boardPath(byId.get(selectedBoard), byId))
      add(node.title, () => openBoard(node));
    if (currentArticle) add(currentArticle.title, null);
  }
}
function renderAttachments(form) {
  form.querySelector('[data-attachment-list]').replaceChildren(
    ...form._attachments.map((a) =>
      el(
        'div',
        { class: 'attachment-row' },
        el('span', {}, a.name),
        button(
          '×',
          () => {
            form._attachments = form._attachments.filter((x) => x !== a);
            draftDirty = true;
            renderAttachments(form);
          },
          'text-button',
        ),
      ),
    ),
  );
}
async function refreshResumes(area) {
  const r = await api('resumes');
  const entries = r.uploads.filter((x) => x.kind === 'public');
  const box = area.querySelector('[data-resumes]');
  box.replaceChildren();
  if (!entries.length) return;
  box.append(
    el(
      'h3',
      {},
      lang === 'ja' ? '中断・未確認の登録を再開' : 'Resume interrupted or unconfirmed uploads',
    ),
    el(
      'p',
      { class: 'compose-info' },
      lang === 'ja'
        ? '対象を選び、同じファイルをもう一度選択してください。保存済みの位置からBBS登録を再開します。'
        : 'Select a record and choose the same local file. The BBS resumes from its confirmed offset.',
    ),
    ...entries.map((row) => {
      const choice = button(
        row.name +
          ' · #' +
          row.id +
          ' · ' +
          row.size.toLocaleString() +
          ' bytes' +
          (row.active ? (lang === 'ja' ? '（登録中）' : ' (in progress)') : ''),
        () => {
          area.querySelector('[name=resume]').value = row.id;
          area.querySelector('[name=category]').value = row.category || '-';
          area.querySelector('[name=description]').value = row.description;
          const hint = area.querySelector('[data-resume-selected]');
          hint.hidden = false;
          hint.textContent =
            (lang === 'ja' ? '再開対象: ' : 'Resuming: ') + row.name + ' (#' + row.id + ')';
        },
        'resume-choice',
      );
      choice.disabled = !!row.active;
      return choice;
    }),
  );
}
async function uploadOne(file, options, results) {
  if (file.size > 1073741824)
    throw new Error(lang === 'ja' ? '1ファイルは1GiBまでです。' : 'Maximum file size is 1 GiB.');
  const status = el('span', {}, '0%'),
    progress = el('progress', { value: 0, max: 100 }),
    row = el('div', { class: 'transfer-row' }, el('span', {}, file.name), progress, status);
  results.append(row);
  return await new Promise((resolve, reject) => {
    const xhr = new XMLHttpRequest();
    xhr.open('POST', 'api/upload?kind=' + (options.kind || 'public'));
    xhr.setRequestHeader('X-CSRF-Token', csrf);
    xhr.setRequestHeader('X-Upload-Async', '1');
    xhr.setRequestHeader('X-File-Name', encoded(file.name));
    xhr.setRequestHeader('X-File-Description', encoded(options.description || ''));
    xhr.setRequestHeader('X-File-Board-Encoded', encoded(options.category || '-'));
    if (options.resume) xhr.setRequestHeader('X-Upload-Resume', options.resume);
    xhr.upload.onprogress = (e) => {
      if (e.lengthComputable) {
        progress.value = Math.round((e.loaded / Math.max(1, e.total)) * 100);
        status.textContent =
          progress.value === 100
            ? lang === 'ja'
              ? 'BBSの登録待ち…'
              : 'Waiting for BBS…'
            : (lang === 'ja' ? '送信 ' : 'Sending ') + progress.value + '%';
      }
    };
    xhr.onload = async () => {
      let r;
      try {
        r = JSON.parse(xhr.responseText);
      } catch {
        r = {
          error:
            lang === 'ja'
              ? '完了応答を受信できませんでした。再開候補を確認してください。'
              : 'No completion response. Check the resume list.',
        };
      }
      try {
        let http = xhr.status;
        if (http === 202) {
          const job = await watchTransfer(r.transfer, status, progress);
          r = job.result || { error: t('unknown') };
          http = job.http_status;
        }
        if (http === 200) {
          progress.value = 100;
          status.textContent = (lang === 'ja' ? '登録完了 ' : 'Complete ') + '#' + r.id;
          resolve(r);
        } else {
          const text =
            (lang === 'ja' ? '未完了: ' : 'Incomplete: ') +
            (r.error || t('unknown')) +
            (r.resume_id ? ' / ' + (lang === 'ja' ? '再開番号 ' : 'Resume ID ') + r.resume_id : '');
          status.textContent = text;
          reject(Object.assign(new Error(text), r));
        }
      } catch (error) {
        status.textContent = error.message;
        reject(error);
      }
    };
    xhr.onerror = () => {
      const text =
        lang === 'ja'
          ? '通信が中断しました。再開候補から登録状況を確認してください。'
          : 'Connection interrupted. Check the resume list.';
      status.textContent = text;
      reject(new Error(text));
    };
    let checking = false;
    const timer = setInterval(async () => {
      if (checking) return;
      checking = true;
      try {
        const r = await api('progress');
        const item = r.transfers.find(
          (x) => x.name === file.name && x.kind === (options.kind || 'public') && !x.done,
        );
        if (item) {
          progress.value = Math.floor((item.sent / Math.max(1, item.expected)) * 100);
          status.textContent =
            item.phase === 'verifying'
              ? lang === 'ja'
                ? 'ハッシュ照合・登録確定中…'
                : 'Verifying and committing…'
              : (lang === 'ja' ? 'BBS登録 ' : 'BBS registration ') +
                (item.id ? '#' + item.id + ' · ' : '') +
                progress.value +
                '%';
        }
      } catch {
      } finally {
        checking = false;
      }
    }, 1500);
    xhr.addEventListener('loadend', () => clearInterval(timer));
    xhr.send(file);
  });
}
async function profileEditor() {
  const response = await api('query', { kind: 'profile', id: state.user });
  const original = response.data.profile?.fields;
  if (!original) return handleResult(response);
  const fields = [
    ['HANDLE', 'ハンドル', 'Handle'],
    ['BIO', '自己紹介', 'Biography'],
    ['LOCATION', '地域', 'Location'],
    ['OCCUPATION', '職業', 'Occupation'],
    ['INTERESTS', '趣味', 'Interests'],
    ['WEBSITE', 'Web', 'Website'],
    ['CONTACT', '公開連絡先', 'Public contact'],
    ['MACHINE', '使用機種', 'Computer'],
    ['BIRTHDAY', '誕生日', 'Birthday'],
    ['REALNAME', '氏名', 'Name'],
    ['KANA', '氏名カナ', 'Name (kana)'],
    ['ADDRESS', '住所', 'Address'],
    ['PHONE', '電話番号', 'Phone'],
  ];
  const form = template('profile');
  for (const [key, ja, en] of fields) {
    const input =
      key === 'BIO'
        ? el('textarea', { name: key }, original[key] || '')
        : el('input', { name: key, value: original[key] || '' });
    form
      .querySelector('[data-fields]')
      .append(el('label', { class: key === 'BIO' ? 'full' : '' }, lang === 'ja' ? ja : en, input));
  }
  form.querySelector('[data-cancel]').onclick = closeDialog;
  form.oninput = () => (draftDirty = true);
  form.onsubmit = async (e) => {
    e.preventDefault();
    const values = formValues(form),
      errors = form.querySelector('[data-errors]');
    errors.replaceChildren();
    const changed = fields.filter(([key]) => values[key] !== (original[key] || ''));
    const controls = [...form.querySelectorAll('input,textarea,button')];
    controls.forEach((x) => (x.disabled = true));
    composing = true;
    let failed = false;
    try {
      for (const [key, ja, en] of changed) {
        let r;
        if (key === 'BIO') {
          r = await api('action', { action: 'profile.bio', values: {} });
          if (r.state.editing)
            r = await api('compose', { kind: 'editing', title: 'Biography', body: values[key] });
        } else
          r = await api('action', {
            action: 'profile.set',
            values: { field: key, text: values[key] },
          });
        if (r.mutation?.ok === false || /^(ERR |MAIL ERROR)/m.test(r.text) || r.state.editing) {
          failed = true;
          errors.append(el('p', { class: 'danger' }, (lang === 'ja' ? ja : en) + ': ' + r.text));
          if (r.state.editing) break;
        } else original[key] = values[key];
      }
      if (!failed) {
        draftDirty = false;
        $('#dialog').close();
        toast(lang === 'ja' ? 'プロフィールを保存しました。' : 'Profile saved.');
      }
    } catch (error) {
      errors.append(el('p', { class: 'danger' }, error.message));
    } finally {
      controls.forEach((x) => (x.disabled = false));
      composing = false;
    }
  };
  showDialog(lang === 'ja' ? 'プロフィールを編集' : 'Edit profile', form);
  translate();
}

async function watchTransfer(token, status, progress) {
  for (;;) {
    const job = await api('transfer/' + encodeURIComponent(token));
    progress.value = Math.floor((job.sent / Math.max(1, job.expected)) * 100);
    status.textContent =
      job.phase === 'verifying'
        ? lang === 'ja'
          ? 'ハッシュ照合・登録確定中…'
          : 'Verifying and committing…'
        : (lang === 'ja' ? 'BBS登録 ' : 'BBS registration ') +
          (job.id ? '#' + job.id + ' · ' : '') +
          progress.value +
          '%';
    if (job.done) return job;
    await new Promise((resolve) => setTimeout(resolve, 1000));
  }
}
