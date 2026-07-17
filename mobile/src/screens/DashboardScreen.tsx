import React, { useEffect } from 'react';
import { View, Text, ScrollView, StyleSheet, RefreshControl, Alert } from 'react-native';
import { useTrap } from '../ble/useTrap';
import { Card, StatTile, Row, StatusDot, Button } from '../components/ui';
import { theme } from '../theme';

function ok(v?: string) {
  return v === 'OK' || v === 'CLEAR';
}

export default function DashboardScreen() {
  const { status, diag, mem, sd, detections, beamBlocked, lastEvent, refresh, disconnect } = useTrap();
  const [refreshing, setRefreshing] = React.useState(false);

  // Poll status every 30s while the dashboard is mounted.
  useEffect(() => {
    const id = setInterval(() => refresh().catch(() => undefined), 30000);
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
      </Card>

      {beamBlocked ? (
        <Card style={{ borderColor: theme.warn }}>
          <Text style={{ color: theme.warn, fontWeight: '700' }}>⚠️ IR beam blocked — check for obstruction</Text>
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
  compRow: { flexDirection: 'row', alignItems: 'center', paddingVertical: 6 },
  compName: { color: theme.text, flex: 1 },
  compVal: { fontWeight: '700' },
  barTrack: { height: 18, borderRadius: 9, backgroundColor: 'rgba(0,0,0,0.3)', overflow: 'hidden' },
  barFill: { height: '100%', backgroundColor: theme.accent },
  storageText: { color: theme.textDim, marginTop: 8, textAlign: 'center' },
});
