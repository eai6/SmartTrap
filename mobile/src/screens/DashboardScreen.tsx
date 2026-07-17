import React, { useEffect, useState } from 'react';
import { View, Text, ScrollView, StyleSheet, RefreshControl, Alert } from 'react-native';
import { useTrap } from '../ble/useTrap';
import { Card, StatTile, Row, StatusDot, Button } from '../components/ui';
import { theme } from '../theme';

function ok(v?: string) {
  return v === 'OK' || v === 'CLEAR';
}

export default function DashboardScreen() {
  const { status, diag, mem, sd, detections, beamBlocked, lastEvent, recentEvents, recording, cooldownUntil, refresh, disconnect } =
    useTrap();
  // Local 1 Hz tick. The countdown is driven from cooldownUntil rather than polled:
  // the whole window is ~15s, so no poll rate the trap can survive would render it
  // smoothly. The trap pushes REC:START and EVENT(cool=); this just animates it.
  const [, tick] = useState(0);
  useEffect(() => {
    if (!cooldownUntil) return;
    const id = setInterval(() => tick((n) => n + 1), 1000);
    return () => clearInterval(id);
  }, [cooldownUntil]);

  const coolLeft = cooldownUntil ? Math.max(0, Math.ceil((cooldownUntil - Date.now()) / 1000)) : 0;
  const [refreshing, setRefreshing] = React.useState(false);

  // Poll every 10s (was 30s). This only fetches SLOW-moving things — uptime, clock,
  // storage, memory, component health. Everything live (detections, recording,
  // cooldown) is PUSHED by the trap via EVENT/REC:START, so no poll rate is what
  // makes the dashboard feel responsive.
  //
  // 10s is near the safe ceiling, and the limit is the firmware, not the phone:
  // refresh() is 2 commands (STATUS+DIAG), recordEvent() blocks loop() for ~11s so
  // nothing is drained during a burst, and CMD_QUEUE_LEN is 8 (7 usable) with
  // bleQueueCommand SILENTLY discarding on overflow (F4). At 10s a burst absorbs
  // ~1 poll = 2 commands. At 2s it would be ~5 polls = 10 commands — overflow, and
  // the dropped ones never answer. Don't go below ~5s until F2/F4 land (queue 16 +
  // ERROR:Busy), and note a faster poll also costs battery on a solar-powered trap.
  useEffect(() => {
    const id = setInterval(() => refresh().catch(() => undefined), 10000);
    return () => clearInterval(id);
  }, [refresh]);

  const onRefresh = async () => {
    setRefreshing(true);
    try {
      await refresh();
    } catch (e: any) {
      // M6: refresh() throws 'Not connected' from TrapClient.send, and neither the
      // RefreshControl nor the Button consumes the returned promise — so this was an
      // unhandled rejection (redbox in dev, silent in production) every time the trap
      // went out of range mid-pull.
      Alert.alert('Refresh failed', e?.message ?? 'The trap is not connected.');
    } finally {
      setRefreshing(false);
    }
  };

  const components: Array<[string, string | undefined]> = [
    ['Camera', diag.cam],
    ['Microphone', diag.mic],
    ['SD Card', diag.sd],
    ['RTC', diag.rtc],
    ['BLE', diag.ble],
    ['IR Beam', diag.ir],
  ];

  return (
    <ScrollView
      style={styles.wrap}
      contentContainerStyle={{ padding: 16 }}
      refreshControl={<RefreshControl refreshing={refreshing} onRefresh={onRefresh} tintColor={theme.accent} />}
    >
      <Card>
        <Text style={styles.deviceName}>{status.name || 'SmartTrap'}</Text>
        <Text style={styles.deviceMeta}>
          Firmware v{status.version || '?'} · {status.active ? 'ACTIVE' : 'SLEEPING'} · up {status.uptime || '—'}
        </Text>
        <Text style={styles.deviceMeta}>{status.time || 'time unknown'}</Text>
        {status.schedule ? <Text style={styles.deviceMeta}>Schedule {status.schedule}</Text> : null}
      </Card>

      <Card>
        <Text style={styles.bigLabel}>Total detections</Text>
        <Text style={styles.bigCount}>{detections}</Text>
        {lastEvent ? (
          <Text style={styles.eventLine}>
            Last: {lastEvent.time} · {lastEvent.frames} frames
          </Text>
        ) : null}

        {/* A trap mid-burst, in cooldown, or in USB mode is BLIND — the ISR drops
            beam breaks without counting them. Saying so is the difference between
            "it's broken" and "it's busy", which is the whole reason this exists.
            USB outranks the rest: it lasts minutes, not seconds. */}
        {status.usbMode ? (
          <View style={[styles.stateBox, { borderColor: theme.warn }]}>
            <Text style={[styles.stateText, { color: theme.warn }]}>🔌 USB drive mode — not detecting</Text>
            <Text style={styles.stateHint}>
              A computer has the SD card. Detection is stopped so the card can't be corrupted. The trap reboots itself
              back into detection when you eject it, or after 5 minutes idle.
            </Text>
          </View>
        ) : recording ? (
          <View style={[styles.stateBox, { borderColor: theme.accent }]}>
            <Text style={[styles.stateText, { color: theme.accent }]}>🔴 Recording burst…</Text>
            <Text style={styles.stateHint}>Capturing 10 frames (~11s). Beam breaks aren't counted right now.</Text>
          </View>
        ) : coolLeft > 0 ? (
          <View style={[styles.stateBox, { borderColor: theme.warn }]}>
            <Text style={[styles.stateText, { color: theme.warn }]}>⏳ Cooling down — {coolLeft}s</Text>
            <Text style={styles.stateHint}>
              Ignoring the beam so one moth isn't counted twice. It won't detect again until this clears.
            </Text>
          </View>
        ) : null}
      </Card>

      {beamBlocked ? (
        <Card style={{ borderColor: theme.warn }}>
          <Text style={{ color: theme.warn, fontWeight: '700' }}>⚠️ IR beam blocked — check for obstruction</Text>
        </Card>
      ) : null}

      {/* A group switched off is a degraded state the operator chose — and must keep
          seeing, or "why is the count low?" becomes a mystery weeks later. */}
      {status.beams && status.beams !== 'AB' ? (
        <Card>
          <Text style={[styles.stateText, { color: theme.warn }]}>
            ⚠️ Running on beam {status.beams} only
          </Text>
          <Text style={styles.stateHint}>
            The other receiver group is disabled, so anything crossing it alone won't be counted. Re-enable it in
            Settings once the fault is fixed.
          </Text>
        </Card>
      ) : null}

      {recentEvents.length > 0 ? (
        <Card title="Recent detections">
          <Text style={styles.stateHint}>
            Which receiver group fired. A run of single-group hits (all A or all B) points at a faulty LED or receiver in
            the other group — that's the one to disable in Settings.
          </Text>
          {recentEvents.slice(0, 12).map((e, i) => (
            <View key={`${e.detections}:${i}`} style={styles.evRow}>
              <Text style={styles.evNum}>#{e.detections}</Text>
              <Text style={styles.evTime}>{e.time || '—'}</Text>
              <Text
                style={[
                  styles.evBeams,
                  { color: e.beams === 'AB' ? theme.accent : theme.warn },
                ]}
              >
                {e.beams === 'AB' ? 'A+B' : e.beams === 'A' ? 'A only' : e.beams === 'B' ? 'B only' : (e.beams ?? '?')}
              </Text>
            </View>
          ))}
        </Card>
      ) : null}

      <Card title="Component health">
        {components.map(([label, val]) => (
          <View key={label} style={styles.compRow}>
            <StatusDot ok={val === undefined ? undefined : ok(val)} />
            <Text style={styles.compName}>{label}</Text>
            <Text style={[styles.compVal, { color: val === undefined ? theme.textDim : ok(val) ? theme.ok : theme.danger }]}>
              {val || '—'}
            </Text>
          </View>
        ))}
      </Card>

      <Card title="Storage">
        <View style={styles.barTrack}>
          <View style={[styles.barFill, { width: `${sd.pct ?? 0}%` }]} />
        </View>
        <Text style={styles.storageText}>
          {sd.used || '—'} / {sd.total || '—'} used · {sd.free || '—'} free
        </Text>
      </Card>

      <Card title="Memory">
        <Row>
          <StatTile label="Heap" value={mem.heap || '—'} />
          <StatTile label="PSRAM" value={mem.psram || '—'} />
          <StatTile label="Min heap" value={mem.minHeap || '—'} />
        </Row>
      </Card>

      <Button title="Refresh" onPress={onRefresh} />
      <Button title="Disconnect" variant="secondary" onPress={disconnect} style={{ marginTop: 10, marginBottom: 30 }} />
    </ScrollView>
  );
}

const styles = StyleSheet.create({
  wrap: { flex: 1, backgroundColor: theme.bg },
  deviceName: { color: theme.text, fontSize: 20, fontWeight: '800' },
  deviceMeta: { color: theme.textDim, marginTop: 4 },
  bigLabel: { color: theme.textDim, textAlign: 'center' },
  bigCount: { color: theme.accent, fontSize: 56, fontWeight: '800', textAlign: 'center' },
  eventLine: { color: theme.textDim, textAlign: 'center', marginTop: 4 },
  stateBox: {
    marginTop: 12,
    borderWidth: 1,
    borderRadius: 8,
    padding: 10,
    backgroundColor: 'rgba(255,255,255,0.04)',
  },
  stateText: { fontWeight: '700', textAlign: 'center' },
  stateHint: { color: theme.textDim, fontSize: 12, textAlign: 'center', marginTop: 4 },
  evRow: {
    flexDirection: 'row',
    alignItems: 'center',
    paddingVertical: 6,
    borderBottomWidth: 1,
    borderBottomColor: theme.border,
    gap: 8,
  },
  evNum: { color: theme.textDim, fontFamily: 'monospace', fontSize: 12, width: 44 },
  evTime: { color: theme.text, fontFamily: 'monospace', fontSize: 12, flex: 1 },
  evBeams: { fontWeight: '700', fontSize: 12 },
  compRow: { flexDirection: 'row', alignItems: 'center', paddingVertical: 6 },
  compName: { color: theme.text, flex: 1 },
  compVal: { fontWeight: '700' },
  barTrack: { height: 18, borderRadius: 9, backgroundColor: 'rgba(0,0,0,0.3)', overflow: 'hidden' },
  barFill: { height: '100%', backgroundColor: theme.accent },
  storageText: { color: theme.textDim, marginTop: 8, textAlign: 'center' },
});
