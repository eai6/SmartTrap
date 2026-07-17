/**
 * TrapProvider / useTrap — app-wide connection state and the imperative API the
 * screens call. Wraps a single TrapClient instance and folds notify messages
 * into React state.
 */
import React, { createContext, useContext, useEffect, useMemo, useRef, useState, useCallback } from 'react';
import { Device } from 'react-native-ble-plx';
import { TrapClient, DownloadResult } from './TrapClient';
import { Cmd, TrapStatus, TrapDiag, MemInfo, SdInfo, FileEntry, WifiInfo, DetectionEvent, TrapConfig } from './protocol';

export type ConnState = 'disconnected' | 'scanning' | 'connecting' | 'ready';

interface TrapContextValue {
  state: ConnState;
  status: TrapStatus;
  diag: TrapDiag;
  mem: MemInfo;
  sd: SdInfo;
  detections: number;
  beamBlocked: boolean;
  lastEvent: DetectionEvent | null;
  /** Most recent detections, newest first — kept in memory only (the trap's CSV is
   *  the record of truth). This is the evidence for spotting a faulty beam group:
   *  a run of single-group hits names the culprit. */
  recentEvents: DetectionEvent[];
  /** Mid-burst: the trap is capturing and loop() is blocked for ~11s. */
  recording: boolean;
  /** Epoch ms when the post-detection cooldown ends, or null. The trap ignores
   *  beam breaks until then — a blind trap must not look like an idle one. */
  cooldownUntil: number | null;
  wifi: WifiInfo | null;
  // directory browser
  path: string;
  entries: FileEntry[];
  listing: boolean;
  /** Last `ERROR:` the trap sent that wasn't consumed by a download (M2). */
  lastError: string | null;
  clearError: () => void;
  /** Runtime settings (NVS-backed on the trap). Null until CONFIG is fetched. */
  config: TrapConfig | null;
  /** Last NOTE: the trap sent — e.g. "cooldown raised to 35s to cover the burst". */
  configNote: string | null;
  clearConfigNote: () => void;
  fetchConfig: () => Promise<void>;
  setConfig: (key: string, value: string | number) => Promise<void>;
  reboot: () => Promise<void>;
  // discovery
  found: Device[];
  scanError: string | null;
  // actions
  startScan: () => Promise<void>;
  stopScan: () => void;
  connect: (deviceId: string) => Promise<void>;
  disconnect: () => Promise<void>;
  refresh: () => Promise<void>;
  list: (path?: string) => Promise<void>;
  cd: (dir: string) => Promise<void>;
  download: (name: string, onProgress?: (r: number, t: number) => void) => Promise<DownloadResult>;
  cancelDownload: () => void;
  del: (name: string) => Promise<void>;
  reset: () => Promise<void>;
  setTime: (date: Date) => Promise<void>;
  wifiOn: () => Promise<void>;
  wifiOff: () => Promise<void>;
  usbMode: () => Promise<void>;
  send: (raw: string) => Promise<void>;
}

const TrapContext = createContext<TrapContextValue | null>(null);

function fmtTime(d: Date): string {
  const p = (n: number) => String(n).padStart(2, '0');
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}:${p(d.getSeconds())}`;
}

export function TrapProvider({ children }: { children: React.ReactNode }) {
  const clientRef = useRef<TrapClient | null>(null);
  if (!clientRef.current) clientRef.current = new TrapClient();
  const client = clientRef.current;

  const [state, setState] = useState<ConnState>('disconnected');
  const [status, setStatus] = useState<TrapStatus>({});
  const [diag, setDiag] = useState<TrapDiag>({});
  const [mem, setMem] = useState<MemInfo>({});
  const [sd, setSd] = useState<SdInfo>({});
  const [detections, setDetections] = useState(0);
  const [beamBlocked, setBeamBlocked] = useState(false);
  const [lastEvent, setLastEvent] = useState<DetectionEvent | null>(null);
  const [recentEvents, setRecentEvents] = useState<DetectionEvent[]>([]);
  const [recording, setRecording] = useState(false);
  const [cooldownUntil, setCooldownUntil] = useState<number | null>(null);
  const [wifi, setWifi] = useState<WifiInfo | null>(null);
  const [path, setPath] = useState('/');
  const [entries, setEntries] = useState<FileEntry[]>([]);
  const [listing, setListing] = useState(false);
  const [found, setFound] = useState<Device[]>([]);
  const [scanError, setScanError] = useState<string | null>(null);
  const [lastError, setLastError] = useState<string | null>(null);
  const [config, setConfigState] = useState<TrapConfig | null>(null);
  const [configNote, setConfigNote] = useState<string | null>(null);

  // Fold notify messages into state.
  useEffect(() => {
    const off = client.onMessage((msg) => {
      switch (msg.kind) {
        case 'status':
          setStatus(msg.status);
          if (msg.status.detections != null) setDetections(msg.status.detections);
          if (msg.status.recording != null) setRecording(msg.status.recording);
          // Reconciles an app that connected mid-cooldown, with no EVENT to learn from.
          if (msg.status.cooldown != null) {
            setCooldownUntil(msg.status.cooldown > 0 ? Date.now() + msg.status.cooldown * 1000 : null);
          }
          break;
        case 'recStart':
          // Arrives when the burst begins; EVENT is ~11s behind it.
          setRecording(true);
          setDetections(msg.detections);
          break;
        case 'diag':
          setDiag(msg.diag);
          if (msg.diag.ir) setBeamBlocked(msg.diag.ir === 'BLOCKED');
          break;
        case 'memory':
          setMem(msg.mem);
          break;
        case 'sdinfo':
          setSd(msg.sd);
          break;
        case 'detections':
          setDetections(msg.count);
          break;
        case 'event':
          setDetections(msg.event.detections);
          setLastEvent(msg.event);
          // Bounded: this is a live diagnostic aid, not a log. The CSV on the card is
          // the record; an unbounded array here would just grow until the app died.
          setRecentEvents((prev) => [msg.event, ...prev].slice(0, 25));
          setRecording(false);
          // cool= is the REMAINDER at send time, not the total — the burst already
          // consumed most of the window, so counting the full duration from here
          // would overstate the blind time by ~11s.
          setCooldownUntil(msg.event.cooldown ? Date.now() + msg.event.cooldown * 1000 : null);
          break;
        case 'beam':
          setBeamBlocked(msg.blocked);
          break;
        case 'path':
          setPath(msg.path);
          setEntries([]);
          break;
        case 'entry':
          setEntries((prev) => [...prev, msg.entry]);
          break;
        case 'listEnd':
          setListing(false);
          break;
        case 'wifi':
          setWifi(msg.wifi);
          break;
        case 'wifiDown':
          setWifi(null);
          break;
        case 'config':
          setConfigState(msg.config);
          break;
        case 'note':
          // The trap telling us it adjusted something we asked for — e.g. raising the
          // cooldown to cover a longer burst. Surfacing this is the difference between
          // "my setting was changed" and "my setting was silently ignored".
          setConfigNote(msg.text);
          break;
        case 'error':
          // M2: without this the switch dropped every ERROR: on the floor, so a
          // failed LIST left `listing` true forever — the spinner that looked like
          // a hung app. Download errors never reach here; TrapClient consumes those
          // to reject the transfer (and FilesScreen reports them).
          setListing(false);
          setLastError(msg.reason);
          break;
      }
    });
    return off;
  }, [client]);

  useEffect(() => () => client.destroy(), [client]);

  const startScan = useCallback(async () => {
    setFound([]);
    setScanError(null);
    setState('scanning');
    const ok = await client.waitUntilPoweredOn();
    if (!ok) {
      setState('disconnected');
      throw new Error('Bluetooth is off');
    }
    const seen = new Set<string>();
    client.startScan(
      (device) => {
        if (seen.has(device.id)) return;
        seen.add(device.id);
        setFound((prev) => [...prev, device]);
      },
      (err) => {
        // Arrives after startScan() has already resolved, so it can't throw —
        // it has to land in state or it's invisible.
        setScanError(err.message || 'Scan failed');
        setState('disconnected');
      },
    );
  }, [client]);

  const stopScan = useCallback(() => {
    client.stopScan();
    setState((s) => (s === 'scanning' ? 'disconnected' : s));
  }, [client]);

  const refresh = useCallback(async () => {
    await client.send(Cmd.status());
    await client.send(Cmd.diag());
  }, [client]);

  const connect = useCallback(
    async (deviceId: string) => {
      setState('connecting');
      try {
        await client.connect(deviceId, () => {
          setState('disconnected');
          setStatus({});
          setDiag({});
          setWifi(null);
        });
        setState('ready');
        await refresh();
      } catch (e) {
        setState('disconnected');
        throw e;
      }
    },
    [client, refresh],
  );

  const disconnect = useCallback(async () => {
    await client.disconnect();
    setState('disconnected');
  }, [client]);

  const clearError = useCallback(() => setLastError(null), []);
  const clearConfigNote = useCallback(() => setConfigNote(null), []);
  const fetchConfig = useCallback(() => client.send(Cmd.config()), [client]);
  const setConfig = useCallback(
    (key: string, value: string | number) => {
      setConfigNote(null);
      setLastError(null);
      return client.send(Cmd.set(key, value));
    },
    [client],
  );
  const reboot = useCallback(() => client.send(Cmd.reboot()), [client]);

  const list = useCallback(
    async (p?: string) => {
      setListing(true);
      setEntries([]);
      setLastError(null);
      await client.send(Cmd.list(p));
    },
    [client],
  );

  const cd = useCallback(
    async (dir: string) => {
      setListing(true);
      setEntries([]);
      setLastError(null);
      await client.send(Cmd.cd(dir));
    },
    [client],
  );

  const download = useCallback(
    (name: string, onProgress?: (r: number, t: number) => void) => client.downloadFile(Cmd.get(name), onProgress),
    [client],
  );

  const cancelDownload = useCallback(() => client.cancelDownload(), [client]);
  const del = useCallback((name: string) => client.send(Cmd.del(name)), [client]);
  const reset = useCallback(() => client.send(Cmd.reset()), [client]);
  const setTime = useCallback((date: Date) => client.send(Cmd.setTime(fmtTime(date))), [client]);
  const wifiOn = useCallback(() => client.send(Cmd.wifiOn()), [client]);
  const wifiOff = useCallback(() => client.send(Cmd.wifiOff()), [client]);
  const usbMode = useCallback(() => client.send(Cmd.usb()), [client]);
  const send = useCallback((raw: string) => client.send(raw), [client]);

  const value = useMemo<TrapContextValue>(
    () => ({
      state, status, diag, mem, sd, detections, beamBlocked, lastEvent, wifi,
      recentEvents, recording, cooldownUntil,
      path, entries, listing, found, scanError, lastError, clearError,
      config, configNote, clearConfigNote, fetchConfig, setConfig, reboot,
      startScan, stopScan, connect, disconnect, refresh,
      list, cd, download, cancelDownload, del, reset, setTime,
      wifiOn, wifiOff, usbMode, send,
    }),
    [
      state, status, diag, mem, sd, detections, beamBlocked, lastEvent, wifi,
      recentEvents, recording, cooldownUntil,
      path, entries, listing, found, scanError, lastError, clearError,
      config, configNote, clearConfigNote, fetchConfig, setConfig, reboot,
      startScan, stopScan, connect, disconnect, refresh,
      list, cd, download, cancelDownload, del, reset, setTime,
      wifiOn, wifiOff, usbMode, send,
    ],
  );

  return <TrapContext.Provider value={value}>{children}</TrapContext.Provider>;
}

export function useTrap(): TrapContextValue {
  const ctx = useContext(TrapContext);
  if (!ctx) throw new Error('useTrap must be used inside <TrapProvider>');
  return ctx;
}
