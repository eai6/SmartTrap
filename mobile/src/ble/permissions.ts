/** Runtime permission requests for BLE (Android 12+ needs the new BT perms). */
import { Platform, PermissionsAndroid } from 'react-native';

export async function ensureBlePermissions(): Promise<boolean> {
  if (Platform.OS !== 'android') return true; // iOS uses Info.plist prompts

  const sdk = typeof Platform.Version === 'number' ? Platform.Version : parseInt(String(Platform.Version), 10);

  if (sdk >= 31) {
    const res = await PermissionsAndroid.requestMultiple([
      PermissionsAndroid.PERMISSIONS.BLUETOOTH_SCAN,
      PermissionsAndroid.PERMISSIONS.BLUETOOTH_CONNECT,
    ]);
    return (
      res['android.permission.BLUETOOTH_SCAN'] === 'granted' &&
      res['android.permission.BLUETOOTH_CONNECT'] === 'granted'
    );
  }

  // Android 11 and below: scanning requires location.
  const granted = await PermissionsAndroid.request(
    PermissionsAndroid.PERMISSIONS.ACCESS_FINE_LOCATION,
  );
  return granted === 'granted';
}
