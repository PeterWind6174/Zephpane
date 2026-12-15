// SPDX-License-Identifier: Apache-2.0
// Node 24, no npm packages. Keys live in memory for the lifetime of this example.
import {
  createHash, createPublicKey, generateKeyPairSync, sign, verify, randomBytes,
  diffieHellman, hkdfSync, createCipheriv, createDecipheriv,
} from 'node:crypto';

export const b64 = (bytes) => Buffer.from(bytes).toString('base64url');
export const hash = (data) => b64(createHash('sha256').update(data).digest());
export const random = (n = 18) => b64(randomBytes(n));
export const now = () => Math.floor(Date.now() / 1000);
const requireTrue = (ok) => { if (!ok) throw new Error('Invalid protocol proof'); };
function raw(value, length) {
  const bytes = Buffer.from(value, 'base64url');
  requireTrue(bytes.toString('base64url') === value && (!length || bytes.length === length));
  return bytes;
}
function asKey(publicKey, crv = 'Ed25519') {
  raw(publicKey, 32);
  return createPublicKey({key: {kty: 'OKP', crv, x: publicKey}, format: 'jwk'});
}
const keyOf = (pair) => pair.publicKey.export({format: 'jwk'}).x;
const signed = (domain, bytes) => Buffer.concat([Buffer.from('ZP-' + domain + '-V1\0'), bytes]);

function unpack(proof, key, domain) {
  const bytes = raw(proof.payload);
  requireTrue(verify(null, signed(domain, bytes), asKey(key), raw(proof.signature, 64)));
  const value = JSON.parse(bytes.toString('utf8'));
  requireTrue(value.v === 1);
  return value;
}

export function verifyGrant(proof, pinnedKey, kind = 'device', time = now()) {
  const grant = unpack(proof, pinnedKey, 'SERVER');
  requireTrue(grant.kind === kind && grant.instance === hash(raw(pinnedKey, 32)));
  requireTrue(Number.isSafeInteger(grant.expires) && Number.isSafeInteger(grant.issued));
  requireTrue(grant.issued <= time + 5 && grant.expires > time &&
    grant.expires > grant.issued && grant.expires - grant.issued <= 300);
  if (kind === 'device') {
    raw(grant.public_key, 32);
    raw(grant.device, 18);
    raw(grant.grant, 18);
    raw(grant.user, 18);
  }
  return grant;
}

export async function call(origin, path, body, token) {
  const u = new URL(origin);
  requireTrue(u.origin === origin && (u.protocol === 'https:' ||
    (u.protocol === 'http:' && ['127.0.0.1', '[::1]'].includes(u.hostname))));
  const response = await fetch(origin + path, {
    method: body ? 'POST' : 'GET', redirect: 'error', signal: AbortSignal.timeout(12_000),
    headers: {'Content-Type': 'application/json', ...(token && {Authorization: 'Bearer ' + token})},
    body: body && JSON.stringify(body),
  });
  if (!response.ok) {
    const error = new Error((await response.json().catch(() => ({}))).error || 'request failed');
    error.status = response.status;
    throw error;
  }
  return response.json();
}

export async function discover(origin, pinnedKey) {
  const info = await call(origin, '/v1/info');
  requireTrue(info.v === 1 && info.origin === origin && info.instance === hash(raw(info.public_key, 32)));
  requireTrue(!pinnedKey || pinnedKey === info.public_key);
  requireTrue(Math.abs(info.server_time - now()) <= 5);
  return info;
}

function checkScopeSubset(allowed, requested) {
  requireTrue(requested.length > 0 && requested.every((s) => allowed.includes(s)));
}

export class Device {
  constructor(info, name, pair = generateKeyPairSync('ed25519')) {
    this.info = info;
    this.name = name;
    this.pair = pair;
    this.key = keyOf(pair);
    this.started = Date.now();
    this.monotonic = performance.now();
    this.received = new Map();
  }
  clock() {
    requireTrue(Math.abs((Date.now() - this.started) - (performance.now() - this.monotonic)) < 5000);
    return now();
  }
  sign(command, overrides = {}) {
    const header = {v: 1, instance: this.info.instance, boot: this.info.boot, at: this.clock(), nonce: random()};
    if (command.op !== 'enroll' && command.op !== 'resume')
      Object.assign(header, {device: this.id, grant: this.grant});
    const payload = Buffer.from(JSON.stringify({...header, command, ...overrides}));
    return {payload: b64(payload), signature: b64(sign(null, signed('DEVICE', payload), this.pair.privateKey))};
  }
  setGrant(reply) {
    const grant = verifyGrant(reply.authorization, this.info.public_key, 'device', this.clock());
    requireTrue(grant.public_key === this.key && reply.device === grant.device &&
      grant.grant === reply.grant && grant.expires === reply.expires);
    this.id = grant.device;
    this.grant = grant.grant;
    this.authorization = reply.authorization;
  }
  async enroll(account) {
    const command = {op: 'enroll', account: hash(account.token), public_key: this.key, name: this.name};
    const reply = await call(this.info.origin, '/v1/enroll', this.sign(command), account.token);
    this.id = reply.device;
    if (reply.state === 'active') {
      this.setGrant(reply);
      requireTrue(verifyGrant(this.authorization, this.info.public_key).user === account.user);
    }
    return reply;
  }
  async command(command) {
    const reply = await call(this.info.origin, '/v1/device', this.sign(command));
    if (command.op === 'renew') this.setGrant(reply);
    if (['end', 'logoff'].includes(command.op)) this.exchange = undefined;
    return reply;
  }
  async connect(host, scopes, fingerprint, code) {
    const pair = generateKeyPairSync('x25519');
    const command = {op: 'connect', host, scopes, fingerprint, code, key_exchange: keyOf(pair)};
    const reply = await this.command(command);
    this.exchange = {pair, session: reply.session, fingerprint};
    return reply;
  }
  async accept(session, scopes, fingerprint) {
    const pair = generateKeyPairSync('x25519');
    const reply = await this.command({op: 'accept', session, scopes, fingerprint, key_exchange: keyOf(pair)});
    this.exchange = {pair, session, fingerprint};
    this.validate(reply.session);
    return reply;
  }
  async poll() {
    const state = await this.command({op: 'poll'});
    if (state.session) this.validate(state.session);
    else this.exchange = undefined;
    return state;
  }
  peerMessage(proof, peer) {
    const msg = unpack(proof, peer.public_key, 'DEVICE');
    requireTrue(msg.device === peer.device && msg.instance === this.info.instance && msg.boot === this.info.boot);
    return msg.command;
  }
  validate(session) {
    const own = verifyGrant(this.authorization, this.info.public_key, 'device', this.clock());
    const other = verifyGrant(session.peer, this.info.public_key, 'device', this.clock());
    const isHost = this.id === session.host;
    const [host, viewer] = isHost ? [own, other] : [other, own];
    requireTrue(host.device === session.host && viewer.device === session.viewer && host.device !== viewer.device);
    requireTrue(session.temporary || host.user === viewer.user);
    const request = this.peerMessage(session.request, viewer);
    requireTrue(request.op === 'connect' && request.host === host.device && Boolean(request.code) === session.temporary);
    requireTrue(!session.temporary || !session.scopes.some((s) => s.startsWith('agent.')));
    checkScopeSubset(request.scopes, session.scopes);
    if (!session.answer) {
      requireTrue(!session.authorization && !session.signals.length);
      return;
    }
    const answer = this.peerMessage(session.answer, host);
    const ticket = verifyGrant(session.authorization, this.info.public_key, 'session', this.clock());
    requireTrue(answer.op === 'accept' && answer.session === session.id && ticket.session === session.id);
    requireTrue(ticket.request_hash === hash(session.request.payload) && ticket.answer_hash === hash(session.answer.payload));
    requireTrue(ticket.host === host.device && ticket.viewer === viewer.device &&
      ticket.host_grant === host.grant && ticket.viewer_grant === viewer.grant);
    requireTrue(ticket.temporary === session.temporary && ticket.expires <= Math.min(host.expires, viewer.expires));
    requireTrue(ticket.host_fingerprint === answer.fingerprint && ticket.viewer_fingerprint === request.fingerprint);
    checkScopeSubset(answer.scopes, ticket.scopes);
    checkScopeSubset(ticket.scopes, session.scopes);
    checkScopeSubset(session.scopes, ticket.scopes);
    const exchange = this.exchange;
    const local = isHost ? answer : request;
    requireTrue(exchange?.session === session.id && local.key_exchange === keyOf(exchange.pair));
    requireTrue(local.fingerprint === exchange.fingerprint);
    const peerKey = (isHost ? request : answer).key_exchange;
    const shared = diffieHellman({privateKey: exchange.pair.privateKey, publicKey: asKey(peerKey, 'X25519')});
    const key = (sender) => hkdfSync('sha256', shared, raw(session.id, 18),
      Buffer.from('ZP-SIGNAL-V1\0' + this.info.instance + '\0' + sender), 32);
    return {peer: other, sendKey: key(this.id), receiveKey: key(other.device), ticket};
  }
  async signal(session, kind, sequence, plaintext) {
    const {sendKey} = this.validate(session);
    const nonce = randomBytes(12);
    const cipher = createCipheriv('aes-256-gcm', sendKey, nonce);
    cipher.setAAD(Buffer.from(JSON.stringify([session.id, kind, sequence])));
    const data = b64(Buffer.concat([nonce, cipher.update(plaintext), cipher.final(), cipher.getAuthTag()]));
    return this.command({op: 'signal', session: session.id, kind, sequence, data});
  }
  receive(session) {
    const {peer, receiveKey} = this.validate(session);
    let seen = this.received.get(session.id) || 0;
    const messages = [];
    for (const proof of session.signals) {
      const cmd = this.peerMessage(proof, peer);
      requireTrue(cmd.op === 'signal' && cmd.session === session.id);
      if (cmd.sequence <= seen) continue;
      requireTrue(cmd.sequence === seen + 1);
      const data = raw(cmd.data);
      const decipher = createDecipheriv('aes-256-gcm', receiveKey, data.subarray(0, 12));
      decipher.setAAD(Buffer.from(JSON.stringify([session.id, cmd.kind, cmd.sequence])));
      decipher.setAuthTag(data.subarray(-16));
      const clear = Buffer.concat([decipher.update(data.subarray(12, -16)), decipher.final()]);
      messages.push({sequence: cmd.sequence, kind: cmd.kind, data: clear});
      seen = cmd.sequence;
    }
    this.received.set(session.id, seen);
    return messages;
  }
}
