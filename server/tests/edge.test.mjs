import test from 'node:test';
import assert from 'node:assert/strict';
import https from 'node:https';
import http from 'node:http';
import {readFileSync, chmodSync, existsSync} from 'node:fs';
import {join} from 'node:path';
import {once} from 'node:events';
import {DatabaseSync} from 'node:sqlite';
import {randomBytes, createHash} from 'node:crypto';
import {now, Device, hash} from '../examples/client.mjs';
import {cli, initialize, reject, sandbox, secret, tlsFixture, twoDevices, writePrivate} from './support.mjs';

test('same-host HTTPS and WSS proxy, strict Host and Origin, private trust anchor, no insecure fallback', async (t) => {
  const {serve, path} = sandbox(t);
  const tls = tlsFixture(path('.'));
  let upstream;
  const proxy = https.createServer(tls, (request, response) => {
    const forward = http.request({
      hostname: '127.0.0.1', port: upstream, method: request.method,
      path: request.url, headers: request.headers,
    }, (incoming) => {
      response.writeHead(incoming.statusCode, incoming.headers);
      incoming.pipe(response);
    });
    forward.on('error', () => { response.writeHead(502); response.end(); });
    request.pipe(forward);
  });
  proxy.on('upgrade', (request, client, head) => {
    const forward = http.request({host: '127.0.0.1', port: upstream, path: request.url, headers: request.headers});
    forward.on('error', () => client.destroy());
    forward.on('upgrade', (response, server, pending) => {
      client.write('HTTP/1.1 101 Switching Protocols\r\n');
      for (const [key, value] of Object.entries(response.headers)) client.write(key + ': ' + value + '\r\n');
      client.write('\r\n');
      if (pending.length) client.write(pending);
      if (head.length) server.write(head);
      server.pipe(client).pipe(server);
      server.on('error', () => client.destroy());
      client.on('error', () => server.destroy());
      client.on('close', () => server.destroy());
      server.on('close', () => client.destroy());
    });
    forward.end();
  });
  proxy.listen(0, '127.0.0.1');
  await once(proxy, 'listening');
  t.after(() => { proxy.closeAllConnections(); proxy.close(); });
  const {port} = proxy.address();
  const origin = 'https://127.0.0.1:' + port;
  const dir = path('proxied');
  cli(dir, ['init']);
  writePrivate(join(dir, 'config.json'), JSON.stringify({origin}));
  const server = await serve(dir, {deferDiscovery: true});
  upstream = Number(new URL(server.origin).port);
  const ca = readFileSync(path('ca.pem'));
  const get = (headers, trust) => new Promise((resolve, reject) => {
    const request = https.get({host: '127.0.0.1', port, path: '/v1/info', headers, ca: trust, agent: false},
      async (response) => {
        let data = '';
        for await (const chunk of response) data += chunk;
        resolve({status: response.statusCode, data: JSON.parse(data)});
      });
    request.on('error', reject);
  });
  await assert.rejects(get({}));
  const answer = await get({Origin: origin}, ca);
  assert.equal(answer.status, 200);
  assert.equal(answer.data.origin, origin);
  assert.equal((await get({Origin: 'https://not-the-origin.invalid'}, ca)).status, 403);
  await assert.rejects(get({Host: 'mismatched.invalid'}, ca), {code: 'ERR_TLS_CERT_ALTNAME_INVALID'});
  assert.equal((await get({Host: '127.0.0.1:1', 'X-Forwarded-Host': '127.0.0.1:' + port}, ca)).status, 403);
  assert.equal((await fetch(server.origin + '/healthz')).status, 403);
  const post = (endpoint, obj, token) => new Promise((resolve, reject) => {
    const req = https.request({host: '127.0.0.1', port, path: '/v1/' + endpoint,
      method: 'POST', ca, agent: false, headers: {'Content-Type': 'application/json',
        ...(token && {Authorization: 'Bearer ' + token})}}, async (res) => {
      let text = '';
      for await (const part of res) text += part;
      if (res.statusCode !== 200) return reject(new Error(endpoint + ' status ' + res.statusCode));
      resolve(JSON.parse(text));
    });
    req.on('error', reject);
    req.end(JSON.stringify(obj));
  });
  const {token} = await post('setup', {login: 'synthetic', password: secret(),
    code: readFileSync(join(dir, 'setup.key'), 'utf8').trim()});
  const device = new Device(answer.data, 'Synthetic TLS');
  const enrollment = device.sign({op: 'enroll', account: hash(token), public_key: device.key, name: device.name});
  device.setGrant(await post('enroll', enrollment, token));
  const key = randomBytes(16).toString('base64');
  const req = https.request({host: '127.0.0.1', port, path: '/v1/ws', ca, agent: false,
    headers: {Connection: 'Upgrade', Upgrade: 'websocket', Origin: origin,
      'Sec-WebSocket-Key': key, 'Sec-WebSocket-Version': '13'}});
  const switched = once(req, 'upgrade', {signal: AbortSignal.timeout(4000)});
  req.end();
  const [response, socket] = await switched;
  try {
    const accept = createHash('sha1').update(key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest('base64');
    assert.equal(response.headers['sec-websocket-accept'], accept);
    assert.equal(socket.authorized, true);
    const bytes = Buffer.from(JSON.stringify(device.sign({op: 'poll'})));
    const mask = randomBytes(4);
    const header = Buffer.alloc(4);
    header[0] = 0x81;
    header[1] = 0xfe;
    header.writeUInt16BE(bytes.length, 2);
    socket.setTimeout(4000, () => socket.destroy());
    socket.write(Buffer.concat([header, mask, bytes.map((byte, i) => byte ^ mask[i % 4])]));
    let frame = Buffer.alloc(0);
    for await (const chunk of socket) {
      frame = Buffer.concat([frame, chunk]);
      if (frame.length < 4) continue;
      assert.equal(frame[0], 0x81);
      const len = frame[1] < 126 ? frame[1] + 2 : frame.readUInt16BE(2) + 4;
      if (frame.length >= len) break;
    }
    const reply = JSON.parse(frame.subarray(frame[1] < 126 ? 2 : 4).toString('utf8'));
    assert.equal(reply.devices[0].device, device.id);
    assert.equal(reply.session, null);
  } finally { socket.destroy(); }
});

test('50 racing two-way admissions, queue backpressure and delayed invalid actions', async (t) => {
  const instance = await initialize(t);
  const {account, admin} = instance;
  const {host, viewer} = await twoDevices(instance);
  for (let i = 0; i < 50; i++) {
    const settled = await Promise.allSettled([
      viewer.connect(host.id, ['file.send'], secret()),
      host.connect(viewer.id, ['desktop'], secret()),
    ]);
    const succeeded = settled.filter((result) => result.status === 'fulfilled');
    assert.equal(succeeded.length, 1);
    assert.equal(settled.find((r) => r.status === 'rejected').reason.status, 409);
    const id = succeeded[0].value.session;
    const first = (await viewer.poll()).session;
    assert.equal(first.id, id);
    const actor = first.host === host.id ? host : viewer;
    await actor.accept(id, first.scopes, secret());
    assert.equal((await admin(account, 'overview')).sessions.length, 1);
    await actor.command({op: 'end', session: id});
    await reject(actor.command({op: 'end', session: id}), 404);
    assert.equal((await viewer.poll()).session, null);
  }
  const request = await viewer.connect(host.id, ['fusion'], secret());
  await host.accept(request.session, ['fusion'], secret());
  const session = (await viewer.poll()).session;
  for (let n = 1; n <= 16; n++) await viewer.signal(session, 'ice', n, 'synthetic-' + n);
  await reject(viewer.signal(session, 'ice', 17, 'wait'), 429);
  const queued = host.receive((await host.poll()).session);
  assert.equal(queued.length, 16);
  assert.equal(queued.at(-1).data.toString(), 'synthetic-16');
  await host.command({op: 'ack', session: session.id, sequence: 16});
  await reject(viewer.signal(session, 'ice', 17, Buffer.alloc(16357)), 400);
  await viewer.signal(session, 'ice', 17, Buffer.alloc(16356));
  assert.equal(host.receive((await host.poll()).session)[0].data.length, 16356);
  await host.command({op: 'end', session: session.id});
  await reject(viewer.signal(session, 'ice', 18, 'too-late'), 404);
});

test('wrong file permissions, unsafe configuration, corrupted backup and backward clock fail closed', (t) => {
  const {path} = sandbox(t);
  const dir = path('state');
  cli(dir, ['init']);
  const dbFile = join(dir, 'state.sqlite');
  chmodSync(dbFile, 0o644);
  cli(dir, ['check'], false);
  chmodSync(dbFile, 0o600);
  writePrivate(join(dir, 'config.json'), JSON.stringify({origin: 'http://untrusted.invalid'}));
  cli(dir, ['check'], false);
  writePrivate(join(dir, 'config.json'), JSON.stringify({nodes: [{id: 'bad', urls: ['turn:invalid@evil.invalid:80'], secret: 'short'}]}));
  cli(dir, ['check'], false);
  writePrivate(join(dir, 'config.json'), '{}');
  cli(dir, ['check']);
  const bad = path('bad.sqlite');
  writePrivate(bad, 'not a database');
  cli(path('replacement'), ['restore', bad], false);
  assert.equal(existsSync(path('replacement')), false);
  const db = new DatabaseSync(dbFile);
  db.prepare("INSERT INTO audit(at,action,object) VALUES(?,'synthetic','')").run(now() + 3600);
  db.close();
  cli(dir, ['check'], false);
});
