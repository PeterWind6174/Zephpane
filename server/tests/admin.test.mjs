// No browser, system desktop or third-party JavaScript. Exercise the served module with a
// narrow DOM fixture. Keyboard focus, visual layout and assistive technology still need a browser.
import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync, readdirSync} from 'node:fs';
import {join} from 'node:path';
import vm from 'node:vm';
import {Device} from '../examples/client.mjs';
import {cli, sandbox, secret, writePrivate} from './support.mjs';

class Element extends EventTarget {
  constructor(tag) {
    super();
    this.tagName = tag;
    this.children = [];
    this.attrs = {};
    this.open = false;
  }
  setAttribute(name, value) { this.attrs[name] = value; }
  append(...items) { this.children.push(...items); }
  prepend(item) { this.children = [item, ...this.children.filter((c) => c !== item)]; }
  replaceChildren(...items) { this.children = items; }
  get textContent() { return this.children.map((item) => item instanceof Element ? item.textContent : String(item)).join(' '); }
  set textContent(text) { this.replaceChildren(text); }
  get valueAsNumber() { return Number(this.value); }
  flatten() { return [this, ...this.children.flatMap((item) => item instanceof Element ? item.flatten() : [])]; }
  all(tag) { return this.flatten().filter((c) => c.tagName === tag); }
  click() { this.dispatchEvent(new Event('click')); }
  submit() { this.dispatchEvent(new Event('submit', {cancelable: true})); }
  showModal() { this.open = true; }
  close() { if (this.open) { this.open = false; this.dispatchEvent(new Event('close')); } }
  focus() {}
  select() {}
}

test('embedded administration module exercises onboarding, invitation, nodes, revocation and all three languages', async (t) => {
  const {serve, path} = sandbox(t);
  const dir = path('state');
  cli(dir, ['init']);
  writePrivate(join(dir, 'config.json'), JSON.stringify({nodes: [{id: 'lab', secret: secret(),
    urls: ['turns:127.0.0.1:5349?transport=tcp']}]}));
  const {origin, info, api} = await serve(dir);
  const get = async (url) => {
    const response = await fetch(origin + url);
    assert.equal(response.status, 200);
    return response.text();
  };
  const markup = await get('/');
  const css = await get('/app.css');
  const script = await get('/app.js');
  assert.doesNotMatch(markup + css + script, /innerHTML|document\.write|@import|<script[^>]*src="https?:/);
  assert.match(css, /prefers-color-scheme: dark/);
  assert.match(css, /prefers-contrast: more/);
  assert.match(css, /focus-visible/);
  assert.match(markup, /aria-live="polite"/);
  const elements = Object.fromEntries([...markup.matchAll(/<([a-z]+) [^>]*?id="([^"]+)"/g)].map(([,tag,id]) => [id,new Element(tag)]));
  const state = new Map();
  const timerHandles = [];
  t.after(() => timerHandles.forEach(clearTimeout));
  const context = vm.createContext({
    document: {
      documentElement: {}, getElementById: (id) => elements[id],
      createElement: (tag) => new Element(tag), createElementNS: (_ns, tag) => new Element(tag),
    },
    navigator: {language: 'zh-CN'}, window: new EventTarget(),
    localStorage: {getItem: (key) => state.get(key), setItem: (key, value) => state.set(key, value)},
    fetch: (url, opts) => fetch(origin + url, opts), AbortSignal,
    setTimeout: (...args) => { const handle = setTimeout(...args); timerHandles.push(handle); return handle; }, clearTimeout,
  });
  await vm.runInContext(script, context);
  const evaluate = (code) => vm.runInContext(code, context);
  const {content, locale, dialog, logout} = elements;
  const settle = async () => {
    const start = performance.now();
    while (evaluate('waiting')) {
      assert.ok(performance.now() - start < 12000, 'UI operation timed out');
      await new Promise((resolve) => setImmediate(resolve));
    }
  };
  const click = (container, caption) => {
    const button = container.all('button').find((b) => b.textContent.startsWith(caption));
    assert.ok(button, 'Missing control ' + caption);
    button.click();
  };
  assert.match(content.textContent, /设置自建实例/);
  click(content, '继续');
  const values = [readFileSync(join(dir,'setup.key'), 'utf8').trim(), 'admin', secret()];
  const form = content.all('form')[0];
  form.all('input').forEach((input,i) => {input.value = values[i];});
  form.submit();
  await settle();
  assert.match(content.textContent, /在线设备/);
  assert.match(content.textContent, /连接建立耗时/);
  assert.match(content.textContent, /暂无样本/);
  const sample = evaluate('connectionTimes({ended:3,accept:{count:2,median_ms:40,p95_ms:1100}})');
  assert.match(sample.textContent, /2 \/ 3.*40 ms.*P95 1.10 s/);
  const network = context.fetch;
  context.fetch = () => Promise.reject(new Error('network'));
  click(content, '刷新');
  await settle();
  assert.match(content.textContent, /正在显示上次结果/);
  context.fetch = network;
  click(content, '刷新');
  await settle();
  assert.doesNotMatch(content.textContent, /正在显示上次结果/);
  click(content, '分享配置');
  const link = dialog.all('input')[0].value;
  assert.equal(link, 'zephpane://server?v=1&origin=' + encodeURIComponent(info.origin) +
    '&pin=' + info.public_key + '&mode=auto&node=');
  assert.ok(!link.includes(values[2]));
  click(dialog, '完成');
  click(content, '立即备份');
  await settle();
  assert.match(dialog.textContent, /backup-.*sqlite/);
  click(dialog, '完成');
  assert.match(content.textContent, /最近一次后台备份/);
  assert.match(content.textContent, /运行程序 SHA-256/);
  assert.match(content.textContent, /[a-f0-9]{64}/);
  click(content, '用户');
  click(content, '邀请用户');
  await settle();
  assert.equal(dialog.open, true);
  const invite = dialog.all('input')[0].value;
  assert.equal(invite.length, 32);
  click(dialog, '完成');
  assert.equal(dialog.textContent.includes(invite), false);
  const memberPass = secret();
  const account = await api('register', {login: 'tester', password: memberPass, code: invite});
  const device = new Device(info, '<img src=x onerror=alert(1)>');
  await device.enroll(account);
  click(content, '刷新');
  await settle();
  click(content, '概览');
  click(content, '在线设备');
  assert.equal(evaluate("filters.get('devices').state"), 'online');
  click(content, '刷新');
  await settle();
  assert.equal(evaluate("filters.get('devices').state"), 'online');
  assert.equal(content.all('button').find((b) => b.textContent.startsWith('在线 ')).attrs['aria-pressed'], 'true');
  click(content, '全部');
  assert.ok(!content.all('tbody')[0].all('tr')[0].hidden);
  assert.match(content.textContent, /<img src=x/);
  assert.equal(content.all('img').length, 0);
  click(content, '撤销设备');
  assert.equal(dialog.open, true);
  click(dialog, '确认');
  await settle();
  assert.match(content.textContent, /已撤销/);
  click(content, '中继节点');
  click(content, '调整限额');
  const policy = dialog.all('form')[0];
  const fields = policy.all('input');
  assert.equal(fields[2].disabled, true);
  fields[0].checked = true;
  policy.submit();
  await settle();
  assert.match(content.textContent, /可用/);
  for (const [code, heading] of [['en','Activity'], ['zh-Hant','稽核'], ['zh-Hans','审计']]) {
    locale.value = code;
    locale.dispatchEvent(new Event('change'));
    click(content, heading);
    assert.doesNotMatch(content.textContent, /undefined|\[object Object\]/);
    assert.equal(context.document.documentElement.lang, code);
  }
  const filter = content.all('input').find((item) => item.type === 'search');
  assert.ok(filter);
  filter.value = 'none-for-this-audit-search';
  filter.dispatchEvent(new Event('input'));
  click(content, '刷新');
  await settle();
  assert.equal(content.all('input').find((item) => item.type === 'search').value, filter.value);
  assert.ok(content.all('tbody')[0].all('tr').every((item) => item.hidden));
  const dictionary = evaluate('({words, actions})');
  for (const labels of Object.values({...dictionary.words, ...dictionary.actions})) {
    assert.equal(labels.length, 3);
    assert.ok(labels.every((s) => s.length > 0));
  }
  const src = new URL('../src/', import.meta.url);
  const text = readdirSync(src).filter((name) => name.endsWith('.rs'))
    .map((name) => readFileSync(new URL(name, src), 'utf8')).join('\n');
  for (const match of text.matchAll(/audit\([^;]{0,90}?,\s*"([a-z_]+)",/gs)) {
    assert.ok(dictionary.actions[match[1]], 'Untranslated audit event ' + match[1]);
  }
  logout.click();
  await settle();
  assert.match(content.textContent, /登录/);
  assert.equal(evaluate('filters.size'), 0);
  const signIn = content.all('form')[0];
  const [username, password] = signIn.all('input');
  username.value = 'tester';
  password.value = memberPass;
  signIn.submit();
  await settle();
  assert.match(content.textContent, /普通成员/);
  assert.doesNotMatch(content.textContent, /立即备份|撤销设备|邀请用户/);
  click(content, '分享配置');
  assert.equal(dialog.all('input')[0].value, link);
  click(dialog, '完成');
  logout.click();
  await settle();
  assert.deepEqual([...state.keys()], ['zp-language']);
});
