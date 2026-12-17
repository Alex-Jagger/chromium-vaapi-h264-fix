// SPDX-License-Identifier: GPL-3.0-or-later
// Node.js 22+. One local WebRTC run per browser process, no npm dependencies.
import { spawn } from 'node:child_process';
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import { createServer } from 'node:http';
import { join } from 'node:path';
import { tmpdir } from 'node:os';
import { setTimeout as delay } from 'node:timers/promises';

// Serialized into a fresh tab. The only video sent is the moving canvas.
async function loopback() {
  const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
  const codecs = RTCRtpSender.getCapabilities('video').codecs.filter(c =>
    c.mimeType === 'video/H264' && c.sdpFmtpLine.includes('profile-level-id=42e01f')
    && c.sdpFmtpLine.includes('packetization-mode=1'));
  if (!codecs.length) throw new Error('H.264 constrained baseline unavailable');

  // A synthetic permission track lets getStats expose the encoder name.
  const fake = await Promise.race([
    navigator.mediaDevices.getUserMedia({ video: true }).catch(() => null),
    sleep(2500),
  ]);
  const results = [];
  for (const [width, height] of [[640, 360], [1280, 720], [1920, 1080]]) {
    const canvas = document.createElement('canvas');
    const video = document.createElement('video');
    document.body.replaceChildren(canvas, video);
    canvas.width = width;
    canvas.height = height;
    const ctx = canvas.getContext('2d');
    let n = 0;
    const tick = setInterval(() => {
      ctx.fillStyle = 'navy';
      ctx.fillRect(0, 0, width, height);
      ctx.fillStyle = 'white';
      ctx.fillRect((n++ * 10) % (width - 60), height / 2, 60, 60);
    }, 33);
    const [track] = canvas.captureStream(30).getVideoTracks();
    track.contentHint = 'detail';
    const tx = new RTCPeerConnection({ encodedInsertableStreams: true, iceServers: [] });
    const rx = new RTCPeerConnection({ iceServers: [] });
    try {
      rx.ontrack = e => {
        video.muted = video.autoplay = true;
        video.srcObject = new MediaStream([e.track]);
      };
      const tr = tx.addTransceiver(track, {
        direction: 'sendonly',
        sendEncodings: [{ maxBitrate: 1500000, scalabilityMode: 'L1T1' }],
      });
      tr.setCodecPreferences(codecs);
      const { readable, writable } = tr.sender.createEncodedStreams();
      let nals;
      readable.pipeThrough(new TransformStream({
        transform(frame, controller) {
          if (!nals && frame.type === 'key') {
            nals = [];
            const data = new Uint8Array(frame.data);
            // Both 3-byte and 4-byte Annex B start codes end in 00 00 01.
            for (let i = 3; i < data.length; i++) {
              if (!data[i-3] && !data[i-2] && data[i-1] === 1) nals.push(data[i] & 31);
            }
          }
          controller.enqueue(frame);
        },
      })).pipeTo(writable).catch(() => {}); // Closing the peers ends the pipe.

      // Wait for local candidates before passing SDP to the opposite peer.
      async function negotiate(sender, receiver) {
        await sender.setLocalDescription();
        while (sender.iceGatheringState !== 'complete') await sleep(50);
        await receiver.setRemoteDescription(sender.localDescription);
      }
      await negotiate(tx, rx);
      await negotiate(rx, tx);
      const params = tr.sender.getParameters();
      params.degradationPreference = 'maintain-resolution';
      await tr.sender.setParameters(params);
      await sleep(8000);
      const stat = async (pc, type) => [...(await pc.getStats()).values()]
        .find(x => x.type === type && x.kind === 'video') ?? {};
      const out = await stat(tx, 'outbound-rtp');
      const incoming = await stat(rx, 'inbound-rtp');
      results.push({
        target: width + 'x' + height,
        actual: out.frameWidth ? out.frameWidth + 'x' + out.frameHeight : 'unknown',
        encoder: out.encoderImplementation ?? 'unknown',
        keyframe: nals?.join(',') || 'unknown',
        received: incoming.framesReceived ?? 0,
        decoded: incoming.framesDecoded ?? 0,
        freezes: incoming.freezeCount ?? '-',
      });
    } finally {
      clearInterval(tick);
      track.stop();
      tx.close();
      rx.close();
    }
  }
  fake?.getTracks().forEach(t => t.stop());
  return results;
}

async function inspect(profile, url, progress) {
  let port;
  while (!port) {
    await delay(150);
    const file = await readFile(join(profile, 'DevToolsActivePort'), 'utf8').catch(() => '');
    port = Number(file.split('\n')[0]);
  }
  // Vivaldi's first-run tab can stall script evaluation. Open a fresh tab.
  progress('opening the diagnostic tab');
  await delay(4000);
  const endpoint = 'http://127.0.0.1:' + port;
  const target = url + '/fresh';
  const created = await (await fetch(endpoint + '/json/new?' + encodeURIComponent(target),
    { method: 'PUT', redirect: 'error' })).json();
  let page;
  while (!page) {
    await delay(250);
    const tabs = await (await fetch(endpoint + '/json/list', { redirect: 'error' })).json();
    page = tabs.find(t => t.type === 'page' && t.id === created.id && t.url === target);
  }
  progress('connecting to the diagnostic tab');
  const ws = new WebSocket(page.webSocketDebuggerUrl);
  let id = 0;
  try {
    await new Promise((resolve, reject) => {
      ws.onopen = resolve;
      ws.onerror = () => reject(new Error('Cannot connect to diagnostic tab'));
    });
    // Only one pending command at a time.
    function call(method, params = {}) {
      return new Promise((resolve, reject) => {
        ws.onclose = () => reject(new Error('Diagnostic tab closed'));
        ws.onmessage = e => {
          const m = JSON.parse(e.data);
          if (m.id !== id) return;
          if (m.error) reject(new Error(m.error.message));
          else if (m.result.exceptionDetails)
            reject(new Error(m.result.exceptionDetails.exception?.description ?? 'Page error'));
          else resolve(m.result.result?.value);
        };
        ws.send(JSON.stringify({ id: ++id, method, params }));
      });
    }
    progress('waiting for the diagnostic page to load');
    await call('Page.bringToFront');
    while (!await call('Runtime.evaluate', {
      expression: 'location.origin === ' + JSON.stringify(url) + ' && document.readyState === "complete"',
    })) await delay(150);
    progress('running the WebRTC loopback');
    return await call('Runtime.evaluate', {
      expression: '(' + loopback.toString() + ')()', awaitPromise: true, returnByValue: true,
    });
  } finally {
    ws.close();
  }
}

async function main(browser, ...flags) {
  if (!browser || flags.some(f => !f.startsWith('--') || f === '--' ||
      /^--(user-data-dir|remote-debugging|use-fake|profile-directory|app|load-extension)/.test(f)))
    throw new Error('Usage: node tests/webrtc.mjs BROWSER [--browser-flags...]');
  const dir = await mkdtemp(join(tmpdir(), 'vaapi-h264-test-'));
  const server = createServer((req, res) => {
    res.setHeader('Content-Type', 'text/html');
    res.end('<!doctype html><title>Local H.264 loopback</title><body>');
  });
  let child, timeout;
  try {
    await new Promise((resolve, reject) => {
      server.on('error', reject);
      server.listen(0, '127.0.0.1', resolve);
    });
    const profile = join(dir, 'profile');
    const url = 'http://127.0.0.1:' + server.address().port;
    let stage = 'waiting for the browser DevTools port';
    child = spawn(browser, [
      ...flags, '--user-data-dir=' + profile, '--remote-debugging-address=127.0.0.1',
      '--remote-debugging-port=0', '--no-first-run', '--no-default-browser-check',
      '--disable-background-networking', '--disable-extensions',
      '--use-fake-ui-for-media-stream', '--use-fake-device-for-media-stream', url,
    ], {
      stdio: 'ignore',
      env: { ...process.env, XDG_CONFIG_HOME: join(dir, 'config'),
        XDG_DATA_HOME: join(dir, 'data'), XDG_CACHE_HOME: join(dir, 'cache') },
    });
    const results = await Promise.race([
      inspect(profile, url, step => { stage = step; }),
      new Promise((_, reject) => {
        timeout = setTimeout(() => reject(new Error('Test timed out while ' + stage)), 75000);
        child.on('error', reject);
        child.once('exit', () => reject(new Error('Browser exited before test completion')));
        for (const signal of ['SIGINT', 'SIGTERM'])
          process.once(signal, () => reject(new Error('Interrupted')));
      }),
    ]);
    console.table(results);
    if (results.some(r => r.keyframe === '5,7,8' || (r.received && !r.decoded))) return 1;
    return results.every(r => r.decoded && r.keyframe === '7,8,5'
      && /vaapi/i.test(r.encoder) && r.actual === r.target) ? 0 : 2;
  } finally {
    clearTimeout(timeout);
    server.close();
    server.closeAllConnections();
    if (child?.pid && child.exitCode === null && child.signalCode === null) {
      child.kill('SIGTERM');
      await Promise.race([new Promise(resolve => child.once('exit', resolve)), delay(2000)]);
      if (child.exitCode === null && child.signalCode === null) child.kill('SIGKILL');
    }
    await rm(dir, { recursive: true, force: true, maxRetries: 3 });
  }
}

try {
  process.exitCode = await main(...process.argv.slice(2));
} catch (error) {
  console.error(error.message);
  process.exit(2); // A failed startup can leave a pending DevTools connection.
}
