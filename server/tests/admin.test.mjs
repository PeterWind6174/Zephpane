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
      createElement: (tag) => new Element(tag),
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
  click(content, '用户');
  click(content, '邀请用户');
  await settle();
  assert.equal(dialog.open, true);
  const invite = dialog.all('input')[0].value;
  assert.equal(invite.length, 32);
  click(dialog, '完成');
  assert.equal(dialog.textContent.includes(invite), false);
  const account = await api('register', {login: 'tester', password: secret(), code: invite});
  const device = new Device(info, '<img src=x onerror=alert(1)>');
  await device.enroll(account);
  click(content, '刷新');
  await settle();
  click(content, '设备');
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
  assert.deepEqual([...state.keys()], ['zp-language']);
});
