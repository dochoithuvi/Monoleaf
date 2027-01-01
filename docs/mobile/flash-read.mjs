// Reads the whole flash in blocks, each with its own MD5, and reads a block again when it arrives damaged.
//
// Why blocks. The flash stub of the ESP32-S31 in the bundled esptool-js 0.7.1 (read from its machine code):
// - It sends one packet of 4096 bytes and waits for a 4-byte acknowledgement before the next one, then the
//   MD5 of everything it sent. An acknowledgement that arrives damaged is dropped, and it goes on waiting.
// - On USB Serial/JTAG it waits about 50 ms for the computer to take a byte. After that it drops the byte
//   and goes on without a word. So a computer, a tab or a hub that pauses for a moment loses data silently.
// - A complete packet of any other length ends the read: it sends the MD5 so far, goes back to waiting for
//   commands and then treats that packet as one. A SYNC command is therefore the way out of a broken read:
//   it is answered eight times, and it changes nothing in the reader.
// - A damaged command never reaches the flash: the length inside must match the length of the packet.
import { BACKUP_BYTES, md5 } from "./core.mjs?v=2.7.3";

export const BLOCK = 0x10000;
const PACKET = 4096, RETRIES = 5, REPEATS = 100, RECONNECTS = 2;
const END = 0xc0, ESC = 0xdb, SYNC = 0x08;
/** Room for a whole packet on its way, every byte escaped, while the page is busy. */
export const RECEIVE_BUFFER = 0x10000;

const hex = n => "0x" + n.toString(16).padStart(6, "0");
const words = (...values) => {
  const bytes = new Uint8Array(values.length * 4), view = new DataView(bytes.buffer);
  values.forEach((v, i) => view.setUint32(i * 4, v, true));
  return bytes;
};
const within = (promise, ms, text) => {
  let timer;
  return Promise.race([promise, new Promise((_, no) => { timer = setTimeout(() => no(Error(text)), ms); })]).finally(() => clearTimeout(timer));
};

/** Packets from the bundled Transport, without a copy and a timer for every byte. */
export class PacketLink {
  constructor(transport) {
    this.transport = transport;
    this.packet = new Uint8Array(PACKET);
    this.wake = null;
    let held = transport.buffer;
    Object.defineProperty(transport, "buffer", { configurable: true, enumerable: true, get: () => held, set: v => { held = v; if (v.length) this.wake?.(); } });
  }
  release() {
    const held = this.transport.buffer;
    delete this.transport.buffer;
    this.transport.buffer = held;
  }
  /** What has arrived; null after `ms` of silence. */
  async take(ms) {
    if (!this.transport.buffer.length) {
      let timer;
      await new Promise(done => { this.wake = done; timer = setTimeout(done, ms); });
      clearTimeout(timer); this.wake = null;
    }
    const bytes = this.transport.buffer;
    if (!bytes.length) return null;
    this.transport.buffer = new Uint8Array(0);
    return bytes;
  }
  /** One packet. The result is overwritten by the next one. */
  async read(ms) {
    let length = -1, escaped = false; // -1: before the packet starts
    for (;;) {
      const bytes = await this.take(ms);
      if (!bytes) throw Error(length < 0 ? "No data from the reader" : "Data stopped inside a packet, after " + length + " bytes");
      for (let i = 0; i < bytes.length; i++) {
        let b = bytes[i];
        if (length < 0) {
          if (b !== END) throw Error("Invalid head of packet (0x" + b.toString(16) + ")");
          length = 0;
          continue;
        }
        if (b === END) {
          if (escaped) throw Error("Invalid SLIP escape (0xdb, 0xc0)");
          if (!length) continue; // the end of a packet whose start was lost; this is the next start
          if (i + 1 < bytes.length) this.transport.buffer = bytes.subarray(i + 1);
          return this.packet.subarray(0, length);
        }
        if (escaped) {
          if (b !== 0xdc && b !== 0xdd) throw Error("Invalid SLIP escape (0xdb, 0x" + b.toString(16) + ")");
          b = b === 0xdc ? END : ESC;
          escaped = false;
        } else if (b === ESC) { escaped = true; continue; }
        if (length === PACKET) throw Error("Packet too long");
        this.packet[length++] = b;
      }
    }
  }
  /** Throw away what still arrives, until nothing came for `quiet` ms. */
  async drain(quiet, limit = 5000) {
    const until = Date.now() + limit;
    while (await this.take(quiet)) if (Date.now() > until) return false;
    return true;
  }
  send(bytes) { return within(this.transport.write(bytes), 5000, "The reader does not take data"); }
  async sendRaw(bytes) {
    const writer = this.transport.device.writable.getWriter();
    try { await within(writer.write(bytes), 5000, "The reader does not take data"); } finally { writer.releaseLock(); }
  }
}

/** Bring the stub back to waiting for commands, wherever the read broke off. */
async function recover(link, silence, quiet) {
  const sync = new Uint8Array(44).fill(0x55);
  sync.set([0, SYNC, 36, 0, 0, 0, 0, 0, 7, 7, 18, 32]);
  for (let attempt = 0; attempt < 4; attempt++) {
    try {
      if (!await link.drain(quiet)) continue;
      // When the end of an earlier packet was lost, the stub takes ends for starts. One more mark turns it round.
      if (attempt) await link.sendRaw(Uint8Array.of(END));
      await link.send(sync);
      for (let n = 0; n < 12; n++) {
        const reply = await link.read(silence);
        if (reply.length === 10 && reply[0] === 1 && reply[1] === SYNC) return link.drain(quiet);
      }
    } catch (_) { /* damaged or no answer: once more */ }
  }
  return false;
}

async function readBlock(loader, link, out, at, size, silence, onPacket) {
  const status = await loader.checkCommand("read flash", loader.ESP_READ_FLASH, words(at, size, PACKET, 4));
  if (status !== 0) throw Error("Flash read command failed");
  for (let got = 0; got < size;) {
    const packet = await link.read(silence);
    if (packet.length !== PACKET) throw Error("Unexpected flash read packet length (" + packet.length + ")");
    out.set(packet, at + got);
    got += PACKET;
    await link.send(words(got));
    onPacket(at + got);
  }
  const digest = await link.read(silence);
  if (digest.length !== 16) throw Error("Missing flash read digest");
  const sent = Array.from(digest, b => b.toString(16).padStart(2, "0")).join("");
  if (sent !== md5(out.subarray(at, at + size))) throw Error("Block MD5 mismatch");
}

/**
 * The 16 MiB of the flash, or an error; never data that did not pass.
 * `reconnect` opens the port anew and returns a loader with a running stub.
 */
export async function readSnapshot(loader, { onProgress = () => {}, onVerify = () => {}, log = () => {}, reconnect = null, silence = 3000, quiet = 200 } = {}) {
  if (loader.IS_STUB !== true || loader.ESP_READ_FLASH !== 0xd2) throw Error("Flash read stub unavailable.");
  const data = new Uint8Array(BACKUP_BYTES);
  let link = new PacketLink(loader.transport);
  let at = 0, size = BLOCK, failed = 0, repeats = 0, reconnects = 0, shown = 0;
  const progress = done => { if (done > shown) { shown = done; onProgress(done, BACKUP_BYTES, repeats); } };
  // Back to a stub that answers; false when there is no way.
  const restore = async () => {
    if (await recover(link, silence, quiet)) return true;
    while (reconnect && reconnects < RECONNECTS) {
      reconnects++;
      log("Flash read: the reader does not answer. Connecting again (" + reconnects + "/" + RECONNECTS + ")");
      link.release();
      try {
        loader = await reconnect();
        link = new PacketLink(loader.transport);
        if (loader.IS_STUB === true) return true;
      } catch (e) { log("Flash read: " + (e?.message || e)); link = new PacketLink(link.transport); }
    }
    return false;
  };
  try {
    while (at < BACKUP_BYTES) {
      const n = Math.min(size, BACKUP_BYTES - at);
      try {
        await readBlock(loader, link, data, at, n, silence, progress);
        at += n; failed = 0; size = Math.min(BLOCK, size * 2);
      } catch (e) {
        const where = Math.floor(at / BACKUP_BYTES * 100) + "% (" + hex(at) + ")", reason = e?.message || String(e);
        const stop = why => Error("Flash read stopped at " + where + ": " + why, { cause: e });
        failed++; repeats++;
        log("Flash read: " + where + ", " + n / 1024 + " KiB: " + reason + " [" + failed + "/" + (RETRIES + 1) + "]");
        if (failed > RETRIES) throw stop(reason);
        if (repeats > REPEATS) throw stop("too many damaged parts. " + reason);
        size = Math.max(PACKET, n >> 1); // less to lose the next time
        if (!await restore()) throw stop("the connection was lost. " + reason);
      }
    }
    // Every block passed. Now the whole, as the reader itself sees it.
    onVerify();
    const expected = md5(data);
    for (let attempt = 1; ; attempt++) {
      let actual;
      try { actual = String(await loader.flashMd5sum(0, BACKUP_BYTES)).toLowerCase(); }
      catch (e) {
        log("Flash read: MD5 of the whole flash: " + (e?.message || e));
        if (attempt === 3 || !await restore()) throw Error("Flash read stopped while checking: " + (e?.message || e), { cause: e });
        continue;
      }
      if (actual !== expected) throw Error("Backup MD5 mismatch. No file downloaded.");
      break;
    }
    if (repeats) log("Flash read: " + repeats + " damaged part" + (repeats > 1 ? "s" : "") + " read again");
    return data;
  } finally { link.release(); }
}
