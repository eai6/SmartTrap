/**
 * TrapClient — thin wrapper over react-native-ble-plx that speaks the SmartTrap
 * protocol (see protocol.ts). Handles scanning, connect + subscribe, command
 * writes, and hex-chunked file download reassembly.
 *
 * react-native-ble-plx moves bytes as base64 strings, so we encode/decode with
 * Buffer (polyfilled in index.js).
 */
import { BleManager, Device, Subscription, State } from 'react-native-ble-plx';
import { Buffer } from 'buffer';
import {
  SERVICE_UUID,
  NOTIFY_UUID,
  CMD_UUID,
  DEVICE_NAME_PREFIX,
  parseLine,
  hexToBytes,
  TrapMessage,
} from './protocol';

type MessageListener = (msg: TrapMessage) => void;
type DeviceListener = (device: Device) => void;
type ScanErrorListener = (error: Error) => void;

export interface DownloadResult {
  name: string;
  bytes: Uint8Array;
}

export class TrapClient {
  private manager = new BleManager();
  private device: Device | null = null;
  private notifySub: Subscription | null = null;
  private listeners = new Set<MessageListener>();

  // in-flight file download state
  private dl: {
    name: string;
    size: number;
    chunks: Uint8Array[];
    received: number;
    onProgress?: (received: number, total: number) => void;
    resolve: (r: DownloadResult) => void;
    reject: (e: Error) => void;
  } | null = null;

  // -- lifecycle -----------------------------------------------------------

  onMessage(fn: MessageListener): () => void {
    this.listeners.add(fn);
    return () => this.listeners.delete(fn);
  }

  private emit(msg: TrapMessage) {
    // Intercept file-transfer frames for the active download.
    if (this.dl) {
      if (msg.kind === 'fileStart') {
        this.dl.size = msg.size;
        this.dl.name = msg.name;
        return;
      }
      if (msg.kind === 'fileData') {
        const bytes = hexToBytes(msg.hex);
        this.dl.chunks.push(bytes);
        this.dl.received += bytes.length;
        this.dl.onProgress?.(this.dl.received, this.dl.size);
        return;
      }
      if (msg.kind === 'fileEnd') {
        this.finishDownload();
        return;
      }
      if (msg.kind === 'cancelled') {
        const dl = this.dl;
        this.dl = null;
        dl.reject(new Error('Download cancelled'));
        return;
      }
    }
    for (const fn of this.listeners) fn(msg);
  }

  async waitUntilPoweredOn(timeoutMs = 8000): Promise<boolean> {
    const state = await this.manager.state();
    if (state === State.PoweredOn) return true;
    return new Promise((resolve) => {
      const sub = this.manager.onStateChange((s) => {
        if (s === State.PoweredOn) {
          sub.remove();
          resolve(true);
        }
      }, true);
      setTimeout(() => {
        sub.remove();
        resolve(false);
      }, timeoutMs);
    });
  }

  // -- scan ----------------------------------------------------------------

  startScan(onDevice: DeviceListener, onError?: ScanErrorListener) {
    this.manager.startDeviceScan([SERVICE_UUID], { allowDuplicates: false }, (error, device) => {
      // A scan error is terminal — ble-plx stops the scan. Dropping it here is
      // what turns "no permission" into a spinner that never resolves.
      if (error) {
        this.manager.stopDeviceScan();
        onError?.(error);
        return;
      }
      if (!device) return;
      const named = device.name || device.localName || '';
      if (named.startsWith(DEVICE_NAME_PREFIX) || device.serviceUUIDs?.includes(SERVICE_UUID)) {
        onDevice(device);
      }
    });
  }

  stopScan() {
    this.manager.stopDeviceScan();
  }

  // -- connect -------------------------------------------------------------

  async connect(deviceId: string, onDisconnect?: () => void): Promise<void> {
    this.stopScan();
    let dev = await this.manager.connectToDevice(deviceId, { requestMTU: 517 });
    dev = await dev.discoverAllServicesAndCharacteristics();
    this.device = dev;

    dev.onDisconnected(() => {
      this.notifySub?.remove();
      this.notifySub = null;
      this.device = null;
      onDisconnect?.();
    });

    // Buffer notify frames and split on newline so a single packet carrying
    // multiple lines still parses correctly.
    let carry = '';
    this.notifySub = dev.monitorCharacteristicForService(
      SERVICE_UUID,
      NOTIFY_UUID,
      (error, ch) => {
        if (error || !ch?.value) return;
        const text = Buffer.from(ch.value, 'base64').toString('utf8');
        carry += text;
        let nl: number;
        while ((nl = carry.indexOf('\n')) >= 0) {
          const line = carry.slice(0, nl);
          carry = carry.slice(nl + 1);
          if (line.length) this.emit(parseLine(line));
        }
        // A frame with no newline is still a complete message in our contract.
        if (carry.length && carry.indexOf('\n') < 0) {
          this.emit(parseLine(carry));
          carry = '';
        }
      },
    );
  }

  async disconnect(): Promise<void> {
    if (this.device) {
      try {
        await this.device.cancelConnection();
      } catch {
        /* already gone */
      }
    }
    this.device = null;
  }

  get isConnected(): boolean {
    return this.device != null;
  }

  // -- commands ------------------------------------------------------------

  async send(command: string): Promise<void> {
    if (!this.device) throw new Error('Not connected');
    const b64 = Buffer.from(command, 'utf8').toString('base64');
    await this.device.writeCharacteristicWithResponseForService(SERVICE_UUID, CMD_UUID, b64);
  }

  // -- file download (BLE) -------------------------------------------------

  downloadFile(
    getCommand: string,
    onProgress?: (received: number, total: number) => void,
  ): Promise<DownloadResult> {
    if (this.dl) return Promise.reject(new Error('A download is already in progress'));
    return new Promise<DownloadResult>((resolve, reject) => {
      this.dl = { name: '', size: 0, chunks: [], received: 0, onProgress, resolve, reject };
      this.send(getCommand).catch((e) => {
        this.dl = null;
        reject(e);
      });
    });
  }

  cancelDownload() {
    if (this.dl) this.send('GETCANCEL').catch(() => undefined);
  }

  private finishDownload() {
    const dl = this.dl;
    if (!dl) return;
    this.dl = null;
    const total = dl.chunks.reduce((n, c) => n + c.length, 0);
    const out = new Uint8Array(total);
    let off = 0;
    for (const c of dl.chunks) {
      out.set(c, off);
      off += c.length;
    }
    dl.resolve({ name: dl.name, bytes: out });
  }

  destroy() {
    this.notifySub?.remove();
    this.manager.destroy();
  }
}
