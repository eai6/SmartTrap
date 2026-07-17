import React, { useEffect, useState } from 'react';
import { View, Text, ScrollView, StyleSheet, Alert, Pressable, TextInput } from 'react-native';
import { useTrap } from '../ble/useTrap';
import { Card, Button } from '../components/ui';
import { theme } from '../theme';

export default function SettingsScreen() {
  const { status, setTime, reset, usbMode, lastError, clearError, config, configNote, clearConfigNote, fetchConfig, setConfig, reboot } =
    useTrap();

  // Draft values so a half-typed number isn't sent on every keystroke.
  const [burst, setBurst] = useState('');
  const [cool, setCool] = useState('');
  const [name, setName] = useState('');
  const [passkey, setPasskey] = useState('');

  useEffect(() => {
    void fetchConfig().catch(() => undefined);
  }, [fetchConfig]);

  // Re-seed the drafts whenever the trap reports its effective config — including
  // after it raises the cooldown for us, so the field shows what's really set.
  useEffect(() => {
    if (!config) return;
    setBurst(String(config.burst));
    setCool(String(config.cool));
    setName(config.name);
    setPasskey(config.passkey);
  }, [config]);

  const apply = (key: string, value: string) => {
    if (!value.trim()) return;
    setConfig(key, value.trim()).catch((e: any) => Alert.alert('Failed', e?.message ?? 'Could not apply setting'));
  };

  const burstSeconds = config ? ((config.burst * config.burstMs) / 1000).toFixed(1) : '?';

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

      {configNote ? (
        <Pressable onPress={clearConfigNote} style={styles.noteBox}>
          <Text style={styles.noteText}>ℹ️ {configNote}</Text>
          <Text style={styles.errorHint}>Tap to dismiss</Text>
        </Pressable>
      ) : null}

      <Card title="Detection">
        {config ? (
          <>
            <Text style={styles.label}>Images per detection</Text>
            <View style={styles.row}>
              <TextInput
                style={styles.input}
                value={burst}
                onChangeText={setBurst}
                keyboardType="number-pad"
                placeholderTextColor={theme.textDim}
              />
              <Button title="Apply" variant="secondary" onPress={() => apply('burst', burst)} />
            </View>
            <Text style={styles.hint}>
              {config.burst} frames × {config.burstMs}ms ≈ {burstSeconds}s per burst. The trap can't detect while
              capturing.
            </Text>

            <Text style={styles.label}>Cooldown (seconds)</Text>
            <View style={styles.row}>
              <TextInput
                style={styles.input}
                value={cool}
                onChangeText={setCool}
                keyboardType="number-pad"
                placeholderTextColor={theme.textDim}
              />
              <Button title="Apply" variant="secondary" onPress={() => apply('cool', cool)} />
            </View>
            <Text style={styles.hint}>
              Blind window after each moth, timed from detection — the burst happens inside it. Minimum {config.coolMin}s
              for a {config.burst}-frame burst: a cooldown shorter than the burst would expire before it ends and never
              suppress anything.
            </Text>
          </>
        ) : (
          <Text style={styles.hint}>Loading settings…</Text>
        )}
      </Card>

      <Card title="Receiver groups">
        {config ? (
          <>
            <Text style={styles.hint}>
              Group A: LEDs on D6 → receivers on D7. Group B: LEDs on D0 → receivers on D1. If one group's LED or
              receiver fails it can trigger continuously and bury the real count — switch it off here. Check "Recent
              detections" on the Dashboard to see which group is misbehaving. Takes effect immediately, no restart.
            </Text>
            <View style={styles.beamRow}>
              <Text style={styles.label}>Group A (D7)</Text>
              <Button
                title={config.beamA ? 'Disable' : 'Enable'}
                variant={config.beamA ? 'danger' : 'secondary'}
                onPress={() => apply('beama', config.beamA ? '0' : '1')}
              />
            </View>
            <View style={styles.beamRow}>
              <Text style={styles.label}>Group B (D1)</Text>
              <Button
                title={config.beamB ? 'Disable' : 'Enable'}
                variant={config.beamB ? 'danger' : 'secondary'}
                onPress={() => apply('beamb', config.beamB ? '0' : '1')}
              />
            </View>
            {!config.beamA || !config.beamB ? (
              <Text style={styles.warn}>
                Running on one group only — anything crossing the disabled beam alone is not counted.
              </Text>
            ) : (
              <Text style={styles.hint}>Both groups active. One must always stay on.</Text>
            )}
          </>
        ) : null}
      </Card>

      <Card title="Identity">
        {config ? (
          <>
            <Text style={styles.label}>Device name</Text>
            <View style={styles.row}>
              <TextInput style={styles.input} value={name} onChangeText={setName} autoCapitalize="none" maxLength={20} />
              <Button title="Apply" variant="secondary" onPress={() => apply('name', name)} />
            </View>

            <Text style={styles.label}>Pairing passkey (6 digits)</Text>
            <View style={styles.row}>
              <TextInput
                style={styles.input}
                value={passkey}
                onChangeText={setPasskey}
                keyboardType="number-pad"
                maxLength={6}
              />
              <Button title="Apply" variant="secondary" onPress={() => apply('passkey', passkey)} />
            </View>
            <Text style={styles.warn}>
              Name and passkey only take effect after a restart. Already-paired phones keep working — the passkey is only
              used when pairing a new one. Forget it and unpair every phone, and the trap needs re-flashing.
            </Text>
            <Button
              title="Restart trap"
              variant="secondary"
              onPress={() =>
                Alert.alert('Restart trap', 'The trap reboots and reconnects in a few seconds.', [
                  { text: 'Cancel', style: 'cancel' },
                  { text: 'Restart', onPress: () => reboot().catch(() => undefined) },
                ])
              }
            />
          </>
        ) : null}
      </Card>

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
  noteBox: {
    backgroundColor: 'rgba(78,204,163,0.10)',
    borderWidth: 1,
    borderColor: theme.accent,
    borderRadius: 8,
    padding: 10,
    marginBottom: 12,
  },
  noteText: { color: theme.accent, fontWeight: '700' },
  label: { color: theme.text, fontWeight: '700', marginBottom: 6 },
  row: { flexDirection: 'row', alignItems: 'center', gap: 8, marginBottom: 6 },
  beamRow: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', gap: 12, marginBottom: 10 },
  input: {
    flex: 1,
    color: theme.text,
    backgroundColor: 'rgba(0,0,0,0.25)',
    borderWidth: 1,
    borderColor: theme.border,
    borderRadius: 8,
    paddingHorizontal: 10,
    paddingVertical: 8,
    fontFamily: 'monospace',
  },
  footer: { color: theme.textDim, fontSize: 12, textAlign: 'center', marginTop: 20 },
});
