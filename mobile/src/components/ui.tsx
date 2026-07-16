/** Small shared UI primitives so the screens stay declarative. */
import React from 'react';
import { View, Text, Pressable, StyleSheet, ActivityIndicator, ViewStyle } from 'react-native';
import { theme } from '../theme';

export function Card({ title, children, style }: { title?: string; children: React.ReactNode; style?: ViewStyle }) {
  return (
    <View style={[styles.card, style]}>
      {title ? <Text style={styles.cardTitle}>{title}</Text> : null}
      {children}
    </View>
  );
}

export function StatTile({ label, value, color }: { label: string; value: string; color?: string }) {
  return (
    <View style={styles.tile}>
      <Text style={styles.tileLabel}>{label}</Text>
      <Text style={[styles.tileValue, color ? { color } : null]}>{value}</Text>
    </View>
  );
}

export function Button({
  title,
  onPress,
  variant = 'primary',
  disabled,
  style,
}: {
  title: string;
  onPress: () => void;
  variant?: 'primary' | 'danger' | 'secondary';
  disabled?: boolean;
  style?: ViewStyle;
}) {
  const bg =
    disabled ? '#3a4150' : variant === 'danger' ? theme.danger : variant === 'secondary' ? '#3a4150' : theme.accent;
  const fg = variant === 'primary' ? '#0f1419' : '#fff';
  return (
    <Pressable
      onPress={disabled ? undefined : onPress}
      style={({ pressed }) => [styles.btn, { backgroundColor: bg, opacity: pressed ? 0.85 : 1 }, style]}
    >
      <Text style={[styles.btnText, { color: fg }]}>{title}</Text>
    </Pressable>
  );
}

export function StatusDot({ ok }: { ok: boolean | undefined }) {
  const color = ok === undefined ? theme.textDim : ok ? theme.ok : theme.danger;
  return <View style={[styles.dot, { backgroundColor: color }]} />;
}

export function Row({ children, style }: { children: React.ReactNode; style?: ViewStyle }) {
  return <View style={[styles.row, style]}>{children}</View>;
}

export function Spinner({ label }: { label?: string }) {
  return (
    <View style={styles.spinner}>
      <ActivityIndicator color={theme.accent} />
      {label ? <Text style={styles.spinnerLabel}>{label}</Text> : null}
    </View>
  );
}

const styles = StyleSheet.create({
  card: {
    backgroundColor: theme.cardSolid,
    borderRadius: theme.radius,
    padding: 16,
    marginBottom: 16,
    borderWidth: 1,
    borderColor: theme.border,
  },
  cardTitle: { color: theme.accent, fontSize: 16, fontWeight: '700', marginBottom: 12 },
  tile: {
    flex: 1,
    minWidth: 120,
    backgroundColor: 'rgba(0,0,0,0.25)',
    borderRadius: 8,
    padding: 14,
    alignItems: 'center',
  },
  tileLabel: { color: theme.textDim, fontSize: 12 },
  tileValue: { color: theme.text, fontSize: 22, fontWeight: '700', marginTop: 6 },
  btn: { paddingVertical: 13, paddingHorizontal: 18, borderRadius: 10, alignItems: 'center', justifyContent: 'center' },
  btnText: { fontWeight: '700', fontSize: 15 },
  dot: { width: 10, height: 10, borderRadius: 5, marginRight: 8 },
  row: { flexDirection: 'row', gap: 10, flexWrap: 'wrap' },
  spinner: { flexDirection: 'row', alignItems: 'center', gap: 10, padding: 12 },
  spinnerLabel: { color: theme.textDim },
});
