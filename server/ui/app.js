// All visible copy is local. The only persisted browser preference is the language.
const words = {
  dashboard: ['Self-hosted console', '自建服务控制台', '自建服務控制台'],
  instance: ['Instance', '实例信息', '執行個體資訊'],
  member: ['Member', '普通成员', '一般成員'],
  copy: ['Copy', '复制', '複製'],
  copied: ['Copied', '已复制', '已複製'],
  selectCopy: ['Select and copy this value.', '请选中下方内容复制。', '請選取下方內容複製。'],
  shareProfile: ['Share configuration', '分享配置', '分享設定'],
  importLink: ['Import link', '导入链接', '匯入連結'],
  linkHelp: ['Paste into the server address field in Zephpane. This link contains the public address and instance key only. Check both before signing in.',
    '将链接粘贴到 Zephpane 的服务地址栏。链接只分享服务地址、实例公钥和选路设置，登录前请核对。',
    '將連結貼到 Zephpane 的服務位址欄。連結只分享服務位址、執行個體公開金鑰和路由設定，登入前請核對。'],
  backupTitle: ['Database snapshots', '数据备份', '資料備份'],
  lastSaved: ['Last snapshot from this console', '最近一次后台备份', '最近一次後台備份'],
  snapshotMissing: ['No snapshot recorded in the recent console history.', '近期没有后台备份成功记录。','近期沒有後台備份成功紀錄。'],
  runningSince: ['Started', '本次启动', '本次啟動'],
  runtimeDigest: ['Running binary SHA-256', '运行程序 SHA-256', '執行程式 SHA-256'],
  timings: ['Connection setup', '连接建立耗时', '連線建立耗時'],
  endedRequests: ['Closed requests', '已结束请求', '已結束請求'],
  acceptWait: ['Request to acceptance', '等待远端接受', '等候遠端接受'],
  signalWait: ['Acceptance to first answer', '接受后完成首次信令交换', '接受後完成首次訊號交換'],
  medianTime: ['Median', '中位数', '中位數'],
  noTiming: ['No measurements yet', '暂无样本', '暫無樣本'],
  timingHelp: [
    'Up to 128 closed requests, kept in memory until restart or clearing activity. Each stage counts only completed samples. Waiting includes manual approval. See the Mac for the first frame and control latency.',
    '统计最近 128 次已结束的请求，重启或清空审计时清除。每段只计已完成的样本。等待时间包括人工确认，首帧和操作延迟请在 Mac 上查看。',
    '統計最近 128 次已結束的請求，重啟或清空稽核時清除。每段只計已完成的樣本。等候時間包括人工確認，首幀和操作延遲請在 Mac 上查看。'],
  dbVersion: ['Database schema', '数据库版本', '資料庫版本'],
  all: ['All', '全部', '全部'],
  stale: ['Showing previous results', '正在显示上次结果', '正在顯示上次結果'],
  searchTable: ['Filter this list', '搜索列表', '搜尋清單'],
  noMatch: ['No matching items', '没有匹配的项目', '沒有符合的項目'],
  hidePassword: ['Hide password', '隐藏密码', '隱藏密碼'],
  showPassword: ['Show password', '显示密码', '顯示密碼'],
  refreshFailed: ['Saved. Refresh to see the latest status.', '操作已保存，请刷新查看最新状态。', '操作已儲存，請重新整理以查看最新狀態。'],
  relayUsage: ['Daily transfer', '今日用量', '今日用量'],
  relayLimits: ['Relay policy', '节点策略', '節點原則'],
  unlimited: ['Unlimited', '不限', '不限'],
  retryAdmin: ['Reload console', '重新载入控制台', '重新載入控制台'],
  edition: ['Self-hosted', '自建服务', '自建服務'],
  admin: ['Administrator', '管理员', '管理員'],
  account: ['Account', '账号', '帳號'],
  login: ['Sign in', '登录', '登入'],
  logout: ['Sign out', '退出登录', '登出'],
  register: ['Use invitation', '使用邀请注册', '使用邀請註冊'],
  reset: ['Recover account', '找回账号', '找回帳號'],
  welcome: ['Set up your instance', '设置自建实例', '設定自建執行個體'],
  setup: ['Create administrator', '设置管理员', '設定管理員'],
  start: ['Continue', '继续', '繼續'],
  back: ['Back', '返回', '返回'],
  step1: ['Step 1 of 2', '第 1 步，共 2 步', '第 1 步，共 2 步'],
  step2: ['Step 2 of 2', '第 2 步，共 2 步', '第 2 步，共 2 步'],
  guide: [
    'Check this address before connecting devices. The instance owner selects the HTTPS proxy, certificate, identity provider and TURN nodes in the private server configuration.',
    '请先核对设备登录地址。部署者在服务器私有配置中选择 HTTPS 反向代理、证书、身份提供方和 TURN 节点。',
    '請先核對裝置登入位址。部署者在伺服器私人設定中選擇 HTTPS 反向代理、憑證、身分提供者和 TURN 節點。',
  ],
  keyHint: [
    'Use the one-time code from setup.key in the private instance directory. It expires after 30 minutes.',
    '请使用实例私有目录下 setup.key 中的一次性初始化码，有效期 30 分钟。',
    '請使用執行個體私人目錄下 setup.key 中的一次性初始化碼，有效期 30 分鐘。',
  ],
  recoveryHint: [
    'Use the recovery code from your administrator. The instance owner can recover the administrator offline with the recover command.',
    '请向管理员索取恢复码。实例所有者可在停服后使用 recover 命令恢复管理员账号。',
    '請向管理員索取復原碼。執行個體擁有者可在停止服務後使用 recover 命令復原管理員帳號。',
  ],
  localHint: [
    'Use this instance’s local account. Organization sign-in is available in the native client when configured.',
    '在此使用本实例的本地账号。组织登录需要配置身份提供方，并通过原生客户端发起。',
    '在此使用本執行個體的本機帳號。組織登入需要設定身分提供者，並透過原生用戶端發起。',
  ],
  registered: ['Account ready', '账号已就绪', '帳號已就緒'],
  signedIn: [
    'Use this service address to enroll your device. Your administrator manages invitations and access here.',
    '登记设备时请使用下方服务地址。此页面由管理员管理邀请和访问权限。',
    '登記裝置時請使用下方服務位址。此頁面由管理員管理邀請和存取權限。',
  ],
  code: ['One-time code', '一次性码', '一次性碼'],
  username: ['Username', '用户名', '使用者名稱'],
  password: ['Password', '密码', '密碼'],
  naming: ['Use 3–48 letters, numbers, dots, underscores or hyphens. Choose a password of at least 12 characters.',
    '用户名用 3 至 48 位英文字母、数字、点、下划线或短横线。密码至少 12 个字符。',
    '使用者名稱用 3 至 48 位英文字母、數字、點、底線或連字號。密碼至少 12 個字元。'],
  overview: ['Overview', '概览', '概覽'],
  users: ['Accounts', '用户', '使用者'],
  devices: ['Devices', '设备', '裝置'],
  device: ['Device', '设备', '裝置'],
  sessions: ['Sessions', '会话', '工作階段'],
  nodes: ['Relay nodes', '中继节点', '中繼節點'],
  audit: ['Activity', '审计', '稽核'],
  online: ['Online', '在线', '線上'],
  offline: ['Offline', '离线', '離線'],
  disabled: ['Disabled', '已停用', '已停用'],
  enabled: ['Enabled', '已启用', '已啟用'],
  paused: ['Paused', '暂停接入', '暫停連入'],
  pending: ['Awaiting approval', '待确认', '待確認'],
  revoked: ['Revoked', '已撤销', '已撤銷'],
  active: ['Active', '进行中', '進行中'],
  connected: ['Connected', '已连接', '已連線'],
  onlineDevices: ['Online devices', '在线设备', '線上裝置'],
  refresh: ['Refresh', '刷新', '重新整理'],
  current: ['Updated', '更新于', '更新於'],
  address: ['Service address', '服务地址', '服務位址'],
  key: ['Instance public key', '实例公钥', '執行個體公開金鑰'],
  tls: ['Connection', '连接方式', '連線方式'],
  local: ['Loopback only · HTTP', '仅本机回环 · HTTP', '僅本機回環 · HTTP'],
  https: ['HTTPS proxy · check the certificate in your browser', 'HTTPS 反代 · 请在浏览器核验证书', 'HTTPS 反向代理 · 請在瀏覽器核對憑證'],
  oidc: ['Organization sign-in', '组织登录', '組織登入'],
  configured: ['Configured', '已配置', '已設定'],
  version: ['Version', '服务版本', '服務版本'],
  status: ['Status', '状态', '狀態'],
  backup: ['Back up now', '立即备份', '立即備份'],
  backupDone: ['Snapshot saved', '快照已保存', '快照已儲存'],
  backupHelp: [
    'Snapshots stay in the private instance directory. Protect them like the database. Restore to a new directory and re-enroll every device.',
    '快照保存在实例私有目录中，请按数据库的保密等级保管。恢复时使用新目录，所有设备需重新登记。',
    '快照儲存在執行個體私人目錄中，請依資料庫的保密等級保管。復原時使用新目錄，所有裝置需重新登記。',
  ],
  invites: ['Open invitations', '有效邀请', '有效邀請'],
  invite: ['Invite someone', '邀请用户', '邀請使用者'],
  oneTime: ['Share privately. This code is shown once and expires in 15 minutes.',
    '请通过可信渠道传递。此码仅显示一次，有效期 15 分钟。', '請透過可信管道傳遞。此碼僅顯示一次，有效期 15 分鐘。'],
  expires: ['Expires', '到期时间', '到期時間'],
  cancelInvite: ['Cancel invitation', '取消邀请', '取消邀請'],
  disable: ['Disable account', '停用账号', '停用帳號'],
  enable_oidc: ['Restore sign-in', '恢复登录', '復原登入'],
  revoke: ['Revoke device', '撤销设备', '撤銷裝置'],
  warning: [
    'This immediately ends affected sessions and revokes the associated device keys. New keys must be enrolled.',
    '这会立即结束相关会话并撤销关联的设备密钥。恢复访问需要登记新密钥。',
    '這會立即結束相關工作階段並撤銷關聯的裝置金鑰。復原存取權需要登記新金鑰。',
  ],
  tag: ['Reference', '标识', '識別碼'],
  operations: ['Actions', '操作', '操作'],
  path: ['Device pair', '设备对', '裝置配對'],
  viewer: ['Controller', '控制端', '控制端'],
  host: ['Host', '被控端', '受控端'],
  temporary: ['One-time help', '临时协助', '臨時協助'],
  opened: ['Requested', '请求时间', '請求時間'],
  end: ['End session', '结束会话', '結束工作階段'],
  endHelp: ['Both devices must reauthorize to reconnect.', '两端需要重新授权才能连接。', '兩端需要重新授權才能連線。'],
  noSessions: ['No session is using a device.', '当前没有会话占用设备。', '目前沒有工作階段占用裝置。'],
  empty: ['Nothing here yet', '暂无记录', '暫無記錄'],
  noNodes: ['No self-hosted TURN node is configured. Add a node in config.json and restart. No official relay is used.',
    '未配置自建 TURN 节点。请在 config.json 中添加并重启服务。不会调用官方中继。',
    '未設定自建 TURN 節點。請在 config.json 中加入並重新啟動服務。不會呼叫官方中繼。'],
  relayHelp: [
    'Limits apply when issuing credentials. Configure traffic shaping on coturn. Usage is the node’s cumulative report since midnight UTC. A dash means no current report.',
    '限额用于判断是否签发新凭据。实际限速需在 coturn 设置。用量取自节点自 UTC 零时起的累计上报，横线表示暂无有效数据。',
    '限額用於判斷是否簽發新憑證。實際限速需在 coturn 設定。用量取自節點自 UTC 零時起的累計回報，橫線表示暫無有效資料。',
  ],
  available: ['Available', '可用', '可用'],
  limited: ['Unavailable', '暂不可用', '暫時無法使用'],
  reserved: ['Reserved slots', '已占名额', '已占名額'],
  quota: ['Daily quota in bytes', '每日上限（字节）', '每日上限（位元組）'],
  kbps: ['Bandwidth limit in kbit/s', '带宽上限（kbit/s）', '頻寬上限（kbit/s）'],
  usage: ['Reported today', '今日已上报用量', '今日已回報用量'],
  load: ['Reported load', '已上报负载', '已回報負載'],
  capacity: ['Concurrent sessions', '会话数上限', '工作階段數上限'],
  policy: ['Edit limits', '调整限额', '調整限額'],
  meter: ['Zero disables the traffic limit. Disabling a node ends its sessions.',
    '流量或带宽填 0 表示不限。停用节点会结束相关会话。', '流量或頻寬填 0 表示不限。停用節點會結束相關工作階段。'],
  unmetered: ['Configure a reporting key before enabling traffic limits. Disabling a node ends its sessions.',
    '请配置上报密钥后再启用流量限制。停用节点会结束相关会话。', '請設定回報金鑰後再啟用流量限制。停用節點會結束相關工作階段。'],
  auditHelp: ['Latest 100 events. Only time, event type and reference are recorded.',
    '显示最近 100 条。仅记录时间、事件类型和标识。', '顯示最近 100 筆。僅記錄時間、事件類型和識別碼。'],
  clear_audit: ['Clear activity', '清除审计记录', '清除稽核記錄'],
  clearHelp: ['Stored events and connection timing samples will be removed. The clearing action is recorded.',
    '将清除全部审计记录和连接耗时样本，并记录此次操作。', '將清除所有稽核記錄和連線耗時樣本，並記錄此次操作。'],
  time: ['Time', '时间', '時間'],
  event: ['Event', '事件', '事件'],
  done: ['Done', '完成', '完成'],
  cancel: ['Cancel', '取消', '取消'],
  confirm: ['Confirm', '确认', '確認'],
  save: ['Save', '保存', '儲存'],
  updated: ['Changes saved', '已保存', '已儲存'],
  unauthorized: ['Invalid or expired credentials. Sign in again.', '凭据无效或过期，请重新登录。', '憑證無效或已過期，請重新登入。'],
  forbidden: ['Access denied', '访问被拒绝', '存取遭拒'],
  bad_request: ['Check your entries and try again.', '请检查填写内容后重试。', '請檢查填寫內容後再試。'],
  clock: ['Check the server clock.', '请检查服务器时钟。', '請檢查伺服器時鐘。'],
  storage: ['Check storage and database permissions.', '请检查存储空间和数据库权限。', '請檢查儲存空間和資料庫權限。'],
  limit: ['Limit reached. Try again later.', '已达到限制，请稍后重试。', '已達限制，請稍後再試。'],
  busy: ['Already in use. Refresh and check again.', '已被占用，请刷新后核对。', '已被占用，請重新整理後核對。'],
  network: ['Service unavailable. Check the connection.', '服务不可用，请检查连接。', '服務無法使用，請檢查連線。'],
};
const actions = {
  started: ['Server started', '服务已启动', '服務已啟動'],
  setup_opened: ['Setup opened', '开放初始化', '開放初始化'],
  setup_completed: ['Administrator created', '已设置管理员', '已設定管理員'],
  restored: ['Snapshot restored', '已恢复快照', '已復原快照'],
  login: ['Signed in', '登录成功', '登入成功'],
  login_failed: ['Sign-in failed', '登录失败', '登入失敗'],
  logout: ['Signed out', '已退出登录', '已登出'],
  registered: ['Account registered', '注册账号', '註冊帳號'],
  password_reset: ['Password reset', '重置密码', '重設密碼'],
  reset_issued: ['Recovery issued', '签发恢复码', '簽發復原碼'],
  invited: ['Invitation issued', '签发邀请', '簽發邀請'],
  invite_cancelled: ['Invitation cancelled', '已取消邀请', '已取消邀請'],
  disabled: ['Account disabled', '停用账号', '停用帳號'],
  enabled: ['Sign-in restored', '恢复登录', '復原登入'],
  backup: ['Database backed up', '备份数据库', '備份資料庫'],
  audit_cleared: ['Activity cleared', '已清除记录', '已清除記錄'],
  first_device: ['First device enrolled', '登记首台设备', '登記首部裝置'],
  personal_device: ['Personal device enrolled', '登录并登记个人设备', '登入並登記個人裝置'],
  remembered: ['Stay signed in enabled', '启用保持登录', '啟用保持登入'],
  device_login: ['Device signed back in', '设备恢复登录', '裝置恢復登入'],
  forgot_login: ['Saved login removed', '移除已保存的登录', '移除已儲存的登入'],
  pending: ['Device enrollment requested', '设备申请登记', '裝置申請登記'],
  approved: ['Device approved', '已确认设备', '已確認裝置'],
  revoked: ['Device revoked', '撤销设备', '撤銷裝置'],
  paused: ['Access paused', '暂停接入', '暫停連入'],
  resumed: ['Access resumed', '恢复接入', '恢復連入'],
  trusted: ['Trust updated', '更新信任', '更新信任'],
  untrusted: ['Trust removed', '移除信任', '移除信任'],
  assistance: ['Assistance code issued', '签发协助码', '簽發協助碼'],
  requested: ['Session requested', '请求会话', '請求工作階段'],
  accepted: ['Session accepted', '同意会话', '同意工作階段'],
  ended: ['Session ended', '结束会话', '結束工作階段'],
  expired: ['Session expired', '会话过期', '工作階段過期'],
  admin_ended: ['Ended by administrator', '管理员结束会话', '管理員結束工作階段'],
  node_disabled: ['Ended with relay', '节点停用并结束会话', '節點停用並結束工作階段'],
  relay: ['TURN credentials issued', '签发 TURN 凭据', '簽發 TURN 憑證'],
  configured: ['Relay policy changed', '更新节点策略', '更新節點原則'],
};

const byId = (id) => document.getElementById(id);
const main = byId('content'), locale = byId('locale'), dialog = byId('dialog'), notice = byId('message');
const languages = ['en', 'zh-Hans', 'zh-Hant'];
const preferred = navigator.language || 'en';
let lang = /^zh-(Hant|TW|HK|MO)/i.test(preferred) ? 2 : /^zh/i.test(preferred) ? 1 : 0;
try {
  const saved = languages.indexOf(localStorage.getItem('zp-language'));
  if (saved !== -1) lang = saved;
} catch { /* Private mode may have no storage. */ }
locale.value = languages[lang];
const tr = (key) => words[key]?.[lang] ?? words.network[lang];
const time = (seconds) => new Date(seconds * 1000).toLocaleString(languages[lang]);
let info, account, data, snapshotAt, view = 'overview', step = 'login', waiting = false, logoutTimer, noticeTimer;

// Never persist account names, device names or search terms across logins.
const filters = new Map();
let stale = false;

function el(tag, css, ...children) {
  const item = document.createElement(tag);
  if (css) item.className = css;
  item.append(...children);
  return item;
}
function button(label, callback, css = '') {
  const item = el('button', css, label);
  item.type = 'button';
  item.addEventListener('click', () => {
    if (!waiting) callback();
  });
  return item;
}
const primary = (key, action) => button(tr(key), action, 'primary');
const row = (...items) => el('div', 'row', ...items);
const pill = (key, style = '') => el('span', 'pill ' + style, tr(key));
const section = (...items) => el('section', 'panel stack', ...items);
const title = (key, ...buttons) => el('div', 'heading', el('h2', '', tr(key)), row(...buttons));

function message(label, error = false) {
  clearTimeout(noticeTimer);
  notice.className = error ? 'error' : '';
  notice.textContent = label;
  notice.hidden = false;
  noticeTimer = setTimeout(() => { notice.hidden = true; }, 6500);
}
function present(label, ...items) {
  const heading = el('h2', '', label);
  heading.id = 'dialog-title';
  dialog.replaceChildren(el('div', 'stack', heading, ...items));
  if (!dialog.open) dialog.showModal();
}
// Native dialogs dispatch close asynchronously. A new invite or a backup
// result may already have replaced the confirmation by the time it fires.
dialog.addEventListener('close', () => { if (!dialog.open) dialog.replaceChildren(); });
const close = () => dialog.close();

function clearAccount() {
  clearTimeout(logoutTimer);
  close();
  account = data = snapshotAt = undefined;
  filters.clear();
  stale = false;
  step = 'login';
  view = 'overview';
}

async function api(path, body) {
  const headers = {'Content-Type': 'application/json'};
  if (account) headers.Authorization = 'Bearer ' + account.token;
  const response = await fetch('/v1/' + path, {
    method: body ? 'POST' : 'GET', headers, body: body && JSON.stringify(body),
    cache: 'no-store', credentials: 'omit', redirect: 'error', signal: AbortSignal.timeout(15000),
  });
  const result = await response.json();
  if (!response.ok) {
    if (response.status === 401 && account) {
      clearAccount();
      render();
    }
    throw new Error(result.error);
  }
  return result;
}
const admin = (op, args = {}) => api('admin', {op, ...args});
async function run(action) {
  if (waiting) return;
  waiting = true;
  main.setAttribute('aria-busy', 'true');
  locale.disabled = true;
  try {
    await action();
  } catch (error) {
    if (dialog.open) close();
    message(tr(error.message), true);
  } finally {
    waiting = false;
    locale.disabled = false;
    main.setAttribute('aria-busy', 'false');
  }
}

function field(caption, type = 'text', config = {}) {
  const input = el('input');
  Object.assign(input, {type, required: true, ...config});
  const label = el('label', '', tr(caption), input);
  input.setAttribute('aria-label', tr(caption));
  if (type === 'checkbox') label.prepend(input);
  return {label, input};
}
function form(buttonLabel, action, ...fields) {
  const submit = el('button', 'primary', tr(buttonLabel));
  submit.type = 'submit';
  const form = el('form', '', ...fields, submit);
  form.addEventListener('submit', (event) => {
    event.preventDefault();
    run(action);
  });
  return form;
}
const details = (...fields) => el('dl', '', ...fields.flatMap(([key, value]) => [el('dt', '', tr(key)), el('dd', '', value)]));
function copyButton(label, value, input) {
  const copy = button(tr('copy'), async () => {
    try {
      await navigator.clipboard.writeText(value);
      copy.textContent = tr('copied');
      setTimeout(() => { copy.textContent = tr('copy'); }, 1600);
    } catch {
      if (input) {
        input.focus();
        input.select();
      } else {
        const box = field(label, 'text', {value, readOnly: true, autocomplete: 'off'});
        present(tr('copy'), el('p', '', tr('selectCopy')), box.label, primary('done', close));
        box.input.focus();
        box.input.select();
      }
    }
  }, 'action');
  copy.setAttribute('aria-label', tr('copy') + ' · ' + tr(label));
  return copy;
}
function profileLink() {
  // Match ServiceFields.h. This is a bootstrap URL, never a login ticket.
  const origin = info.origin;
  if (!origin || origin.length > 240 || !/^[A-Za-z0-9_-]{43}$/.test(info.public_key)) return '';
  if (!/^https:\/\/[^/?#@]+$|^http:\/\/(127\.0\.0\.1|\[::1\])(:\d+)?$/.test(origin)) return '';
  return 'zephpane://server?v=1&origin=' + encodeURIComponent(origin) + '&pin=' + info.public_key + '&mode=auto&node=';
}
function profileDialog() {
  const value = profileLink();
  if (!value) { message(tr('network'), true); return; }
  const link = field('importLink', 'text', {value, readOnly: true, autocomplete: 'off'});
  link.input.addEventListener('focus', () => link.input.select());
  present(tr('shareProfile'), el('p', '', tr('linkHelp')), link.label,
    row(copyButton('importLink', value, link.input), primary('done', close)));
}
const copyValue = (key, value) => el('div', 'copy-value', el('code', '', value), copyButton(key, value));
const address = () => details(['address', copyValue('address', info.origin)],
  ['key', copyValue('key', info.public_key)], ['tls', tr(info.origin.startsWith('https:') ? 'https' : 'local')],
  ['oidc', tr(info.oidc ? 'configured' : 'disabled')]);

function wizard() {
  const card = el('section', 'wizard stack panel');
  const brand = byId('edition').parentNode?.querySelector('svg');
  if (brand) {
    const mark = brand.cloneNode(true);
    for (const id of ['a', 'b']) {
      mark.querySelector('#' + id).id = 'wizard-' + id;
      mark.querySelector('[fill="url(#' + id + ')"]').setAttribute('fill', 'url(#wizard-' + id + ')');
    }
    card.append(mark);
  }
  const change = (page) => { step = page; render(); byId('main').focus(); };
  if (!info) {
    card.append(el('h1', '', tr('network')), primary('refresh', boot));
  } else if (account) {
    if (account.admin) {
      card.append(el('h1', '', tr('dashboard')), el('p', '', tr('network')), primary('retryAdmin', () => run(refresh)));
    } else {
      card.append(el('h1', '', account.login), pill('member', 'good'), el('p', '', tr('signedIn')),
        address(), button(tr('shareProfile'), profileDialog, 'primary'));
    }
  } else if (step === 'welcome') {
    card.append(el('span', 'eyebrow', tr('step1')), el('h1', '', tr('welcome')),
      el('p', '', tr('guide')), address(), primary('start', () => change('setup')));
  } else {
    const creating = step !== 'login';
    if (step === 'setup') card.append(el('span', 'eyebrow', tr('step2')));
    card.append(el('h1', '', tr(step === 'login' ? 'dashboard' : step)));
    const intro = {setup: 'keyHint', login: 'localHint', reset: 'recoveryHint'}[step];
    if (intro) card.append(el('p', '', tr(intro)));
    const code = field('code', 'password', {autocomplete: 'one-time-code', maxLength: 128});
    const user = field('username', 'text', {autocomplete: 'username', maxLength: 48,
      minLength: 3, pattern: '[a-zA-Z0-9._\\-]{3,48}', autocapitalize: 'off'});
    const pass = field('password', 'password', {autocomplete: creating ? 'new-password' : 'current-password',
      minLength: 12, maxLength: 256});
    const reveal = button(tr('showPassword'), () => {
      pass.input.type = pass.input.type === 'password' ? 'text' : 'password';
      reveal.textContent = tr(pass.input.type === 'password' ? 'showPassword' : 'hidePassword');
      reveal.setAttribute('aria-pressed', String(pass.input.type !== 'password'));
    }, 'reveal quiet');
    reveal.setAttribute('aria-pressed', 'false');
    const fields = [user.label, el('div', 'password', pass.label, reveal)];
    if (creating) fields.unshift(el('small', '', tr('naming')), code.label);
    card.append(form(step, async () => {
      const request = {login: user.input.value.trim(), password: pass.input.value};
      if (creating) request.code = code.input.value.trim();
      pass.input.value = code.input.value = '';
      account = await api(step, request);
      logoutTimer = setTimeout(() => { clearAccount(); render(); message(tr('unauthorized'), true); }, 900000);
      info = await api('info');
      if (account.admin) await refresh();
      else render();
    }, ...fields));
    const pages = info.setup ? ['welcome'] : ['login', 'register', 'reset'].filter((key) => key !== step);
    card.append(row(...pages.map((key) => button(tr(key === 'welcome' ? 'back' : key), () => change(key), 'quiet'))));
  }
  return card;
}

function table(label, columns, rows, empty = 'empty', states = []) {
  if (!rows.length) return el('p', 'empty', tr(empty));
  const heads = columns.map((key) => el('th', '', tr(key)));
  heads.forEach((th) => { th.scope = 'col'; });
  const list = rows.map((items) => el('tr', '', ...items.map((item) => el('td', '', item))));
  const table = el('table', '', el('thead', '', el('tr', '', ...heads)), el('tbody', '', ...list));
  table.setAttribute('aria-label', tr(label));
  const scroller = el('div', 'table', table);
  scroller.tabIndex = 0;
  scroller.setAttribute('role', 'region');
  scroller.setAttribute('aria-label', tr(label));
  const filter = filters.get(label) || {q: '', state: 'all'};
  const choices = [...new Set(['all', ...states, filter.state])];
  const useStates = choices.length > 2 || filter.state !== 'all';
  const useSearch = rows.length >= 6 || filter.q;
  if (!useSearch && !useStates) return scroller;
  filters.set(label, filter);
  const search = el('input', 'filter');
  search.type = 'search';
  search.autocomplete = 'off';
  search.value = filter.q;
  search.placeholder = tr('searchTable');
  search.setAttribute('aria-label', tr('searchTable') + ' · ' + tr(label));
  const emptyResult = el('p', 'empty', tr('noMatch'));
  const options = row();
  options.setAttribute('role', 'group');
  options.setAttribute('aria-label', tr(label) + ' · ' + tr('status'));
  const buttons = new Map();
  const apply = () => {
    const q = filter.q.trim().toLocaleLowerCase();
    let matches = 0;
    list.forEach((entry, index) => {
      entry.hidden = (filter.state !== 'all' && states[index] !== filter.state) ||
        (q !== '' && !entry.textContent.toLocaleLowerCase().includes(q));
      if (!entry.hidden) matches++;
    });
    for (const [key, item] of buttons)
      item.setAttribute('aria-pressed', String(key === filter.state));
    emptyResult.hidden = matches !== 0;
    scroller.hidden = !matches;
  };
  if (useStates) {
    for (const key of choices) {
      const count = key === 'all' ? rows.length : states.filter((s) => s === key).length;
      const item = button(tr(key) + ' ' + count, () => {
        filter.state = key;
        apply();
      }, 'action facet');
      buttons.set(key, item);
      options.append(item);
    }
  }
  search.addEventListener('input', () => {
    filter.q = search.value;
    apply();
  });
  apply();
  return el('div', 'stack results', row(...(useSearch ? [search] : []),
    ...(useStates ? [options] : [])), scroller, emptyResult);
}
const nameOf = (uid) => data.users.find((u) => u.id === uid)?.login || '—';
const idTag = (id) => el('small', '', id.slice(0, 10));
function codeDialog(result) {
  const key = field('code', 'text', {value: result.code, readOnly: true, autocomplete: 'off'});
  key.input.addEventListener('focus', () => key.input.select());
  present(tr('code'), el('p', '', tr('oneTime')), key.label,
    el('small', '', tr('expires') + ' ' + time(result.expires)),
    row(copyButton('code', result.code, key.input), primary('done', close)));
}
async function change(op, args) {
  const result = await admin(op, args);
  close();
  if (result.code) codeDialog(result);
  else if (result.file) {
    if (result.created) snapshotAt = time(result.created);
    present(tr('backupDone'), el('code', 'info', result.file), el('p', '', tr('backupHelp')), primary('done', close));
  } else message(tr('updated'));
  // Never discard a one-time code because a later overview fetch failed.
  try { await refresh(); }
  catch { if (account) message(tr('refreshFailed'), true); }
}
function confirmAction(label, summary, op, args, help = '') {
  const action = button(tr(label), () => {
    present(tr(label), el('p', 'info', summary), ...(help ? [el('p', '', tr(help))] : []),
      row(button(tr('cancel'), close), primary('confirm', () => run(() => change(op, args)))));
  }, 'action' + (op === 'enable_oidc' ? '' : ' danger'));
  action.setAttribute('aria-label', tr(label) + ' ' + summary);
  return action;
}
function navigate(key) {
  view = key;
  render();
  byId('main').focus();
}
const deviceState = (d) => d.state !== 'active' ? d.state :
    d.paused ? 'paused' : d.online ? 'online' : 'offline';

function connectionTimes(sample) {
  const duration = (ms) => ms < 1000 ? ms + ' ms' : (ms / 1000).toFixed(2) + ' s';
  const stage = (part) => !part?.count ? tr('noTiming') :
    [part.count + ' / ' + sample.ended, tr('medianTime') + ' ' + duration(part.median_ms),
      'P95 ' + duration(part.p95_ms)].join('  ·  ');
  return section(title('timings'),
    details(['endedRequests', String(sample.ended)], ['acceptWait', stage(sample.accept)],
      ['signalWait', stage(sample.exchange)]),
    el('p', '', tr('timingHelp')));
}
function overview() {
  const metrics = el('div', 'metrics');
  for (const [key, value, page] of [
    ['users', data.users.length, 'users'],
    ['onlineDevices', data.devices.filter((d) => deviceState(d) === 'online').length, 'devices'],
    ['sessions', data.sessions.length, 'sessions'],
    ['nodes', data.nodes.length, 'nodes'],
  ]) {
    const item = button(tr(key), () => {
      // A count on the overview always opens the exact set it counted.
      filters.set(page, {q: '', state: key === 'onlineDevices' ? 'online' : 'all'});
      navigate(page);
    }, 'metric');
    item.append(el('strong', '', String(value)));
    metrics.append(item);
  }
  const runtime = data.runtime || {};
  const saved = runtime.admin_snapshot ? time(runtime.admin_snapshot) : snapshotAt;
  const fields = [['admin', data.login], ['version', data.version]];
  if (runtime.started) fields.push(['runningSince', time(runtime.started)]);
  if (runtime.schema) fields.push(['dbVersion', String(runtime.schema)]);
  if (/^[a-f0-9]{64}$/.test(runtime.sha256)) {
    fields.push(['runtimeDigest', copyValue('runtimeDigest', runtime.sha256)]);
  }
  return [metrics, section(title('instance', button(tr('shareProfile'), profileDialog, 'action')), address(),
    details(...fields)),
    ...(data.connection_times ? [connectionTimes(data.connection_times)] : []),
    section(title('backupTitle', primary('backup', () => run(() => change('backup')))),
      saved ? el('p', 'saved', tr('lastSaved') + ' · ' + saved) : el('p', '', tr('snapshotMissing')),
      el('p', '', tr('backupHelp')))];
}
function users() {
  const rows = data.users.map((user) => {
    const ops = row();
    if (!user.admin) {
      if (user.oidc && user.disabled) ops.append(confirmAction('enable_oidc', user.login, 'enable_oidc', {user: user.id}));
      if (!user.oidc) ops.append(confirmAction('reset', user.login, 'reset', {user: user.id}, 'warning'));
      if (!user.disabled) ops.append(confirmAction('disable', user.login, 'disable', {user: user.id}, 'warning'));
    }
    return [el('div', '', user.login, idTag(user.id)), user.admin ? tr('admin') : user.oidc ? 'OIDC' : tr('account'),
      user.disabled ? pill('disabled', 'dim') : pill('enabled', 'good'), ops];
  });
  const invites = data.invites.map((i) => [idTag(i.id), i.account ? nameOf(i.account) : tr('register'),
    time(i.expires), confirmAction('cancelInvite', i.id.slice(0, 10), 'cancel_invite', {id: i.id})]);
  return [section(title('users', primary('invite', () => run(() => change('invite')))),
    table('users', ['username', 'account', 'status', 'operations'], rows, 'empty',
      data.users.map((u) => u.disabled ? 'disabled' : 'enabled'))),
    section(title('invites'), table('invites', ['tag', 'account', 'expires', 'operations'], invites))];
}
function devices() {
  const rows = data.devices.map((d) => {
    const state = deviceState(d);
    return [el('div', '', d.name, idTag(d.id)), nameOf(d.user), pill(state, state === 'online' ? 'good' : 'dim'),
      d.state === 'revoked' ? '—' : confirmAction('revoke', d.name + ' · ' + d.id.slice(0, 10), 'revoke', {device: d.id}, 'warning')];
  });
  return [section(title('devices'), table('devices', ['device', 'account', 'status', 'operations'], rows,
    'empty', data.devices.map(deviceState)))];
}
function sessions() {
  const deviceName = (id) => data.devices.find((d) => d.id === id)?.name || id.slice(0, 10);
  const rows = data.sessions.map((s) => {
    const pair = deviceName(s.viewer) + ' → ' + deviceName(s.host);
    return [el('div', '', pair, idTag(s.id)), s.temporary ? tr('temporary') : tr('account'),
      pill(s.active ? 'active' : 'pending', s.active ? 'good' : ''), time(s.opened),
      confirmAction('end', pair + ' · ' + s.id.slice(0, 10), 'end', {session: s.id}, 'endHelp')];
  });
  return [section(title('sessions'), table('sessions', ['path', 'account', 'status', 'opened', 'operations'], rows, 'noSessions',
    data.sessions.map((s) => s.active ? 'active' : 'pending')))];
}
function editNode(n) {
  const enabled = field('enabled', 'checkbox', {checked: n.limits.enabled, required: false});
  const sessions = field('capacity', 'number', {value: n.limits.sessions, min: 1, max: 128});
  const kbps = field('kbps', 'number', {value: n.limits.kbps, min: 0, max: 100000000, disabled: !n.reporting});
  const quota = field('quota', 'number', {value: n.limits.quota, min: 0, max: Number.MAX_SAFE_INTEGER, disabled: !n.reporting});
  present(tr('policy') + ' · ' + n.id, el('p', '', tr(n.reporting ? 'meter' : 'unmetered')),
    form('save', () => change('node', {id: n.id, limits: {
      enabled: enabled.input.checked, sessions: sessions.input.valueAsNumber,
      quota: quota.input.valueAsNumber, kbps: kbps.input.valueAsNumber,
    }}), enabled.label, sessions.label, kbps.label, quota.label), button(tr('cancel'), close));
}
function nodes() {
  const number = (v, units) => v == null ? '—' : v.toLocaleString(languages[lang]) + units;
  const cap = (n, units) => n ? number(n, units) : tr('unlimited');
  const metric = (key, value) => el('div', 'reading', el('small', '', tr(key)), el('strong', '', value));
  const cards = data.nodes.map((n) => {
    const ready = n.limits.enabled && n.available;
    const status = pill(!n.limits.enabled ? 'disabled' : ready ? 'available' : 'limited', ready ? 'good' : 'dim');
    return section(el('div', 'heading', row(el('h2', '', n.id), status),
        button(tr('policy'), () => editNode(n), 'action')),
      el('div', 'node-values',
        metric('reserved', n.reserved + ' / ' + n.limits.sessions),
        metric('relayUsage', number(n.bytes, ' B')),
        metric('load', number(n.load, ' kbit/s'))),
      el('div', 'balance', el('strong', '', tr('relayLimits')), el('p', '', n.reporting
        ? cap(n.limits.kbps, ' kbit/s') + '  ·  ' + cap(n.limits.quota, ' B')
        : tr('unmetered'))));
  });
  return [el('p', '', tr('relayHelp')), ...(cards.length ? cards : [section(el('p', 'empty', tr('noNodes')))])];
}
function audit() {
  const rows = data.audit.map((a) => [time(a.at), actions[a.action]?.[lang] || '—', a.object ? idTag(a.object) : '—']);
  return [section(title('audit', confirmAction('clear_audit', tr('clearHelp'), 'clear_audit', {})),
    el('p', '', tr('auditHelp')), table('audit', ['time', 'event', 'tag'], rows))];
}
const pages = {overview, users, devices, sessions, nodes, audit};

function navIcon(key) {
  const paths = {
    overview: 'M3 3h7v7H3zM14 3h7v7h-7zM3 14h7v7H3zM14 14h7v7h-7z',
    users: 'M16 21v-2a4 4 0 0 0-4-4H6a4 4 0 0 0-4 4v2 M13 7a4 4 0 1 1-8 0a4 4 0 1 1 8 0 M17 3a4 4 0 0 1 0 8 M22 21v-2a4 4 0 0 0-3-4',
    devices: 'M10 17H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h13a2 2 0 0 1 2 2v2 M6 21h5M9 17v4 M16 10h4a1 1 0 0 1 1 1v9a1 1 0 0 1-1 1h-4a1 1 0 0 1-1-1v-9a1 1 0 0 1 1-1',
    sessions: 'M5 7h15l-4-4m4 4-4 4 M19 17H4l4-4m-4 4 4 4',
    nodes: 'M9 3h6v6H9z M3 16h6v5H3z M15 16h6v5h-6z M12 9v3M6 16v-4h12v4',
    audit: 'M4 11a8.5 8.5 0 1 1 2 7M4 5v6h6M12 7v5l4 2',
  };
  const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  svg.setAttribute('viewBox', '0 0 24 24');
  svg.setAttribute('aria-hidden', 'true');
  const path = document.createElementNS('http://www.w3.org/2000/svg', 'path');
  path.setAttribute('d', paths[key]);
  svg.append(path);
  return svg;
}
function render() {
  document.documentElement.lang = languages[lang];
  document.title = 'Zephpane · ' + tr('edition');
  byId('edition').textContent = tr('edition');
  const identity = byId('identity');
  identity.hidden = !account;
  identity.textContent = account?.login || '';
  byId('logout').hidden = !account;
  byId('logout').textContent = tr('logout');
  if (!data) { main.replaceChildren(wizard()); return; }
  const nav = el('nav');
  nav.setAttribute('aria-label', tr('dashboard'));
  for (const key of Object.keys(pages)) {
    const tab = button(tr(key), () => navigate(key));
    tab.setAttribute('data-page', key);
    tab.append(navIcon(key));
    if (key === view) tab.setAttribute('aria-current', 'page');
    nav.append(tab);
  }
  const meta = row(stale ? pill('stale', 'stale') : pill('connected', 'good'),
    el('small', '', tr('current') + ' ' + time(data.server_time)),
    button(tr('refresh'), () => run(refresh)));
  main.replaceChildren(nav, el('div', 'heading page-head', el('h1', '', tr(view)), meta), ...pages[view]());
}
async function refresh() {
  const current = account;
  try {
    const snapshot = await admin('overview');
    if (current && account === current) {
      stale = false;
      data = snapshot;
      render();
    }
  } catch (error) {
    if (current && account === current && data) {
      stale = true;
      render();
    }
    throw error;
  }
}
byId('logout').addEventListener('click', () => run(async () => {
  try { await api('logout', {}); } finally { clearAccount(); render(); }
}));
locale.addEventListener('change', () => {
  lang = languages.indexOf(locale.value);
  try { localStorage.setItem('zp-language', locale.value); } catch { /* optional */ }
  render();
});
window.addEventListener('pagehide', () => { clearAccount(); main.replaceChildren(); });
window.addEventListener('pageshow', (event) => { if (event.persisted) boot(); });
function boot() {
  return run(async () => {
    try { info = await api('info'); step = info.setup ? 'welcome' : 'login'; }
    finally { render(); }
  });
}
boot();
