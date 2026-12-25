/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN Connect Mirror — Chromium Web Bluetooth transport.
 *
 * Connects the advertised name "KIN Media", subscribes KDP chunk ...1003
 * (notify) and writes virtual input uplink ...1004. Web Bluetooth does not
 * expose the negotiated ATT MTU, so diagnostics report an MTU INFERRED from
 * observed notification lengths (chunk.length = MTU - 3, src/kdp_transport.c).
 *
 * Requires Chromium over a secure context (https or localhost); live device
 * acceptance is blocked on branchos.kdp-ble-pipe (owner board).
 */

import { ATT_NOTIFY_OVERHEAD, DEVICE_NAME, KDP_CHUNK_UUID, KDP_SERVICE_UUID, UPLINK_UUID } from './wire.js';

export class MirrorBle {
  constructor({ onChunk, onStatus }) {
    this.onChunk = onChunk;
    this.onStatus = onStatus || (() => {});
    this.device = null;
    this.server = null;
    this.chunkChar = null;
    this.uplinkChar = null;
    this.inferredMtu = null;
    this.chunks = 0;
    this.bytes = 0;
    this.connected = false;
    this.listener = (event) => {
      const value = event.target.value;
      if (!value) return;
      const bytes = new Uint8Array(value.buffer, value.byteOffset, value.byteLength);
      this.chunks++;
      this.bytes += bytes.length;
      if (this.inferredMtu === null || bytes.length + ATT_NOTIFY_OVERHEAD > this.inferredMtu) {
        this.inferredMtu = bytes.length + ATT_NOTIFY_OVERHEAD;
      }
      this.onChunk(bytes);
    };
  }

  static supported() {
    return typeof navigator !== 'undefined' && !!navigator.bluetooth;
  }

  async connect() {
    if (!MirrorBle.supported()) {
      throw new Error('Web Bluetooth unavailable: use Chromium over https or localhost');
    }
    this.onStatus('requesting device');
    const device = await navigator.bluetooth.requestDevice({
      filters: [{ name: DEVICE_NAME }],
      optionalServices: [KDP_SERVICE_UUID],
    });
    device.addEventListener('gattserverdisconnected', () => {
      this.connected = false;
      this.onStatus('device disconnected');
    });
    this.onStatus('connecting GATT');
    const server = await device.gatt.connect();
    const service = await server.getPrimaryService(KDP_SERVICE_UUID);
    const chunkChar = await service.getCharacteristic(KDP_CHUNK_UUID);
    const uplinkChar = await service.getCharacteristic(UPLINK_UUID);
    await chunkChar.startNotifications();
    chunkChar.addEventListener('characteristicvaluechanged', this.listener);
    this.device = device;
    this.server = server;
    this.chunkChar = chunkChar;
    this.uplinkChar = uplinkChar;
    this.connected = true;
    this.onStatus('connected + subscribed ...1003');
    return device.name || DEVICE_NAME;
  }

  async disconnect() {
    if (this.chunkChar) {
      this.chunkChar.removeEventListener('characteristicvaluechanged', this.listener);
      try {
        await this.chunkChar.stopNotifications();
      } catch {
        /* Already disconnected by the peer. */
      }
    }
    if (this.server && this.server.connected) this.server.disconnect();
    this.connected = false;
    this.onStatus('disconnected');
  }

  /* ENC_STATE is a Write Command (writeWithoutResponse); BTN_EVENT and
   * RESYNC_REQUEST are Write Requests (writeWithResponse), src/kdp_uplink.h. */
  async writeUplink(bytes, { withResponse = true } = {}) {
    if (!this.uplinkChar || !this.connected) return false;
    if (withResponse && typeof this.uplinkChar.writeValueWithResponse === 'function') {
      await this.uplinkChar.writeValueWithResponse(bytes);
    } else if (!withResponse && typeof this.uplinkChar.writeValueWithoutResponse === 'function') {
      await this.uplinkChar.writeValueWithoutResponse(bytes);
    } else {
      await this.uplinkChar.writeValue(bytes);
    }
    return true;
  }
}
