// Runs web/index.html's own parseStatus against the real bridge through node-usb's WebUSB.
//   cd tools/webtest && npm install && node status.js ../../web/index.html
const fs = require("fs");
const { WebUSB } = require("usb");
const html = fs.readFileSync(process.argv[2], "utf8");
const src = html.match(/function parseStatus[\s\S]*?\n}\n/)[0];
const parseStatus = new Function(src + "; return parseStatus;")();
(async () => {
  const usb = new WebUSB({ allowAllDevices: true });
  const dev = (await usb.getDevices()).find((d) => d.vendorId === 0x303a && d.productId === 0x81f0);
  if (!dev) throw new Error("bridge not found");
  await dev.open();
  if (dev.configuration === null) await dev.selectConfiguration(1);
  const itf = ((d) => (d.configuration.interfaces.find((i) => { const a = i.alternates[0]; return a.interfaceClass === 0xff && a.interfaceSubclass === 0 && a.interfaceProtocol === 0 && a.endpoints.length === 0; }) || { interfaceNumber: 4 }).interfaceNumber)(dev);
  await dev.claimInterface(itf);
  const r = await dev.controlTransferIn({ requestType: "vendor", recipient: "interface", request: 0x16, value: 0, index: itf }, 1024);
  console.log("status transfer:", r.status, r.data.byteLength, "bytes");
  console.log(JSON.stringify(parseStatus(r.data), null, 1));
  const l = await dev.controlTransferIn({ requestType: "vendor", recipient: "interface", request: 0x10, value: 0, index: itf }, 1024);
  console.log("log transfer:", l.status, l.data.byteLength, "bytes");
  await dev.close();
})().catch((e) => { console.error("FAILED:", e.message); process.exit(1); });
