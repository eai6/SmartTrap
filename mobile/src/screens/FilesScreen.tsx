import React, { useEffect, useState } from 'react';
import { View, Text, FlatList, Pressable, StyleSheet, Alert } from 'react-native';
import * as FileSystem from 'expo-file-system';
import { Buffer } from 'buffer';
import { useTrap } from '../ble/useTrap';
import { FileEntry } from '../ble/protocol';
import { Button, Spinner } from '../components/ui';
import { theme } from '../theme';

function icon(e: FileEntry): string {
  if (e.type === 'dir') return '📁';
  const ext = e.name.split('.').pop()?.toLowerCase();
  if (ext === 'csv') return '📊';
  if (ext === 'jpg' || ext === 'jpeg') return '🖼️';
  if (ext === 'wav') return '🔊';
  return '📄';
}

function fmtSize(n?: number): string {
  if (n == null) return '';
  if (n < 1024) return `${n} B`;
  if (n < 1024 * 1024) return `${(n / 1024).toFixed(1)} KB`;
  return `${(n / (1024 * 1024)).toFixed(1)} MB`;
}

export default function FilesScreen() {
  const { path, entries, listing, lastError, clearError, list, cd, download, cancelDownload, del, wifi, wifiOn, wifiOff } =
    useTrap();
  const [progress, setProgress] = useState<{ name: string; pct: number } | null>(null);

  useEffect(() => {
    list('/').catch(() => undefined);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  const onDownload = async (e: FileEntry) => {
    if (progress) return;
    setProgress({ name: e.name, pct: 0 });
    try {
      const res = await download(e.name, (r, t) => {
        setProgress({ name: e.name, pct: t ? Math.round((r / t) * 100) : 0 });
      });
      const dir = `${FileSystem.documentDirectory}SmartTrap/`;
      await FileSystem.makeDirectoryAsync(dir, { intermediates: true }).catch(() => undefined);
      const dest = `${dir}${res.name.split('/').pop()}`;
      const b64 = Buffer.from(res.bytes).toString('base64');
      await FileSystem.writeAsStringAsync(dest, b64, { encoding: FileSystem.EncodingType.Base64 });
      Alert.alert('Downloaded', `Saved ${res.bytes.length} bytes to app storage:\n${dest}`);
    } catch (err: any) {
      Alert.alert('Download failed', err?.message ?? 'Transfer error');
    } finally {
      setProgress(null);
    }
  };

  const onDelete = (e: FileEntry) => {
    Alert.alert('Delete file', `Delete ${e.name}?`, [
      { text: 'Cancel', style: 'cancel' },
      {
        text: 'Delete',
        style: 'destructive',
        onPress: () => del(e.name).then(() => list(path)).catch(() => undefined),
      },
    ]);
  };

  return (
    <View style={styles.wrap}>
      <View style={styles.pathBar}>
        <Pressable onPress={() => cd('..')} style={styles.upBtn}>
          <Text style={styles.upText}>⬆︎ Up</Text>
        </Pressable>
        <Text style={styles.path} numberOfLines={1}>
          {path}
        </Text>
        <Pressable onPress={() => list(path)} style={styles.upBtn}>
          <Text style={styles.upText}>↻</Text>
        </Pressable>
      </View>

      {lastError ? (
        <Pressable onPress={clearError} style={styles.errorBox}>
          <Text style={styles.errorText}>⚠️ {lastError}</Text>
          <Text style={styles.errorHint}>Tap to dismiss</Text>
        </Pressable>
      ) : null}

      {progress ? (
        <View style={styles.progressWrap}>
          <View style={styles.progTrack}>
            <View style={[styles.progFill, { width: `${progress.pct}%` }]} />
          </View>
          <Text style={styles.progText}>
            {progress.name} — {progress.pct}%
          </Text>
          <Button title="Cancel" variant="secondary" onPress={cancelDownload} />
        </View>
      ) : null}

      <FlatList
        data={entries}
        keyExtractor={(e, i) => `${e.type}:${e.name}:${i}`}
        ListEmptyComponent={listing ? <Spinner label="Listing…" /> : <Text style={styles.empty}>Empty folder.</Text>}
        renderItem={({ item }) => (
          <View style={styles.item}>
            <Text style={styles.icon}>{icon(item)}</Text>
            <Pressable style={{ flex: 1 }} onPress={() => (item.type === 'dir' ? cd(item.name) : onDownload(item))}>
              <Text style={styles.name}>{item.name}</Text>
              {item.type === 'file' ? <Text style={styles.size}>{fmtSize(item.size)}</Text> : null}
            </Pressable>
            {item.type === 'file' ? (
              <>
                <Pressable onPress={() => onDownload(item)} style={styles.act}>
                  <Text style={styles.actText}>⬇︎</Text>
                </Pressable>
                <Pressable onPress={() => onDelete(item)} style={styles.act}>
                  <Text style={[styles.actText, { color: theme.danger }]}>🗑️</Text>
                </Pressable>
              </>
            ) : null}
          </View>
        )}
      />

      <View style={styles.wifiBox}>
        {wifi ? (
          <>
            <Text style={styles.wifiTitle}>WiFi hotspot up — fast image download</Text>
            <Text style={styles.wifiLine}>SSID: {wifi.ssid}</Text>
            <Text style={styles.wifiLine}>Password: {wifi.pass}</Text>
            <Text style={styles.wifiLine}>Open: {wifi.url}</Text>
            <Text style={styles.wifiHint}>
              Join this WiFi network in your phone settings, open the URL in a browser to pull full-resolution images,
              then turn the hotspot off.
            </Text>
            <Button title="Turn hotspot off" variant="secondary" onPress={() => wifiOff().catch(() => undefined)} />
          </>
        ) : (
          <>
            <Text style={styles.wifiHint}>
              Downloading many images over Bluetooth is slow. Raise the trap's WiFi hotspot to pull full bursts fast.
            </Text>
            <Button title="Start WiFi image download" onPress={() => wifiOn().catch(() => undefined)} />
          </>
        )}
      </View>
    </View>
  );
}

const styles = StyleSheet.create({
  wrap: { flex: 1, backgroundColor: theme.bg, padding: 12 },
  pathBar: { flexDirection: 'row', alignItems: 'center', gap: 8, marginBottom: 10 },
  upBtn: { backgroundColor: '#3a4150', paddingVertical: 8, paddingHorizontal: 12, borderRadius: 8 },
  upText: { color: '#fff', fontWeight: '700' },
  path: { flex: 1, color: theme.accent, fontFamily: 'monospace' },
  empty: { color: theme.textDim, textAlign: 'center', marginTop: 30 },
  item: {
    flexDirection: 'row',
    alignItems: 'center',
    paddingVertical: 12,
    borderBottomWidth: 1,
    borderBottomColor: theme.border,
    gap: 10,
  },
  icon: { fontSize: 20 },
  name: { color: theme.text, fontSize: 15 },
  size: { color: theme.textDim, fontSize: 12, marginTop: 2 },
  act: { padding: 8 },
  actText: { fontSize: 18 },
  errorBox: {
    backgroundColor: 'rgba(255,90,90,0.12)',
    borderWidth: 1,
    borderColor: theme.danger,
    borderRadius: 8,
    padding: 10,
    marginBottom: 10,
  },
  errorText: { color: theme.danger, fontWeight: '700' },
  errorHint: { color: theme.textDim, fontSize: 11, marginTop: 2 },
  progressWrap: { marginBottom: 12, gap: 8 },
  progTrack: { height: 14, borderRadius: 7, backgroundColor: 'rgba(0,0,0,0.3)', overflow: 'hidden' },
  progFill: { height: '100%', backgroundColor: theme.accent },
  progText: { color: theme.textDim, fontSize: 12 },
  wifiBox: { borderTopWidth: 1, borderTopColor: theme.border, paddingTop: 12, gap: 8 },
  wifiTitle: { color: theme.accent, fontWeight: '700' },
  wifiLine: { color: theme.text, fontFamily: 'monospace' },
  wifiHint: { color: theme.textDim, fontSize: 13 },
});
