import test from 'node:test';
import assert from 'node:assert/strict';
import {generateKeyPairSync, sign} from 'node:crypto';
import {readFileSync} from 'node:fs';
import {createServer} from 'node:https';
import {once} from 'node:events';
import {join} from 'node:path';
import {b64, Device, hash, now, random} from '../examples/client.mjs';
import {cli, initialize, reject, tlsFixture, sandbox, secret, writePrivate} from './support.mjs';

test('private TLS OIDC authorization-code flow validates S256, state, issuer, audience, signature, expiry and nonce', async (t) => {
  const fixture = sandbox(t);
  const tls = tlsFixture(fixture.path('.'));
  const rsa = generateKeyPairSync('rsa', {modulusLength: 2048});
  const jwk = {...rsa.publicKey.export({format: 'jwk'}), alg: 'RS256', use: 'sig', kid: 'synthetic'};
  const client = 'zephpane-test';
  const callback = 'http://127.0.0.1:45678/oidc/callback';
  const codes = new Map();
  const subject = random();
  let issuer, successfulExchange = 0;
  const authority = createServer(tls, async (req, res) => {
    res.setHeader('Content-Type', 'application/json');
    const send = (body) => res.end(JSON.stringify(body));
    if (req.url === '/.well-known/openid-configuration') return send({
      issuer, authorization_endpoint: issuer + '/authorize', token_endpoint: issuer + '/token',
      jwks_uri: issuer + '/jwks', response_types_supported: ['code'],
      subject_types_supported: ['public'], id_token_signing_alg_values_supported: ['RS256'],
    });
    if (req.url === '/jwks') return send({keys: [jwk]});
    if (req.url !== '/token' || req.method !== 'POST') { res.writeHead(404); return res.end(); }
    let body = '';
    for await (const chunk of req) body += chunk;
    const params = new URLSearchParams(body);
    const saved = codes.get(params.get('code'));
    codes.delete(params.get('code'));
    if (!saved || params.get('grant_type') !== 'authorization_code' || params.get('client_id') !== client ||
        params.get('redirect_uri') !== callback || hash(params.get('code_verifier') || '') !== saved.challenge) {
      res.statusCode = 400;
      return send({error: 'invalid_grant'});
    }
    successfulExchange++;
    const header = b64(JSON.stringify({alg: 'RS256', typ: 'JWT', kid: 'synthetic'}));
    const payload = b64(JSON.stringify({
      iss: issuer, sub: subject, nonce: saved.nonce, aud: client, iat: now(), exp: now() + 300, ...saved.claims,
    }));
    const unsigned = header + '.' + payload;
    const signature = saved.badSignature ? random(256) : b64(sign('sha256', Buffer.from(unsigned), rsa.privateKey));
    return send({access_token: secret(), token_type: 'Bearer', id_token: unsigned + '.' + signature});
  });
  authority.listen(0, '127.0.0.1');
  await once(authority, 'listening');
  t.after(() => { authority.closeAllConnections(); authority.close(); });
  issuer = 'https://127.0.0.1:' + authority.address().port;
  const config = {oidc: {issuer, client_id: client, private_ca: true}};
  const {api, account, admin, info, dir} = await initialize(t, (dir) => {
    writePrivate(join(dir, 'config.json'), JSON.stringify(config));
    writePrivate(join(dir, 'oidc-root.pem'), readFileSync(fixture.path('ca.pem')));
  });
  assert.equal(info.oidc, true);
  await reject(api('oidc/start', {redirect_uri: 'https://untrusted.invalid/oidc/callback'}), 400);
  const open = async (claims = {}, badSignature = false) => {
    const redirect = await api('oidc/start', {redirect_uri: callback});
    const url = new URL(redirect.url);
    assert.equal(url.origin, issuer);
    assert.equal(url.searchParams.get('scope'), 'openid');
    assert.equal(url.searchParams.get('code_challenge_method'), 'S256');
    assert.equal(url.searchParams.get('state'), redirect.state);
    assert.equal(url.searchParams.get('redirect_uri'), callback);
    const code = random();
    codes.set(code, {nonce: url.searchParams.get('nonce'), challenge: url.searchParams.get('code_challenge'), claims, badSignature});
    return {state: redirect.state, verifier: redirect.verifier, code};
  };
  const mismatched = await open();
  await reject(api('oidc/finish', {...mismatched, verifier: secret()}), 401);
  await reject(api('oidc/finish', mismatched), 401);
  assert.equal(successfulExchange, 0);
  await reject(api('oidc/finish', await open()), 401); // A new subject still needs an invitation.
  const invitation = await admin(account, 'invite');
  const first = {...await open(), invite: invitation.code};
  const logged = await api('oidc/finish', first);
  assert.equal(logged.admin, false);
  assert.equal((await new Device(info, 'Synthetic SSO').enroll(logged)).state, 'active');
  await reject(api('oidc/finish', first), 401);
  assert.equal((await api('oidc/finish', await open())).user, logged.user);
  for (const claims of [{iss: 'https://other.invalid'}, {aud: 'wrong'}, {nonce: secret()}, {exp: now() - 1},
    {azp: 'another'}, {iat: now() + 120}]) {
    await reject(api('oidc/finish', await open(claims)), 401);
  }
  await reject(api('oidc/finish', await open({}, true)), 401);
  assert.equal(readFileSync(join(dir, 'state.sqlite')).includes(subject), false);

  const noCA = fixture.path('untrusted');
  cli(noCA, ['init']);
  writePrivate(join(noCA, 'config.json'), JSON.stringify({oidc: {...config.oidc, private_ca: false}}));
  const untrusted = await fixture.serve(noCA);
  await reject(untrusted.api('oidc/start', {redirect_uri: callback}), 503);
});
