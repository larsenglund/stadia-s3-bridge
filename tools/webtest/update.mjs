// Firmware update exactly as web/index.html does it, from Node: WebUSB reboot-to-download (node-usb), then the
// vendored esptool-js over a Web-Serial-shaped adapter around `serialport`. Without a running bridge it does
// the page's "Repair it" path (flash through the ROM port only).
//   cd tools/webtest && npm install && node update.mjs ../../web      (after pio run + tools/web_firmware.py)
import fs from "fs";
import path from "path";
import { createRequire } from "module";
import { pathToFileURL } from "url";
const require = createRequire(import.meta.url);
const { WebUSB } = require("usb");
const { SerialPort } = require("serialport");
const WEB = process.argv[2];
const { ESPLoader, Transport } = await import(pathToFileURL(path.join(WEB, "vendor/esptool-js/esptool.js")).href);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

class WebSerialShim {
  constructor(p) { this.path = p.path; this.info = { usbVendorId: parseInt(p.vendorId, 16), usbProductId: parseInt(p.productId, 16) }; }
  getInfo() { return this.info; }
  async open({ baudRate }) {
    this.sp = new SerialPort({ path: this.path, baudRate, autoOpen: false });
    await new Promise((res, rej) => this.sp.open((e) => (e ? rej(e) : res())));
    const sp = this.sp;
    this.readable = new ReadableStream({ start(c) { sp.on("data", (d) => c.enqueue(new Uint8Array(d))); sp.on("close", () => { try { c.close(); } catch (_) {} }); } });
    this.writable = new WritableStream({ write(chunk) { return new Promise((res, rej) => sp.write(Buffer.from(chunk), (e) => (e ? rej(e) : sp.drain(res)))); } });
  }
  async setSignals(s) {
    // Web Serial changes only the signals given; serialport's set() resets the others to defaults, so keep state.
    this.sig = this.sig || { dtr: false, rts: false };
    if ("dataTerminalReady" in s) this.sig.dtr = s.dataTerminalReady;
    if ("requestToSend" in s) this.sig.rts = s.requestToSend;
    await new Promise((res, rej) => this.sp.set({ ...this.sig }, (e) => (e ? rej(e) : res())));
  }
  async close() { await new Promise((res) => this.sp.close(() => res())); }
}

// The debug interface: 4 before firmware 0x0400, 8 since.
const debugItf = (d) => (d.configuration.interfaces.find((i) => { const a = i.alternates[0]; return a.interfaceClass === 0xff && a.interfaceSubclass === 0 && a.interfaceProtocol === 0 && a.endpoints.length === 0; }) || { interfaceNumber: 4 }).interfaceNumber;
const usb = new WebUSB({ allowAllDevices: true });
let dev = (await usb.getDevices()).find((d) => d.vendorId === 0x303a && d.productId === 0x81f0);
if (dev) {
  await dev.open(); if (dev.configuration === null) await dev.selectConfiguration(1);
  const itf = debugItf(dev); await dev.claimInterface(itf);
  try { await dev.controlTransferOut({ requestType: "vendor", recipient: "interface", request: 0x11, value: 0, index: itf }); } catch (_) {}
  try { await dev.close(); } catch (_) {}
  console.log("asked the bridge to reboot into download mode");
}
let info = null;
for (let i = 0; i < 40 && !info; i++) {
  await sleep(250);
  info = (await SerialPort.list()).find((p) => (p.vendorId || "").toLowerCase() === "303a" && (p.productId || "").toLowerCase() === "1001");
}
if (!info) throw new Error("ROM port 303A:1001 didn't appear");
console.log("ROM port", info.path);
const man = JSON.parse(fs.readFileSync(path.join(WEB, "firmware/manifest.json"), "utf8"));
const files = man.files.map((f) => ({ data: new Uint8Array(fs.readFileSync(path.join(WEB, "firmware", f.path))), address: f.offset }));
const transport = new Transport(new WebSerialShim(info), false);
const terminal = { clean() {}, writeLine(s) { if (/Chip|Writing|Wrote|Hash|Leaving|Hard|error/i.test(s)) console.log("  ", s); }, write() {} };
const loader = new ESPLoader({ transport, baudrate: 115200, terminal });
console.log("chip:", await loader.main("no_reset"));
let last = -1;
await loader.writeFlash({ fileArray: files, flashSize: "keep", flashMode: "keep", flashFreq: "keep", eraseAll: false, compress: true,
  reportProgress: (i, w, t) => { const p = Math.floor((w / t) * 4); if (p !== last) { last = p; console.log(`   file ${i} ${Math.round((w / t) * 100)}%`); } } });
await loader.writeReg(0x6000812C, 0, 0x1);   // clear RTC_CNTL_FORCE_DOWNLOAD_BOOT, as the page does
await loader.after("custom_reset", undefined, "D0|R1|W200|R0|W200");
try { await transport.disconnect(); } catch (_) {}
console.log("flashed", man.version, "; waiting for the bridge");
for (let i = 0; i < 40; i++) {
  await sleep(500);
  const d = (await usb.getDevices()).find((x) => x.vendorId === 0x303a && x.productId === 0x81f0);
  if (d) { console.log("bridge is back after", (i + 1) / 2, "s"); process.exit(0); }
}
throw new Error("bridge didn't come back");
