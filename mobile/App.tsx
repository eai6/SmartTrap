import React, { useState } from 'react';
import { View, Text, Pressable, StyleSheet, SafeAreaView, StatusBar as RNStatusBar, Platform } from 'react-native';
import { StatusBar } from 'expo-status-bar';
import { TrapProvider, useTrap } from './src/ble/useTrap';
import ScanScreen from './src/screens/ScanScreen';
import DashboardScreen from './src/screens/DashboardScreen';
import FilesScreen from './src/screens/FilesScreen';
import SettingsScreen from './src/screens/SettingsScreen';
import { theme } from './src/theme';

type Tab = 'dashboard' | 'files' | 'settings';

const TABS: { key: Tab; label: string; icon: string }[] = [
  { key: 'dashboard', label: 'Dashboard', icon: '📊' },
  { key: 'files', label: 'Files', icon: '📁' },
  { key: 'settings', label: 'Settings', icon: '⚙️' },
];

function Main() {
  const { state } = useTrap();
  const [tab, setTab] = useState<Tab>('dashboard');

  // Until the trap is connected, the scan screen owns the whole surface.
  if (state !== 'ready') {
    return <ScanScreen />;
  }

  return (
    <View style={{ flex: 1 }}>
      <View style={{ flex: 1 }}>
        {tab === 'dashboard' && <DashboardScreen />}
        {tab === 'files' && <FilesScreen />}
        {tab === 'settings' && <SettingsScreen />}
      </View>
      <View style={styles.tabBar}>
        {TABS.map((t) => {
          const active = t.key === tab;
          return (
            <Pressable key={t.key} style={styles.tab} onPress={() => setTab(t.key)}>
              <Text style={[styles.tabIcon, active && { opacity: 1 }]}>{t.icon}</Text>
              <Text style={[styles.tabLabel, active && { color: theme.accent }]}>{t.label}</Text>
            </Pressable>
          );
        })}
      </View>
    </View>
  );
}

export default function App() {
  return (
    <TrapProvider>
      <SafeAreaView style={styles.safe}>
        <StatusBar style="light" />
        <Main />
      </SafeAreaView>
    </TrapProvider>
  );
}

const styles = StyleSheet.create({
  safe: {
    flex: 1,
    backgroundColor: theme.bg,
    paddingTop: Platform.OS === 'android' ? RNStatusBar.currentHeight : 0,
  },
  tabBar: {
    flexDirection: 'row',
    borderTopWidth: 1,
    borderTopColor: theme.border,
    backgroundColor: theme.cardSolid,
  },
  tab: { flex: 1, alignItems: 'center', paddingVertical: 10 },
  tabIcon: { fontSize: 20, opacity: 0.6 },
  tabLabel: { color: theme.textDim, fontSize: 12, marginTop: 2 },
});
