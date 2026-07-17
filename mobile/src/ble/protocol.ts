/**
 * SmartTrap BLE protocol — UUIDs, command builders, and response parsing.
 * Mirrors docs/SmartTrap_v2.0_BLE_Protocol.md. Keep the two in sync.
 */

export const SERVICE_UUID = '4fafc201-1fb5-459e-8fcc-c5c9c331914b';
/** device → phone (notify) */
export const NOTIFY_UUID = 'beb5483e-36e1-4688-b7f5-ea07361b26a8';
/** phone → device (write) */
export const CMD_UUID = 'beb5483e-36e1-4688-b7f5-ea07361b26a9';

export const DEVICE_NAME_PREFIX = 'SmartTrap';

/** Commands the phone can send. */
export const Cmd = {
  status: () => 'STATUS',
  diag: () => 'DIAG',
  detections: () => 'DETECTIONS',
  ping: () => 'PING',
  list: (path?: string) => (path ? `LIST:${path}` : 'LIST'),
  cd: (dir: string) => `CD:${dir}`,
  get: (name: string) => `GET:${name}`,
  getCancel: () => 'GETCANCEL',
  del: (name: string) => `DELETE:${name}`,
  reset: () => 'RESET',
  setTime: (iso: string) => `SETTIME:${iso}`, // "YYYY-MM-DD HH:MM:SS"
  config: () => 'CONFIG',
  /** One key at a time; the trap echoes the effective CONFIG after each. */
  set: (key: string, value: string | number) => `SET:${key}=${value}`,
  reboot: () => 'REBOOT',
  wifiOn: () => 'WIFI:ON',
  wifiOff: () => 'WIFI:OFF',
  usb: () => 'USB',
} as const;

// ---------------------------------------------------------------------------
// Parsed data shapes
// ---------------------------------------------------------------------------

export interface TrapStatus {
  name?: string;
  version?: string;
  uptime?: string;
  time?: string;
  schedule?: string;
  active?: boolean;
  detections?: number;
  /** Mid-burst right now. */
  recording?: boolean;
  /** Seconds left in the post-detection cooldown, during which the ISR ignores
   *  beam breaks. Carried on STATUS so an app connecting mid-cooldown isn't blind. */
  cooldown?: number;
  /** USB mass-storage mode: a host owns the SD card and detection is STOPPED (F8).
   *  The trap reboots itself back into detection on eject or after an idle timeout. */
  usbMode?: boolean;
  /** Enabled receiver groups, e.g. "AB" or "A". Anything but "AB" is degraded. */
  beams?: string;
}

export interface TrapDiag {
  cam?: string;
  mic?: string;
  sd?: string;
  rtc?: string;
  ble?: string;
  ir?: string;
}

export interface MemInfo {
  heap?: string;
  psram?: string;
  minHeap?: string;
}

export interface SdInfo {
  total?: string;
  used?: string;
  free?: string;
  pct?: number;
}

export interface FileEntry {
  name: string;
  type: 'dir' | 'file';
  size?: number;
}

export interface WifiInfo {
  ssid: string;
  pass: string;
  ip: string;
  url: string;
}

/** Runtime settings, editable over BLE and stored in the trap's NVS. */
export interface TrapConfig {
  name: string;
  /** Frames captured per detection. */
  burst: number;
  /** Post-detection blind window, seconds, measured from the moment of detection. */
  cool: number;
  /** Smallest cooldown the current burst allows — the firmware refuses anything
   *  below this, because a cooldown shorter than the burst never fires at all. */
  coolMin: number;
  passkey: string;
  /** ms between frames; fixed in firmware, sent so the app can show burst duration. */
  burstMs: number;
  /** Receiver group kill switches. At least one is always on. */
  beamA: boolean;
  beamB: boolean;
}

export interface DetectionEvent {
  detections: number;
  time: string;
  frames: number;
  dir: string;
  /** Seconds of cooldown REMAINING when the trap sent this — not the total. The
   *  ~11s burst has already consumed most of the window by the time EVENT lands. */
  cooldown?: number;
  /** Which receiver group(s) fired: "AB" both, "A"/"B" one. This is the signal for
   *  spotting a faulty group — a run of single-group hits points at the culprit. */
  beams?: string;
}

/** A parsed notify line, discriminated by `kind`. */
export type TrapMessage =
  | { kind: 'status'; status: TrapStatus }
  | { kind: 'diag'; diag: TrapDiag }
  | { kind: 'memory'; mem: MemInfo }
  | { kind: 'sdinfo'; sd: SdInfo }
  | { kind: 'detections'; count: number }
  | { kind: 'recStart'; detections: number }
  | { kind: 'event'; event: DetectionEvent }
  | { kind: 'beam'; blocked: boolean }
  | { kind: 'path'; path: string }
  | { kind: 'entry'; entry: FileEntry }
  | { kind: 'listEnd' }
  | { kind: 'fileStart'; name: string; size: number }
  | { kind: 'fileData'; hex: string }
  | { kind: 'fileEnd' }
  | { kind: 'cancelled' }
  | { kind: 'wifi'; wifi: WifiInfo }
  | { kind: 'wifiDown' }
  | { kind: 'config'; config: TrapConfig }
  | { kind: 'note'; text: string }
  | { kind: 'ok'; context: string }
  | { kind: 'deleted'; name: string }
  | { kind: 'resetOk' }
  | { kind: 'pong' }
  | { kind: 'error'; reason: string }
  | { kind: 'raw'; text: string };

/** Split "key=val,key=val" into an object. */
function kv(body: string): Record<string, string> {
  const out: Record<string, string> = {};
  for (const pair of body.split(',')) {
    const eq = pair.indexOf('=');
    if (eq > 0) out[pair.slice(0, eq).trim()] = pair.slice(eq + 1).trim();
  }
  return out;
}

/** Parse one notify line into a typed message. */
export function parseLine(line: string): TrapMessage {
  const text = line.trim();

  if (text.startsWith('STATUS:')) {
    const m = kv(text.slice(7));
    return {
      kind: 'status',
      status: {
        name: m.name,
        version: m.v,
        uptime: m.uptime,
        time: m.time,
        schedule: m.sched,
        active: m.active ? m.active === 'YES' : undefined,
        detections: m.det != null ? parseInt(m.det, 10) : undefined,
        recording: m.rec != null ? m.rec === '1' : undefined,
        cooldown: m.cool != null ? parseInt(m.cool, 10) : undefined,
        usbMode: m.usb != null ? m.usb === '1' : undefined,
        beams: m.beams || undefined,
      },
    };
  }
  if (text.startsWith('DIAG:')) {
    const m = kv(text.slice(5));
    return { kind: 'diag', diag: { cam: m.cam, mic: m.mic, sd: m.sd, rtc: m.rtc, ble: m.ble, ir: m.ir } };
  }
  if (text.startsWith('MEMORY:')) {
    const m = kv(text.slice(7));
    return { kind: 'memory', mem: { heap: m.heap, psram: m.psram, minHeap: m.minHeap } };
  }
  if (text.startsWith('SDINFO:')) {
    const m = kv(text.slice(7));
    return { kind: 'sdinfo', sd: { total: m.total, used: m.used, free: m.free, pct: m.pct ? parseInt(m.pct, 10) : undefined } };
  }
  if (text.startsWith('DETECTIONS:')) {
    return { kind: 'detections', count: parseInt(text.slice(11), 10) || 0 };
  }
  // Must precede the RESET:/generic checks — pushed when a burst STARTS, ~11s
  // before EVENT, so the app can show the detection as it happens instead of
  // looking idle through the whole capture.
  if (text.startsWith('REC:START:')) {
    return { kind: 'recStart', detections: parseInt(text.slice(10), 10) || 0 };
  }
  if (text.startsWith('EVENT:')) {
    const m = kv(text.slice(6));
    return {
      kind: 'event',
      event: {
        detections: parseInt(m.det, 10) || 0,
        time: m.time || '',
        frames: parseInt(m.frames, 10) || 0,
        dir: m.dir || '',
        cooldown: m.cool != null ? parseInt(m.cool, 10) : undefined,
        beams: m.beams || undefined,
      },
    };
  }
  if (text === 'BEAM:BLOCKED') return { kind: 'beam', blocked: true };
  if (text === 'BEAM:RESTORED') return { kind: 'beam', blocked: false };

  if (text.startsWith('PATH:')) return { kind: 'path', path: text.slice(5) };
  if (text.startsWith('DIR:')) return { kind: 'entry', entry: { name: text.slice(4), type: 'dir' } };
  if (text.startsWith('FILE:')) {
    const rest = text.slice(5);
    const idx = rest.lastIndexOf(':');
    if (idx > 0) {
      return { kind: 'entry', entry: { name: rest.slice(0, idx), type: 'file', size: parseInt(rest.slice(idx + 1), 10) || 0 } };
    }
    return { kind: 'entry', entry: { name: rest, type: 'file' } };
  }
  if (text === 'LIST_END') return { kind: 'listEnd' };

  if (text.startsWith('FILE_START:')) {
    const rest = text.slice(11);
    const idx = rest.lastIndexOf(':');
    return { kind: 'fileStart', name: rest.slice(0, idx), size: parseInt(rest.slice(idx + 1), 10) || 0 };
  }
  if (text.startsWith('DATA:')) return { kind: 'fileData', hex: text.slice(5) };
  if (text === 'FILE_END') return { kind: 'fileEnd' };
  if (text === 'CANCELLED') return { kind: 'cancelled' };

  if (text.startsWith('WIFI:SSID=')) {
    const m = kv(text.slice(5));
    return { kind: 'wifi', wifi: { ssid: m.SSID, pass: m.PASS, ip: m.IP, url: m.URL } };
  }
  if (text === 'WIFI:DOWN') return { kind: 'wifiDown' };

  if (text.startsWith('CONFIG:')) {
    const m = kv(text.slice(7));
    return {
      kind: 'config',
      config: {
        name: m.name || '',
        burst: parseInt(m.burst, 10) || 0,
        cool: parseInt(m.cool, 10) || 0,
        coolMin: parseInt(m.coolmin, 10) || 0,
        passkey: m.passkey || '',
        burstMs: parseInt(m.burstms, 10) || 1000,
        beamA: m.beama !== '0',
        beamB: m.beamb !== '0',
      },
    };
  }
  if (text.startsWith('NOTE:')) return { kind: 'note', text: text.slice(5) };

  if (text.startsWith('OK:')) return { kind: 'ok', context: text.slice(3) };
  if (text.startsWith('DELETED:')) return { kind: 'deleted', name: text.slice(8) };
  if (text.startsWith('RESET:OK')) return { kind: 'resetOk' };
  if (text === 'PONG') return { kind: 'pong' };
  if (text.startsWith('ERROR:')) return { kind: 'error', reason: text.slice(6) };

  return { kind: 'raw', text };
}

/** Decode a lowercase hex string to bytes. */
export function hexToBytes(hex: string): Uint8Array {
  const clean = hex.trim();
  const out = new Uint8Array(clean.length >> 1);
  for (let i = 0; i < out.length; i++) {
    out[i] = parseInt(clean.substr(i * 2, 2), 16);
  }
  return out;
}
