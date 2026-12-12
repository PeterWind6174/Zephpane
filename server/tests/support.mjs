import assert from 'node:assert/strict';
import {execFileSync, spawn, spawnSync} from 'node:child_process';
import {once} from 'node:events';
import {
  existsSync, mkdtempDisposableSync, readFileSync, statSync, writeFileSync,
} from 'node:fs';
import {tmpdir} from 'node:os';
import {join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {call, discover, random, Device} from '../examples/client.mjs';

const localTarget = fileURLToPath(new URL('../target/', import.meta.url));
const executable = process.env.ZP_TEST_BINARY ||
  join(process.env.CARGO_TARGET_DIR || localTarget, 'debug', 'zephpane-server');
const env = (dir) => ({...process.env, ZP_STATE: dir, ZP_LISTEN: '127.0.0.1:0'});
export const secret = () => random(32);
export const writePrivate = (path, value) => writeFileSync(path, value, {mode: 0o600});

export function cli(dir, args, ok = true, extras = {}) {
  const result = spawnSync(executable, args, {
    env: {...env(dir), ...extras}, encoding: 'utf8', timeout: 15000,
  });
  assert.ifError(result.error);
  if (ok) assert.equal(result.status, 0, result.stderr);
  else assert.notEqual(result.status, 0);
  return result.stdout.trim();
}

export function sandbox(t) {
  const root = mkdtempDisposableSync(join(tmpdir(), 'zp-synthetic-'));
  const children = new Set();
  t.after(async () => {
    for (const child of children) await child.stop();
    root.remove();
  });
  const path = (name) => resolve(root.path, name);
  const serve = async (dir, {deferDiscovery = false} = {}) => {
    const proc = spawn(executable, ['serve'], {env: env(dir), stdio: ['ignore', 'pipe', 'pipe']});
    const close = once(proc, 'close');
    const stop = async () => {
      if (proc.exitCode === null && proc.signalCode === null) proc.kill('SIGTERM');
      const timer = setTimeout(() => proc.kill('SIGKILL'), 3000);
      try { await close; } finally { clearTimeout(timer); }
      children.delete(child);
    };
    const child = {stop};
    children.add(child);
    let log = '';
    proc.stderr.on('data', (data) => { log += data; });
    const line = await Promise.race([
      once(proc.stdout, 'data').then(([data]) => data.toString()),
      close.then(() => { throw new Error('Startup failed ' + log); }),
    ]);
    assert.match(line, /^Listening on 127\.0\.0\.1:\d+/);
    const origin = 'http://' + line.trim().split(' ').at(-1);
    const info = deferDiscovery ? undefined : await discover(origin);
    const api = (path, body, token) => call(origin, '/v1/' + path, body, token);
    const admin = (account, op, args = {}) => api('admin', {op, ...args}, account.token);
    return {origin, info, stop, api, admin};
  };
  return {path, serve};
}

export async function initialize(t, configure) {
  const {path, serve} = sandbox(t);
  const dir = path('state');
  cli(dir, ['init']);
  cli(dir, ['init'], false);
  if (configure) await configure(dir);
  cli(dir, ['check']);
  assert.equal(statSync(dir).mode & 0o077, 0);
  const instance = await serve(dir);
  const {api, info} = instance;
  const setup = {login: 'admin', password: secret(), code: readFileSync(join(dir, 'setup.key'), 'utf8').trim()};
  assert.equal(info.setup, true);
  await reject(api('setup', {...setup, code: secret()}), 401);
  const account = await api('setup', setup);
  assert.equal(account.admin, true);
  assert.equal(existsSync(join(dir, 'setup.key')), false);
  await reject(api('setup', setup), 401);
  assert.equal((await api('info')).setup, false);
  return {dir, path, serve, setup, account, ...instance};
}

export async function reject(promise, status) {
  await assert.rejects(promise, (error) => error.status === status);
}

export function tlsFixture(root) {
  const openssl = (...args) => execFileSync('openssl', args, {cwd: root, stdio: 'pipe'});
  openssl('req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', 'ca.key', '-out', 'ca.pem',
    '-days', '1', '-subj', '/CN=Zephpane Synthetic Test', '-addext', 'basicConstraints=critical,CA:TRUE');
  openssl('req', '-new', '-newkey', 'rsa:2048', '-nodes', '-keyout', 'leaf.key', '-out', 'leaf.csr',
    '-subj', '/CN=127.0.0.1');
  writePrivate(join(root, 'test.ext'), 'subjectAltName=IP:127.0.0.1\nbasicConstraints=critical,CA:FALSE\nextendedKeyUsage=serverAuth\n');
  openssl('x509', '-req', '-days', '1', '-in', 'leaf.csr', '-out', 'leaf.pem', '-CA', 'ca.pem', '-CAkey',
    'ca.key', '-set_serial', '1', '-extfile', 'test.ext');
  return {key: readFileSync(join(root, 'leaf.key')), cert: readFileSync(join(root, 'leaf.pem'))};
}

export async function twoDevices(instance) {
  const {account, info} = instance;
  const host = new Device(info, 'Synthetic Windows');
  const viewer = new Device(info, 'Synthetic Mac');
  const first = await host.enroll(account);
  assert.equal(first.state, 'active');
  assert.equal((await viewer.enroll(account)).state, 'pending');
  const record = (await host.poll()).devices.find((d) => d.device === viewer.id);
  assert.equal(record.state, 'pending');
  assert.equal(record.public_key, viewer.key);
  await reject(viewer.command({op: 'poll'}), 401);
  await host.command({op: 'approve', device: viewer.id});
  assert.equal((await viewer.enroll(account)).state, 'active');
  return {host, viewer};
}
