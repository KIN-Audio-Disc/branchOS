/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN Connect Mirror — browser UI shell.
 * 30 Hz canvas present with round mask, virtual ring/button uplink and
 * throughput/MTU/diagnostics. No live device is claimed without a real
 * Web Bluetooth connection; live acceptance stays blocked on
 * branchos.kdp-ble-pipe (owner board).
 */

import { BTN_STATE, UPLINK_OP } from './wire.js';
import { KdpMirrorClient } from './client.js';
import { canvasToImageData } from './renderer.js';
import { MirrorBle } from './ble.js';

const $ = (id) => document.getElementById(id);
const canvas = $('screen');
const ctx = canvas.getContext('2d');
const client = new KdpMirrorClient();
const imageData = ctx.createImageData(240, 240);

let ringPosition = 0;
let dragging = false;
let lastAngle = null;
let lastPresent = 0;
const windowStarts = []; /* { t, bytes } for a 1 s throughput window */

const ble = new MirrorBle({
  onChunk: (bytes) => {
    const event = client.feedChunk(bytes);
    windowStarts.push({ t: performance.now(), bytes: bytes.length });
    if (client.pollResync()) {
      sendUplink(client.encodeResyncRequest(), { withResponse: true, label: 'resync' });
    }
    if (event !== 'NONE') $('event').textContent = event;
  },
  onStatus: (text) => { $('status').textContent = text; },
});

async function sendUplink(bytes, { withResponse = true, label = 'uplink' } = {}) {
  if (!bytes || !ble.connected) return;
  try {
    await ble.writeUplink(bytes, { withResponse });
  } catch (err) {
    $('status').textContent = `${label} write failed: ${err}`;
  }
}

function setRingPosition(next) {
  ringPosition = next | 0;
  client.setEncoder(0, ringPosition);
  $('needle').style.transform = `rotate(${(ringPosition * 360) / client.input_resolution}deg)`;
  $('ring').setAttribute('aria-valuenow', String(ringPosition));
  sendUplink(client.encodeEncState(), { withResponse: false, label: 'ENC_STATE' });
}

function ringAngle(event) {
  const rect = $('ring').getBoundingClientRect();
  const cx = rect.left + rect.width / 2;
  const cy = rect.top + rect.height / 2;
  return (Math.atan2(event.clientY - cy, event.clientX - cx) * 180) / Math.PI;
}

$('ring').addEventListener('pointerdown', (e) => {
  dragging = true;
  lastAngle = ringAngle(e);
  $('ring').setPointerCapture(e.pointerId);
});
$('ring').addEventListener('pointermove', (e) => {
  if (!dragging) return;
  const angle = ringAngle(e);
  let delta = angle - lastAngle;
  if (delta > 180) delta -= 360;
  if (delta < -180) delta += 360;
  lastAngle = angle;
  const detents = Math.round((delta / 360) * client.input_resolution);
  if (detents !== 0) setRingPosition(ringPosition + detents);
});
$('ring').addEventListener('pointerup', () => { dragging = false; lastAngle = null; });
$('ring').addEventListener('wheel', (e) => {
  e.preventDefault();
  setRingPosition(ringPosition + (e.deltaY < 0 ? 1 : -1));
}, { passive: false });
$('ring').addEventListener('keydown', (e) => {
  if (e.key === 'ArrowRight' || e.key === 'ArrowUp') { e.preventDefault(); setRingPosition(ringPosition + 1); }
  if (e.key === 'ArrowLeft' || e.key === 'ArrowDown') { e.preventDefault(); setRingPosition(ringPosition - 1); }
});

function buttonEvent(state) {
  client.pushButton(0, state);
  sendUplink(client.encodeBtnEvent(), { withResponse: true, label: 'BTN_EVENT' });
}
$('click-btn').addEventListener('pointerdown', () => buttonEvent(BTN_STATE.DOWN));
$('click-btn').addEventListener('pointerup', () => buttonEvent(BTN_STATE.CLICK));
document.addEventListener('keydown', (e) => {
  if (e.code === 'Space' && document.activeElement === document.body) {
    e.preventDefault();
    buttonEvent(BTN_STATE.CLICK);
  }
});

$('connect').addEventListener('click', async () => {
  try {
    const name = await ble.connect();
    $('status').textContent = `Connected to ${name}`;
    $('led').classList.add('on');
    $('connect').disabled = true;
    $('disconnect').disabled = false;
    $('resync').disabled = false;
  } catch (err) {
    $('status').textContent = `Connect failed: ${err}`;
  }
});
$('disconnect').addEventListener('click', async () => {
  await ble.disconnect();
  $('led').classList.remove('on');
  $('connect').disabled = false;
  $('disconnect').disabled = true;
  $('resync').disabled = true;
});
$('resync').addEventListener('click', () => {
  sendUplink(client.encodeResyncRequest(), { withResponse: true, label: 'RESYNC_REQUEST' });
});

function updateDiagnostics(now) {
  while (windowStarts.length > 0 && now - windowStarts[0].t > 1000) windowStarts.shift();
  const bytes = windowStarts.reduce((sum, s) => sum + s.bytes, 0);
  $('mtu').textContent = ble.inferredMtu === null ? '— (inferred from chunks)' : `${ble.inferredMtu} B (inferred)`;
  $('downlink').textContent = `${(bytes / 1024).toFixed(1)} kB/s · ${windowStarts.length} chunk/s`;
  $('chunks').textContent = `${ble.chunks} / ${ble.bytes}`;
  $('frames').textContent = `${client.stats.frames_presented + client.stats.checkpoints_rendered} / ${client.stats.checkpoints_rendered}`;
  $('errors').textContent = `${client.stats.frames_crc_mismatch} / ${client.stats.gaps_detected} / ${client.stats.frames_incomplete}`;
  $('resyncs').textContent = String(client.stats.resync_requests);
  $('uplink').textContent = `${client.stats.uplink_enc_sent} / ${client.stats.uplink_btn_sent} / ${client.stats.uplink_btn_acked}`;
  $('desc').textContent = `${client.input_encoders} enc, ${client.input_buttons} btn, ${client.input_resolution} detents/rev`;
  $('echo').textContent = `enc ${client.echo_enc} pos ${client.echo_position} mask 0x${client.echo_pressed.toString(16).padStart(2, '0')} seq ${client.echo_last_seq}`;
}

function tick(now) {
  if (now - lastPresent >= 1000 / 30) {
    lastPresent = now;
    const pixels = client.renderer.presented;
    imageData.data.set(canvasToImageData(pixels));
    ctx.putImageData(imageData, 0, 0);
    updateDiagnostics(now);
  }
  requestAnimationFrame(tick);
}
requestAnimationFrame(tick);

if ('serviceWorker' in navigator) {
  navigator.serviceWorker.register('./sw.js').catch(() => {});
}

/* Expose for local software inspection (no hardware implied). */
window.kinMirror = { client, ble, UPLINK_OP };
