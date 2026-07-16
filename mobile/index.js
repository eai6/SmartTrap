import { registerRootComponent } from 'expo';
import { Buffer } from 'buffer';
import App from './App';

// react-native-ble-plx exchanges base64; make Buffer available globally.
global.Buffer = global.Buffer || Buffer;

registerRootComponent(App);
