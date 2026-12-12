// Optional real-time run. Keeps a synthetic device pair online beyond the first grant's
// natural lifetime and through two renewal cycles. The default fast suite uses a synthetic clock.
import assert from 'node:assert/strict';
import test from 'node:test';
import {setTimeout as wait} from 'node:timers/promises';
import {Device, now, verifyGrant} from '../examples/client.mjs';
import {initialize, secret} from './support.mjs';

test('real clock crosses the first grant expiry and two distinct renewal cycles', {timeout: 420_000}, async (t) => {
  const {account, info, admin} = await initialize(t);
  const host = new Device(info, 'Synthetic host');
  const viewer = new Device(info, 'Synthetic viewer');
  const original = await host.enroll(account);
  await viewer.enroll(account);
  await host.command({op: 'approve', device: viewer.id});
  await viewer.enroll(account);
  const {session} = await viewer.connect(host.id, ['desktop'], secret());
  await host.accept(session, ['desktop'], secret());
  const exchanges = [120, 240];
  const start = now();
  let samples = 0, last = performance.now(), worst = 0;
  console.log('Start', new Date().toISOString(), 'grant lifetime', info.grant_seconds);
  while (now() < original.expires + 10) {
    if (exchanges.length && now() >= start + exchanges[0]) {
      exchanges.shift();
      for (const device of [host, viewer]) {
        const old = device.grant;
        await device.command({op: 'renew'});
        assert.notEqual(old, device.grant);
      }
      console.log('Renewed both at', now() - start, 'seconds');
    }
    for (const device of [host, viewer]) {
      const current = (await device.poll()).session;
      assert.equal(current.id, session);
      assert.deepEqual(current.scopes, ['desktop']);
    }
    samples++;
    const timestamp = performance.now();
    worst = Math.max(worst, timestamp - last);
    last = timestamp;
    await wait(info.poll_seconds * 1000);
  }
  assert.equal(exchanges.length, 0);
  assert.throws(() => verifyGrant(original.authorization, info.public_key));
  assert.equal((await host.poll()).session.id, session);
  const before = performance.now();
  await admin(account, 'revoke', {device: viewer.id});
  assert.equal((await host.poll()).session, null);
  console.log('End', new Date().toISOString(), 'seconds', now() - start, 'paired polls', samples,
    'longest sampling gap ms', worst.toFixed(2), 'revoke and next poll ms', (performance.now() - before).toFixed(2));
});
