import React, { useEffect, useState } from 'react';
import { View, Text, FlatList, Pressable, StyleSheet, Alert } from 'react-native';
import { Device } from 'react-native-ble-plx';
import { useTrap } from '../ble/useTrap';
import { ensureBlePermissions } from '../ble/permissions';
import { Button, Spinner } from '../components/ui';
import { theme } from '../theme';

export default function ScanScreen() {
  const { state, found, scanError, startScan, stopScan, connect } = useTrap();
  const [error, setError] = useState<string | null>(null);
  const shown = error ?? scanError;

  const scanning = state === 'scanning';
  const connecting = state === 'connecting';

  const begin = async () => {
    setError(null);
    try {
      // Some OEMs throw from requestMultiple rather than returning 'denied',
      // so this has to be inside the try, not before it.
      const ok = await ensureBlePermissions();
      if (!ok) {
        setError('Bluetooth permission denied. Enable it in Settings.');
        return;
      }
      await startScan();
    } catch (e: any) {
      setError(e?.message ?? 'Scan failed');
    }
  };

  useEffect(() => {
    void begin();
    return () => stopScan();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  const onPick = async (d: Device) => {
    stopScan();
    try {
      await connect(d.id);
    } catch (e: any) {
      Alert.alert('Connection failed', e?.message ?? 'Could not connect. Try again.');
    }
  };

  return (
    <View style={styles.wrap}>
      <Text style={styles.title}>🦋 SmartTrap</Text>
      <Text style={styles.subtitle}>Find a trap nearby</Text>

      {connecting ? <Spinner label="Connecting & pairing…" /> : null}
      {shown ? <Text style={styles.error}>{shown}</Text> : null}

      <FlatList
        style={{ flex: 1 }}
        data={found}
        keyExtractor={(d) => d.id}
        ListEmptyComponent={
          scanning ? <Spinner label="Scanning for traps…" /> : <Text style={styles.empty}>No traps found yet.</Text>
        }
        renderItem={({ item }) => (
          <Pressable style={styles.device} onPress={() => onPick(item)}>
            <View style={{ flex: 1 }}>
              <Text style={styles.deviceName}>{item.name || item.localName || 'SmartTrap'}</Text>
              <Text style={styles.deviceId}>{item.id}</Text>
            </View>
            {item.rssi != null ? <Text style={styles.rssi}>{item.rssi} dBm</Text> : null}
          </Pressable>
        )}
      />

      <Button
        title={scanning ? 'Stop scanning' : 'Scan again'}
        variant={scanning ? 'secondary' : 'primary'}
        onPress={scanning ? stopScan : begin}
        style={{ marginTop: 12 }}
      />
    </View>
  );
}

const styles = StyleSheet.create({
  wrap: { flex: 1, padding: 20, backgroundColor: theme.bg },
  title: { color: theme.accent, fontSize: 30, fontWeight: '800', textAlign: 'center' },
  subtitle: { color: theme.textDim, textAlign: 'center', marginBottom: 16 },
  empty: { color: theme.textDim, textAlign: 'center', marginTop: 30 },
  error: { color: theme.danger, textAlign: 'center', marginBottom: 10 },
  device: {
    flexDirection: 'row',
    alignItems: 'center',
    backgroundColor: theme.cardSolid,
    borderRadius: 10,
    padding: 16,
    marginBottom: 10,
    borderWidth: 1,
    borderColor: theme.border,
  },
  deviceName: { color: theme.text, fontSize: 16, fontWeight: '700' },
  deviceId: { color: theme.textDim, fontSize: 12, marginTop: 2 },
  rssi: { color: theme.accent, fontSize: 12 },
});
