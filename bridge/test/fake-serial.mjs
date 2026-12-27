// `serialport` replaced by one fake port (node --import): test/serial.test.mjs.
// Written to, it sends back the line, in two pieces, cut in the middle of a
// character. It takes a moment to list and to open.
import { registerHooks } from 'node:module';

const source = `
import { EventEmitter } from 'node:events';
const pause = () => new Promise((r) => setTimeout(r, 150));
let held = false;
export class SerialPort extends EventEmitter {
  static async list() {
    await pause();
    return [{ path: '/dev/cu.usbserial-fake', vendorId: '1' }];
  }
  isOpen = false;
  open(done) {
    pause().then(() => {
      if (held) return done(new Error('already open'));
      held = this.isOpen = true;
      done(null);
    });
  }
  write(text) {
    if (text === '\\n') return;
    const bytes = Buffer.from(text);
    const at = bytes.findIndex((b) => b > 127) + 1;
    this.emit('data', bytes.subarray(0, at));
    this.emit('data', bytes.subarray(at));
  }
  close() {
    held = this.isOpen = false;
    this.emit('close');
  }
}`;
const url = 'data:text/javascript,' + encodeURIComponent(source);
registerHooks({ resolve: (name, context, next) => (name === 'serialport' ? { url, shortCircuit: true } : next(name, context)) });
