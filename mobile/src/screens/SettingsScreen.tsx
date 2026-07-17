import React from 'react';
import { View, Text, ScrollView, StyleSheet, Alert, Pressable } from 'react-native';
import { useTrap } from '../ble/useTrap';
import { Card, Button } from '../components/ui';
import { theme } from '../theme';

export default function SettingsScreen() {
  const { status, setTime, reset, usbMode, lastError, clearError } = useTrap();

  const onSyncTime = async () => {
    try {
      await setTime(new Date());
      // Deliberately not "Time synced": this promise resolves when the WRITE is
      // acked, not when the trap accepts the clock. cmdSetTime can still answer
      // ERROR:NoRTC / ERROR:BadTimeFormat over notify (F5/F19), which lands in the
      // banner above. Claiming success here would contradict it.
      Alert.alert('Clock sync sent', 'Check the RTC row on the Dashboard to confirm it took.');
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
      .then(() =>
        Alert.alert(
          'USB drive mode',
          'Detection is now STOPPED — the trap will not count moths until this ends.\n\n' +
            'Plug into a computer and copy the files. Eject the drive when done and the trap ' +
            'reboots itself back into detection; if you just unplug, it recovers after 5 minutes.',
        ),
      )
      .catch((e) => Alert.alert('Failed', e?.message ?? 'Could not start USB mode'));
  };

  return (
    <ScrollView style={styles.wrap} contentContainerStyle={{ padding: 16 }}>
      {/* The trap answers SETTIME/USB/RESET asynchronously over notify, so an
          ERROR: lands here rather than in the button's promise (see M2). With the
          Files tab gone this is the app's only error surface. */}
      {lastError ? (
        <Pressable onPress={clearError} style={styles.errorBox}>
          <Text style={styles.errorText}>⚠️ Trap reported: {lastError}</Text>
          <Text style={styles.errorHint}>Tap to dismiss</Text>
        </Pressable>
      ) : null}

      <Card title="Clock">
        <Text style={styles.line}>Device time: {status.time || 'unknown'}</Text>
        <Text style={styles.hint}>
          The DS3231 keeps time on a coin cell. Sync it to your phone if it has drifted or lost power.
        </Text>
        <Button title="Sync clock to phone time" onPress={onSyncTime} />
      </Card>

      <Card title="Wired offload">
        <Text style={styles.hint}>
          Mount the SD card as a drive over USB to copy recordings and logs. This is the way to get data off the trap —
          Bluetooth download is disabled until it can be trusted to transfer a file intact.
        </Text>
        <Text style={styles.warn}>
          Detection stops while the card is mounted — the trap can't safely write to a card a computer is holding. It
          resumes automatically on eject, or 5 minutes after the host goes quiet.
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
  warn: { color: theme.danger, fontSize: 13, marginBottom: 12 },
  errorBox: {
    backgroundColor: 'rgba(255,90,90,0.12)',
    borderWidth: 1,
    borderColor: theme.danger,
    borderRadius: 8,
    padding: 10,
    marginBottom: 12,
  },
  errorText: { color: theme.danger, fontWeight: '700' },
  errorHint: { color: theme.textDim, fontSize: 11, marginTop: 2 },
  footer: { color: theme.textDim, fontSize: 12, textAlign: 'center', marginTop: 20 },
});
