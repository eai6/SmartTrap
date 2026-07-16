/** Shared visual tokens — mirrors the dark palette of the old web client. */
export const theme = {
  bg: '#0f1419',
  bgAlt: '#16213e',
  card: 'rgba(255,255,255,0.06)',
  cardSolid: '#1b2333',
  border: 'rgba(255,255,255,0.12)',
  text: '#ffffff',
  textDim: '#8b95a5',
  accent: '#4ecca3',
  accentDim: '#3db892',
  danger: '#ff6b6b',
  warn: '#ffd93d',
  ok: '#4ecca3',
  radius: 12,
} as const;

export type Theme = typeof theme;
