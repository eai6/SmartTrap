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

/**
 * Reject a download if no DATA: chunk arrives for this long.
 *
 * NOT the ~10s the audit suggested (M2). cmdGet streams from loop(), and
 * recordEvent() blocks loop() for JPEG_BURST_COUNT(10) * JPEG_BURST_INTERVAL_MS(1000)
 * + 300ms warmup + 500ms tail = ~10.8s (see F4). A GET issued while a burst is
 * recording sits in the queue for that whole window, so a 10s watchdog would abort
 * a perfectly healthy download every time a moth trips the beam at the wrong moment
 * — turning a rare hang into a routine failure. 20s clears the known blocking
 * window with margin.
 *
 * If F4's burst ever moves off loop(), this can come back down.
 */
const DOWNLOAD_STALL_MS = 20000;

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
  private dlTimer: ReturnType<typeof setTimeout> | null = null;

  // -- lifecycle -----------------------------------------------------------

  onMessage(fn: MessageListener): () => void {
    this.listeners.add(fn);
    return () => this.listeners.delete(fn);
  }

  private emit(msg: TrapMessage) {
    // An ERROR: while a download is in flight is terminal for it — this is the M2
    // wedge. The protocol has no correlation IDs, so an error can't be tied to the
    // command that caused it; the download is attributed because it's the only
    // in-flight request that can hang forever. Consumed here rather than forwarded,
    // so FilesScreen's catch reports it once instead of twice.
    if (msg.kind === 'error' && this.dl) {
      this.failDownload(new Error(msg.reason));
      return;
    }
    // Intercept file-transfer frames for the active download.
    if (this.dl) {
      if (msg.kind === 'fileStart') {
        this.dl.size = msg.size;
        this.dl.name = msg.name;
        this.armDlWatchdog();
        return;
      }
      if (msg.kind === 'fileData') {
        const bytes = hexToBytes(msg.hex);
        this.dl.chunks.push(bytes);
        this.dl.received += bytes.length;
        this.dl.onProgress?.(this.dl.received, this.dl.size);
        this.armDlWatchdog();
        return;
      }
      if (msg.kind === 'fileEnd') {
        this.finishDownload();
        return;
      }
      if (msg.kind === 'cancelled') {
        this.failDownload(new Error('Download cancelled'));
        return;
      }
    }
    for (const fn of this.listeners) fn(msg);
  }

  /** (Re)start the stall timer. Every frame that means progress resets it. */
  private armDlWatchdog() {
    if (this.dlTimer) clearTimeout(this.dlTimer);
    this.dlTimer = setTimeout(() => {
      this.failDownload(
        new Error(`Trap stopped sending data (no response for ${DOWNLOAD_STALL_MS / 1000}s)`),
      );
    }, DOWNLOAD_STALL_MS);
  }

  private clearDlWatchdog() {
    if (this.dlTimer) clearTimeout(this.dlTimer);
    this.dlTimer = null;
  }

  /** Single exit for every failed download: clear the timer, drop dl, reject once. */
  private failDownload(err: Error) {
    this.clearDlWatchdog();
    const dl = this.dl;
    if (!dl) return;
    this.dl = null;
    dl.reject(err);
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
      // M10: a mid-transfer drop used to hang the promise forever — no frame is
      // ever coming, so don't make the watchdog wait it out.
      this.failDownload(new Error('Trap disconnected during download'));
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
      // Armed before the write lands: a GET can be silently dropped by the
      // firmware's queue on overflow (F4), in which case no frame ever arrives and
      // this timer is the only thing that ends the wait.
      this.armDlWatchdog();
      this.send(getCommand).catch((e) => {
        this.failDownload(e instanceof Error ? e : new Error(String(e)));
      });
    });
  }

  cancelDownload() {
    if (this.dl) this.send('GETCANCEL').catch(() => undefined);
  }

  private finishDownload() {
    this.clearDlWatchdog();
    const dl = this.dl;
    if (!dl) return;
    this.dl = null;
    const total = dl.chunks.reduce((n, c) => n + c.length, 0);

    // FILE_START advertises the size; FILE_END only means the firmware stopped
    // sending. Nothing compared the two, so a short transfer — a dropped notify,
    // the F3 chunk-clamp bug at low MTU — resolved as success and wrote a corrupt
    // file the user had no reason to distrust. For a device whose whole purpose is
    // data collection, silently-wrong data is worse than a failed download.
    if (dl.size > 0 && total !== dl.size) {
      dl.reject(
        new Error(`Incomplete transfer: got ${total} of ${dl.size} bytes. File not saved.`),
      );
      return;
    }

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
