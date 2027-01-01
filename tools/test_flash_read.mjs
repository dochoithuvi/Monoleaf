// The backup over the real Transport and ESPLoader of the page, against a reader that loses bytes.
// The simulated stub does what the ESP32-S31 stub in the bundle does (read from its machine code):
// one packet, then wait for its acknowledgement; damaged packets dropped; any complete packet that is
// not 4 bytes long ends the read with a digest and is then taken as a command.
import { test } from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { ESPLoader, Transport } from "../docs/vendor/esptool-js-0.7.1.bundle.js";
import { BACKUP_BYTES } from "../docs/mobile/core.mjs";
import { readSnapshot, PacketLink, RECEIVE_BUFFER } from "../docs/mobile/flash-read.mjs";
import { problem } from "../docs/mobile/guide.mjs";
import { EspUsbCdcPort } from "../docs/mobile/webusb-cdc.mjs";

console.log = () => {}; // the library traces to the console
const END = 0xc0, ESC = 0xdb;
const flash = new Uint8Array(BACKUP_BYTES);
{ let x = 0x12345678; // all byte values, with many ends and escapes
  for (let i = 0; i < flash.length; i++) { x = Math.imul(x, 1664525) + 1013904223 | 0; const r = x >>> 24; flash[i] = r < 12 ? END : r < 24 ? ESC : r; } }
const md5 = bytes => createHash("md5").update(bytes).digest();
const slip = bytes => {
  const out = new Uint8Array(bytes.length * 2 + 2); let n = 0; out[n++] = END;
  for (const b of bytes) { if (b === END) { out[n++] = ESC; out[n++] = 0xdc; } else if (b === ESC) { out[n++] = ESC; out[n++] = 0xdd; } else out[n++] = b; }
  out[n++] = END; return out.slice(0, n);
};
const u32 = (b, i) => (b[i] | b[i + 1] << 8 | b[i + 2] << 16 | b[i + 3] << 24) >>> 0;

/** `out(frame, kind, at)` and `in(bytes)` return what really arrives. */
class Reader {
  constructor({ out = f => f, into = b => b, md5Reply = d => d } = {}) {
    Object.assign(this, { out, into, md5Reply, rx: [], state: 0, read: null, commands: [], opened: 0, dead: false, options: [] });
  }
  getInfo() { return {}; }
  async open(options) {
    this.opened++; this.options.push(options); this.state = 0; this.rx = []; this.read = null; this.dead = false;
    this.readable = new ReadableStream({ start: c => { this.c = c; }, cancel() {} });
    this.writable = new WritableStream({ write: bytes => { for (const b of this.into(bytes)) this.byte(b); } });
  }
  async close() { this.readable = this.writable = null; }
  async setSignals() {}
  // The receiver of the stub, states as in its code: 0 outside, 1 inside, 2 after an escape.
  byte(b) {
    if (this.dead) return;
    if (this.state === 0) { if (b === END) { this.state = 1; this.rx = []; } return; }
    if (this.state === 1) {
      if (b === END) { const p = this.rx; this.rx = []; this.state = 0; if (p.length) this.packet(Uint8Array.from(p)); return; }
      if (b === ESC) this.state = 2; else this.rx.push(b);
      return;
    }
    if (b === 0xdc || b === 0xdd) { this.rx.push(b === 0xdc ? END : ESC); this.state = 1; } else { this.rx = []; this.state = 0; }
  }
  put(bytes, kind, at) { if (!this.dead) { const f = this.out(slip(bytes), kind, at, this); if (f.length) this.c.enqueue(f); } }
  reply(op, value, body = new Uint8Array(0)) {
    const p = new Uint8Array(10 + body.length); p[0] = 1; p[1] = op; p[2] = body.length + 2;
    new DataView(p.buffer).setUint32(4, value, true); p.set(body, 8); this.put(p, "reply", op);
  }
  next() {
    const r = this.read;
    if (r.sent < r.size) { const n = Math.min(4096, r.size - r.sent), part = flash.subarray(r.at + r.sent, r.at + r.sent + n); r.sent += n; this.put(part, "data", r.at + r.sent - n); }
    else if (r.acked >= r.size) { this.read = null; this.put(md5(flash.subarray(r.at, r.at + r.sent)), "digest", r.at); }
  }
  packet(p) {
    if (this.read) {
      if (p.length === 4) { this.read.acked = u32(p, 0); this.next(); return; }
      const r = this.read; this.read = null; this.put(md5(flash.subarray(r.at, r.at + r.sent)), "digest", r.at);
    }
    const op = p[1];
    if (p[0] !== 0 || p.length !== (p[2] | p[3] << 8) + 8) { const bad = new Uint8Array(10); bad[0] = 1; bad[1] = op; bad[8] = 0xc3; this.put(bad, "reply", op); return; }
    this.commands.push(op);
    if (op === 0x08) { for (let i = 0; i < 8; i++) this.reply(op, 0); return; }
    if (op === 0xd2) { this.reads = (this.reads || 0) + 1; this.reply(op, 0); this.read = { at: u32(p, 8), size: u32(p, 12), sent: 0, acked: 0 }; this.next(); return; }
    if (op === 0x13) { this.reply(op, 0, this.md5Reply(md5(flash.subarray(u32(p, 8), u32(p, 8) + u32(p, 12))))); return; }
    assert.fail("command 0x" + op.toString(16) + " must never be sent by a backup");
  }
}
async function connect(port) {
  const transport = new Transport(port, false);
  const loader = new ESPLoader({ transport, baudrate: 115200, romBaudrate: 115200, serialOptions: { bufferSize: RECEIVE_BUFFER }, terminal: { clean() {}, write() {}, writeLine() {} } });
  await transport.connect(115200, loader.serialOptions); transport.readLoop();
  loader.IS_STUB = true;
  return loader;
}
async function backup(faults, options = {}) {
  const port = new Reader(faults), log = [];
  let done = 0;
  const loader = await connect(port);
  const result = readSnapshot(loader, { silence: 150, quiet: 10, log: s => log.push(s), onProgress: (n, total) => { assert.ok(n > done && n <= total); done = n; }, ...options, ...(options.reconnect ? { reconnect: () => options.reconnect(port) } : {}) });
  return { port, log, loader, result };
}
const same = bytes => assert.ok(Buffer.from(bytes.buffer).equals(Buffer.from(flash.buffer)), "the image differs");
/** Damage the packet with this kind (and place) the first `times` times. */
const once = (kind, at, damage, times = 1) => { let left = times; return (f, k, a) => k === kind && (at === null || a === at) && left > 0 ? (left--, damage(f)) : f; };
const cut = (f, i) => { const r = new Uint8Array(f.length - 1); r.set(f.subarray(0, i)); r.set(f.subarray(i + 1), i); return r; };
const AT = 0x123000;

test("a clean read: the exact image, no part read twice, the port opened with room", async () => {
  const { port, log, result, loader } = await backup(); same(await result);
  assert.equal(port.reads, 256); assert.deepEqual(log, []); assert.equal(port.options[0].bufferSize, RECEIVE_BUFFER);
  assert.ok(Object.getOwnPropertyDescriptor(loader.transport, "buffer").writable, "the library has its own buffer back");
});
const escape = f => f.findIndex((b, i) => b === ESC && f[i + 1] === 0xdc);
const plain = f => { let i = 2000; while (f[i] === ESC || f[i - 1] === ESC || f[i] === END) i++; return i; };
const damages = {
  "the byte after an escape lost": [f => cut(f, escape(f) + 1), /Invalid SLIP escape/],
  "the escape itself lost": [f => cut(f, escape(f)), /Block MD5 mismatch/],
  "an ordinary byte lost": [f => cut(f, plain(f)), /packet length \(4095\)/],
  "the start lost": [f => cut(f, 0), /Invalid head of packet/],
  "the end lost": [f => cut(f, f.length - 1), /Data stopped inside a packet, after 4096 bytes/],
  "a byte changed": [f => { const r = f.slice(); r[plain(f)] ^= 1; return r; }, /Block MD5 mismatch/],
  "a packet lost": [() => new Uint8Array(0), /No data from the reader/],
  "a long gap": [f => { const r = new Uint8Array(f.length - 700); r.set(f.subarray(0, 900)); r.set(f.subarray(1600), 900); return r; }, /Invalid SLIP|packet length/],
};
for (const [name, [damage, reason]] of Object.entries(damages)) test("data: " + name, async () => {
  const { port, log, result } = await backup({ out: once("data", AT, damage) }); same(await result);
  assert.match(log[0], reason); assert.match(log[0], /7% \(0x120000\), 64 KiB/); assert.match(log.at(-1), /1 damaged part read again/);
  assert.equal(port.opened, 1);
});
test("digest lost, cut or changed", async () => {
  for (const damage of [() => new Uint8Array(0), f => cut(f, 5), f => { const r = f.slice(); r[8] = r[8] === 1 ? 2 : 1; return r; }]) {
    const { log, result } = await backup({ out: once("digest", 0x50000, damage) }); same(await result); assert.equal(log.length, 2);
  }
});
test("command and acknowledgement damaged on the way to the reader", async () => {
  for (const [length, damage] of [[4, b => cut(b, 2)], [4, b => cut(b, b.length - 1)], [4, () => new Uint8Array(0)], [24, b => cut(b, 9)], [24, b => cut(b, b.length - 1)], [24, () => new Uint8Array(0)]]) {
    let seen = 0;
    const { log, result } = await backup({ into: b => (b.length >= length + 2 && b.length <= length + 6 && ++seen === 40 ? damage(b) : b) });
    same(await result); assert.ok(seen >= 40); assert.equal(log.length, 2, length + " " + log.join("\n"));
  }
});
test("the answer to the read command and to SYNC damaged too", async () => {
  let n = 0, syncs = 0;
  const { result } = await backup({ out: (f, k, a) => k === "reply" && a === 0xd2 && ++n === 5 ? cut(f, 3) : k === "reply" && a === 8 && ++syncs <= 3 ? cut(f, 1) : f });
  same(await result); assert.ok(syncs >= 8);
});
test("a byte lost now and then, everywhere: smaller blocks get through", async () => {
  let x = 7, lost = 0;
  const { port, log, result } = await backup({ out: f => { x = Math.imul(x, 1103515245) + 12345 & 0x7fffffff; if ((x >> 8) % 90 === 0) { lost++; return cut(f, 1 + (x >> 8) % (f.length - 2)); } return f; } });
  same(await result); assert.ok(lost > 20, "lost " + lost); assert.ok(log.some(s => /32 KiB|16 KiB/.test(s)) || log.length > 20); assert.equal(port.opened, 1);
});
test("a part that always fails: stop, say where, offer nothing", async () => {
  const { port, log, result } = await backup({ out: (f, k, a) => k === "data" && a === AT ? cut(f, plain(f)) : f });
  await assert.rejects(result, e => { assert.match(e.message, /^Flash read stopped at 7% \(0x123000\): Unexpected flash read packet length \(4095\)/); assert.match(problem(e), /data was lost on the way/); return true; });
  assert.ok(log.length <= 12, log.length); assert.equal(port.opened, 1);
});
test("damage without end stops as well", async () => {
  let n = 0;
  const { result } = await backup({ out: (f, k) => k === "data" && ++n % 2 ? cut(f, plain(f)) : f });
  await assert.rejects(result, /Flash read stopped at .*(too many damaged parts|packet length)/);
});
test("the reader goes silent: connect again and go on from the last good block", async () => {
  let hung = false;
  const faults = { out: (f, k, a, r) => { if (!hung && k === "data" && a === AT) { hung = true; r.dead = true; } return f; } };
  const { port, log, result } = await backup(faults, { reconnect: async p => { await p.close(); return connect(p); } });
  // `dead` swallows commands as well; only opening the port again brings it back.
  same(await result); assert.equal(port.opened, 2); assert.ok(log.some(s => /Connecting again \(1\/2\)/.test(s))); assert.ok(port.reads < 262, "reads " + port.reads);
});
test("the reader is gone for good: an error, not a wait", async () => {
  const faults = { out: (f, k, a, r) => { if (k === "data" && a === AT) r.dead = true; return f; } };
  const { log, result } = await backup(faults, { reconnect: async () => { throw Error("Failed to open serial port."); } });
  await assert.rejects(result, e => { assert.match(e.message, /stopped at .*connection was lost/); assert.match(problem(e), /data was lost on the way/); return true; });
  assert.equal(log.filter(s => /Connecting again/.test(s)).length, 2);
});
test("the whole image is compared with the flash itself", async () => {
  const { result } = await backup({ md5Reply: () => new Uint8Array(16) });
  await assert.rejects(result, /Backup MD5 mismatch. No file downloaded/);
  const again = await backup({ out: once("reply", 0x13, f => cut(f, 12), 2) }); same(await again.result);
});
test("no stub, no read", async () => {
  await assert.rejects(readSnapshot({ IS_STUB: false, ESP_READ_FLASH: 0xd2 }), /stub unavailable/);
});
test("over WebUSB: in 64-byte transfers, a byte lost on the way", async () => {
  const lose = once("data", AT, f => cut(f, escape(f) + 1)), reader = new Reader({ out: lose }), sent = [], waiting = [];
  let most = 0;
  const serve = () => { while (sent.length && waiting.length) { const b = sent.shift(); waiting.shift()({ status: "ok", data: new DataView(b.buffer, b.byteOffset, b.length) }); } };
  reader.c = { enqueue: f => { for (let i = 0; i < f.length; i += 64) sent.push(f.subarray(i, i + 64)); serve(); } };
  const cdc = (interfaceNumber, interfaceClass, interfaceSubclass, endpoints) => ({ interfaceNumber, alternate: { interfaceClass, interfaceSubclass, endpoints } });
  const port = new EspUsbCdcPort({ vendorId: 0x303a, productId: 0x1001, opened: false,
    configuration: { interfaces: [cdc(0, 2, 2, []), cdc(1, 10, 0, [{ type: "bulk", direction: "in", endpointNumber: 1, packetSize: 64 }, { type: "bulk", direction: "out", endpointNumber: 2, packetSize: 64 }])] },
    async open() { this.opened = true; }, async close() { this.opened = false; }, async claimInterface() {},
    async controlTransferOut(s, d) { return { status: "ok", bytesWritten: d?.byteLength || 0 }; },
    transferIn(_, n) { assert.equal(n, 64); return new Promise(done => { waiting.push(done); most = Math.max(most, waiting.length); serve(); }); },
    async transferOut(_, part) { for (const b of part) reader.byte(b); return { status: "ok", bytesWritten: part.length }; } });
  const log = [], loader = await connect(port);
  same(await readSnapshot(loader, { silence: 300, quiet: 10, log: s => log.push(s) }));
  assert.equal(log.length, 2); assert.equal(most, 128); await port.close();
});
test("packets: pieces of any size, two in one piece, empty ends skipped", async () => {
  const transport = { buffer: new Uint8Array(0) }, link = new PacketLink(transport);
  const a = Uint8Array.of(END, 1, ESC, 2), b = Uint8Array.of(ESC, END), all = [...slip(a), END, ...slip(b)];
  for (const b of all) setTimeout(() => { transport.buffer = new Uint8Array([...transport.buffer, b]); }, 1);
  assert.deepEqual([...await link.read(500)], [...a]); assert.deepEqual([...await link.read(500)], [...b]);
  transport.buffer = Uint8Array.from([...slip(a), ...slip(b)]);
  assert.deepEqual([...await link.read(500)], [...a]); assert.deepEqual([...await link.read(500)], [...b]);
  await assert.rejects(link.read(20), /No data/);
});
