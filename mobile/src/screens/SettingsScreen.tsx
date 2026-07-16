import React from 'react';
import { View, Text, ScrollView, StyleSheet, Alert } from 'react-native';
import { useTrap } from '../ble/useTrap';
import { Card, Button } from '../components/ui';
import { theme } from '../theme';

export default function SettingsScreen() {
  const { status, setTime, reset, usbMode } = useTrap();

  const onSyncTime = async () => {
    try {
      await setTime(new Date());
      Alert.alert('Time synced', "The trap's clock was set to this phone's time.");
    } catch (e: any) {
      Alert.alert('Failed', e?.message ?? 'Could not set time');
    }
  };

  const onReset = () => {
    Alert.alert(
      'Reset all data',
      'This deletes every recording and log on the SD card and resets the moth count to 0. This cannot be undone.',
      [
        { text: 'Cancel', style: 'cancel' },
        {
          text: 'Reset',
          style: 'destructive',
          onPress: () =>
            reset()
              .then(() => Alert.alert('Reset', 'Device data cleared.'))
              .catch((e) => Alert.alert('Failed', e?.message ?? 'Reset error')),
        },
      ],
    );
  };

  const onUsb = () => {
    usbMode()
      .then(() => Alert.alert('USB drive mode', 'Plug the trap into a computer to copy files over USB.'))
      .catch((e) => Alert.alert('Failed', e?.message ?? 'Could not start USB mode'));
  };

  return (
    <ScrollView style={styles.wrap} contentContainerStyle={{ padding: 16 }}>
      <Card title="Clock">
        <Text style={styles.line}>Device time: {status.time || 'unknown'}</Text>
        <Text style={styles.hint}>
          The DS3231 keeps time on a coin cell. Sync it to your phone if it has drifted or lost power.
        </Text>
        <Button title="Sync clock to phone time" onPress={onSyncTime} />
      </Card>

      <Card title="Wired offload">
        <Text style={styles.hint}>
          Start USB Mass Storage to mount the SD card as a drive on a computer — a wired fallback for bulk copies.
        </Text>
        <Button title="Start USB drive mode" variant="secondary" onPress={onUsb} />
      </Card>

      <Card title="Danger zone">
        <Text style={styles.hint}>Erase all recordings and logs and reset the detection count.</Text>
        <Button title="Reset — delete all data" variant="danger" onPress={onReset} />
      </Card>

      <Text style={styles.footer}>
        SmartTrap companion · protocol v2.0{'\n'}Penn State University / CSIR-CRI Ghana
      </Text>
    </ScrollView>
  );
}

const styles = StyleSheet.create({
  wrap: { flex: 1, backgroundColor: theme.bg },
  line: { color: theme.text, marginBottom: 8 },
  hint: { color: theme.textDim, fontSize: 13, marginBottom: 12 },
  footer: { color: theme.textDim, fontSize: 12, textAlign: 'center', marginTop: 20 },
});
