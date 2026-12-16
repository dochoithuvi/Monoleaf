// Universal installer for Metalio 4 Plus, with release SHA-256 and image integrity checks.
export function md5(bytes) {
  const K = new Uint32Array(64), S = [7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21];
  for (let i = 0; i < 64; i++) K[i] = Math.floor(Math.abs(Math.sin(i + 1)) * 4294967296) >>> 0;
  const n = bytes.length, total = ((n + 8) >>> 6 << 6) + 64;
  const buf = new Uint8Array(total); buf.set(bytes); buf[n] = 0x80;
  const dv = new DataView(buf.buffer);
  dv.setUint32(total - 8, (n * 8) >>> 0, true); dv.setUint32(total - 4, Math.floor(n / 536870912), true);
  let a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe, d0 = 0x10325476;
  const M = new Uint32Array(16);
  for (let off = 0; off < total; off += 64) {
    for (let i = 0; i < 16; i++) M[i] = dv.getUint32(off + i * 4, true);
    let A = a0, B = b0, C = c0, D = d0;
    for (let i = 0; i < 64; i++) {
      let F, g;
      if (i < 16) { F = (B & C) | (~B & D); g = i; }
      else if (i < 32) { F = (D & B) | (~D & C); g = (5 * i + 1) % 16; }
      else if (i < 48) { F = B ^ C ^ D; g = (3 * i + 5) % 16; }
      else { F = C ^ (B | ~D); g = (7 * i) % 16; }
      F = (F + A + K[i] + M[g]) >>> 0;
      A = D; D = C; C = B;
      B = (B + ((F << S[i]) | (F >>> (32 - S[i])))) >>> 0;
    }
    a0 = (a0 + A) >>> 0; b0 = (b0 + B) >>> 0; c0 = (c0 + C) >>> 0; d0 = (d0 + D) >>> 0;
  }
  return [a0, b0, c0, d0].map(v => [0, 8, 16, 24].map(s => ((v >>> s) & 255).toString(16).padStart(2, "0")).join("")).join("");
}


export async function sha256(data) {
  return Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256",data)),b=>b.toString(16).padStart(2,"0")).join("");
}
const FLASH=0x1000000;
const u32=(d,i)=>new DataView(d.buffer,d.byteOffset,d.byteLength).getUint32(i,true);
const u16=(d,i)=>new DataView(d.buffer,d.byteOffset,d.byteLength).getUint16(i,true);
const ascii=(d,i,n)=>new TextDecoder().decode(d.subarray(i,i+n)).split("\0")[0];
export function releaseCatalog(releases){
  return releases.filter(r=>!r.draft&&r.published_at).flatMap(r=>(r.assets||[]).filter(a=>
    /^monoleaf-full-[a-zA-Z0-9._-]+\.bin$/.test(a.name)&&a.state==="uploaded"&&a.size>=0x80000&&a.size<=FLASH&&
    /^sha256:[a-f0-9]{64}$/.test(a.digest||"")&&
    a.browser_download_url==="https://github.com/dochoithuvi/Monoleaf/releases/download/"+r.tag_name+"/"+a.name
  ).map(a=>({tag:r.tag_name,name:a.name,size:a.size,sha256:a.digest.slice(7),url:a.browser_download_url,published:r.published_at,prerelease:r.prerelease}))).sort((a,b)=>b.published.localeCompare(a.published));
}
export function partitions(data){
  if(data.length<0x80000||data.length>FLASH)throw Error("A Metalio 4 Plus Full BIN (up to 16 MiB) is required, not a standalone app BIN.");
  const result=[];let found=false;
  for(let p=0x8000;p<0x8c00;p+=32){
    const magic=u16(data,p);
    if(magic===0xebeb){
      if(md5(data.subarray(0x8000,p))!==Array.from(data.subarray(p+16,p+32),b=>b.toString(16).padStart(2,"0")).join(""))throw Error("Partition table MD5 mismatch.");
      found=true;break;
    }
    if(magic!==0x50aa)throw Error("Invalid partition table.");
    const offset=u32(data,p+4),size=u32(data,p+8),name=ascii(data,p+12,16);
    if(!size||offset<0x9000||offset%4096||size%4096||offset+size>FLASH||result.some(x=>x.name===name||offset<x.offset+x.size&&x.offset<offset+size))throw Error("Partitions overlap or exceed flash capacity.");
    result.push({name,offset,size,type:data[p+2],subtype:data[p+3]});
  }
  if(!found)throw Error("Missing partition table checksum.");
  const get=n=>result.find(x=>x.name===n);
  for(const [name,offset,size,type,subtype] of [["nvs",0x9000,0x4000,1,2],["otadata",0xd000,0x2000,1,0],["ota_0",0x80000,0x500000,0,16],["ota_1",0x580000,0x500000,0,17]]){
    const p=get(name);
    if(!p||p.offset!==offset||p.size!==size||p.type!==type||p.subtype!==subtype)throw Error("Incorrect Metalio 4 Plus layout: "+name);
  }
  return result;
}
async function validateImage(data,offset,limit,app=false){
  if(offset+24>data.length||data[offset]!==0xe9||u16(data,offset+12)!==32)throw Error("Not an ESP32-S31 image at 0x"+offset.toString(16));
  const count=data[offset+1];if(count<1||count>16)throw Error("Invalid segment count.");
  let cursor=offset+24,checksum=0xef;
  for(let i=0;i<count;i++){
    if(cursor+8>limit)throw Error("Invalid segment header.");
    const len=u32(data,cursor+4);cursor+=8;
    if(len>limit-cursor)throw Error("Segment out of bounds.");
    for(let j=0;j<len;j++)checksum^=data[cursor+j];
    cursor+=len;
  }
  const end=offset+Math.ceil((cursor-offset+1)/16)*16;
  if(end>limit||data[end-1]!==checksum)throw Error("ESP image checksum mismatch.");
  if(data[offset+23]===1){
    if(end+32>limit||await sha256(data.subarray(offset,end))!==Array.from(data.subarray(end,end+32),b=>b.toString(16).padStart(2,"0")).join(""))throw Error("ESP image internal SHA-256 mismatch.");
  }else if(app)throw Error("App is missing its internal SHA-256.");
  if(app){
    if(u32(data,offset+32)!==0xabcd5432||ascii(data,offset+80,32)!=="Metalio-E-Ink4-Plus")throw Error("Metalio 4 Plus application not recognized.");
    return ascii(data,offset+48,32);
  }
}
export async function verifyFull(data,expected=null){
  if(!(data instanceof Uint8Array)||data.length<0x80000||data.length>FLASH)throw Error("Invalid file size: choose a Full BIN (up to 16 MiB), not an app/font BIN or ZIP.");
  const hash=await sha256(data);
  if(expected&&(data.length!==expected.size||hash!==expected.sha256))throw Error("SHA-256 or size does not match the release.");
  const table=partitions(data);
  await validateImage(data,0x2000,0x8000);
  const version=await validateImage(data,0x80000,Math.min(data.length,0x580000),true);
  const resources=table.find(p=>p.name==="resources"),fonts=table.find(p=>p.name==="font_data");
  const keep=!!expected&&resources?.offset===0xa80000&&resources.size===0x64000&&fonts?.offset===0xae4000&&fonts.size===0x500000&&
    data.length>fonts.offset+32&&ascii(data,fonts.offset,4)==="EFNT";
  if(!resources||resources.offset+resources.size>data.length||!fonts||fonts.offset+32>data.length||ascii(data,fonts.offset,4)!=="EFNT")throw Error("Full BIN is missing resources or fontpack.");
  // For a manual image with no trusted release digest, check the glyph index and
  // every payload extent; a valid app header alone cannot establish completeness.
  if(!expected){
    const off=fonts.offset,limit=Math.min(data.length,off+fonts.size);
    const count=u32(data,off+8),view=new DataView(data.buffer,data.byteOffset,data.byteLength);
    const index=Number(view.getBigUint64(off+12,true)),payload=Number(view.getBigUint64(off+20,true));
    if(u16(data,off+4)!==1||count<1||count>300000||index!==32||payload!==index+count*16||off+payload>limit)throw Error("Invalid fontpack.");
    for(let i=0;i<count;i++){
      const e=off+index+i*16,pos=u32(data,e+8),size=u16(data,e+12);
      if(pos<payload||off+pos+size>limit)throw Error("Truncated fontpack or glyph out of bounds.");
    }
    // A bundled resource table, when present, must be complete too.
    const rs=off+0x400000;
    if(rs+4<=limit&&ascii(data,rs,4)==="MLRS"){
      if(rs+8>limit)throw Error("Missing font resource table.");
      const n=u16(data,rs+6);
      if(u16(data,rs+4)!==1||n>128||rs+8+n*64>limit)throw Error("Invalid font resource table.");
      for(let i=0;i<n;i++){
        const p=rs+8+i*64,start=u32(data,p+56),size=u32(data,p+60);
        if(start<8+n*64||rs+start+size>limit)throw Error("Truncated font resource file.");
      }
    }
  }
  return {data,hash,version,release:expected,keep,table};
}
export function makePlan(fw,mode){
  if(mode==="full"||mode==="clean")return [{name:"Full firmware",address:0,data:fw.data}];
  if(mode!=="keep"||!fw.keep)throw Error("This image supports full installation only.");
  // Include resource partition too: fonts and resources may change between releases.
  return ["ota_0","resources","font_data","otadata"].map(name=>{
    const p=fw.table.find(x=>x.name===name);
    const data=new Uint8Array(p.size);data.fill(255);
    data.set(fw.data.subarray(p.offset,p.offset+p.size));
    return {name,address:p.offset,data};
  });
}
export async function checkDevice(loader,fw,mode){
  if(loader.chip?.CHIP_NAME!=="ESP32-S31")throw Error("Wrong chip: ESP32-S31 required. No data written.");
  const size=await loader.detectFlashSize();
  if(String(size).replace(/\s/g,"").toUpperCase()!=="16MB")throw Error("Flash is not 16 MB ("+size+"). No data written.");
  if(mode==="clean"&&(loader.IS_STUB!==true||typeof loader.eraseFlash!=="function"))throw Error("No flash stub with full-erase support. No data erased or written.");
  if(mode==="keep"){
    if(!fw.keep)throw Error("This image supports full installation only.");
    const expected=md5(fw.data.subarray(0x8000,0x8c00));
    const actual=await loader.flashMd5sum(0x8000,0xc00);
    if(String(actual).toLowerCase()!==expected)throw Error("Partition table mismatch. No data written; full installation is not selected automatically.");
  }
}
export async function writeVerified(loader,parts,onProgress,onVerify,{clean=false,onErase=()=>{}}={}) {
  if(clean){
    if(parts.length!==1||parts[0].address!==0||!(parts[0].data instanceof Uint8Array)||parts[0].data.length<0x80000||parts[0].data.length>FLASH)throw Error("Clean install requires a Full BIN at address 0.");
    if(loader.IS_STUB!==true||typeof loader.eraseFlash!=="function")throw Error("Flash stub does not support full erase.");
    const blank=md5(new Uint8Array(FLASH).fill(255));
    onErase("erase");
    await loader.eraseFlash();
    onErase("verify");
    if(String(await loader.flashMd5sum(0,FLASH)).toLowerCase()!==blank)throw Error("Flash is not blank: MD5 of the full 16 MiB does not match. Writing stopped.");
    onErase("done");
  }
  const total=parts.reduce((n,p)=>n+p.data.length,0);
  const starts=parts.map((_,i)=>parts.slice(0,i).reduce((n,p)=>n+p.data.length,0));
  await loader.writeFlash({
    fileArray:parts.map(({address,data})=>({address,data})),
    flashMode:"keep",flashFreq:"keep",flashSize:"keep",
    eraseAll:false,compress:true,
    reportProgress:(i,done,size)=>onProgress(Math.min(99,Math.floor(100*(starts[i]+done/Math.max(size,1)*parts[i].data.length)/total)),parts[i].name),
    calculateMD5Hash:data=>{onVerify();return md5(data);}
  });
  // Verify the complete set independently, not just the last block.
  for(const part of parts){
    const actual=await loader.flashMd5sum(part.address,part.data.length);
    if(String(actual).toLowerCase()!==md5(part.data))throw Error("Readback MD5 mismatch: "+part.name);
  }
}

/** Raw flash snapshot, independent of the release installer and its font/layout rules. */
export const BACKUP_BYTES = FLASH;

export async function checkSnapshotDevice(loader) {
  await checkDevice(loader, null, "full");
  if (loader.IS_STUB !== true || loader.secureDownloadMode) {
    throw Error("A supported flash stub and normal download mode are required.");
  }
  // Security info is cached from ROM chip identification by this pinned loader.
  // Refuse protected devices rather than attempting a raw restore to encrypted flash.
  const info = await loader.getSecurityInfo();
  if (!Number.isInteger(info?.flags) || !Number.isInteger(info?.flashCryptCnt))
    throw Error("Could not determine flash protection status.");
  let count = info.flashCryptCnt, ones = 0;
  while (count > 0) { ones += count & 1; count >>>= 1; }
  if ((info.flags & 5) || ones % 2) throw Error("Secure boot, secure download or flash encryption is enabled. Raw backup/restore is not supported.");
}

export async function validateSnapshot(data) {
  if (!(data instanceof Uint8Array) || data.length !== BACKUP_BYTES)
    throw Error("Choose a complete 16 MiB (16,777,216 bytes) .bin backup.");
  const table = partitions(data);
  await validateImage(data, 0x2000, 0x8000);
  // Unlike release images, snapshots can have an active OTA slot other than ota_0.
  const apps = [];
  for (const p of table.filter(p => p.name === "ota_0" || p.name === "ota_1")) {
    try { apps.push(await validateImage(data, p.offset, p.offset + p.size, true)); }
    catch (_) { /* An unused or stale OTA slot need not contain a valid image. */ }
  }
  if (!apps.length) throw Error("No valid Metalio 4 Plus application found in either OTA slot.");
  return { data, hash: await sha256(data), apps };
}

// esptool-js 0.7.1 readFlash() repeatedly reallocates the entire result and
// leaves the trailing digest unread. Use its pinned SLIP transport and stub
// command directly, with a bounded window and a single preallocated buffer.
// https://docs.espressif.com/projects/esptool/en/latest/esp32/advanced-topics/serial-protocol.html#reading-flash
export async function readSnapshot(loader, onProgress = () => {}) {
  const chunk = 4096, window = 4, data = new Uint8Array(BACKUP_BYTES);
  const words = (...values) => {
    const bytes = new Uint8Array(values.length * 4), view = new DataView(bytes.buffer);
    values.forEach((v, i) => view.setUint32(i * 4, v, true));
    return bytes;
  };
  if (loader.IS_STUB !== true || loader.ESP_READ_FLASH !== 0xd2)
    throw Error("Flash read stub unavailable.");
  const result = await loader.checkCommand("read full flash", loader.ESP_READ_FLASH, words(0, BACKUP_BYTES, chunk, window));
  if (result !== 0) throw Error("Flash read command failed.");
  let received = 0;
  while (received < BACKUP_BYTES) {
    const packet = await loader.transport.read(30000);
    if (!(packet instanceof Uint8Array) || packet.length !== Math.min(chunk, BACKUP_BYTES - received))
      throw Error("Unexpected flash read packet length.");
    data.set(packet, received);
    received += packet.length;
    await loader.transport.write(words(received));
    onProgress(received, BACKUP_BYTES);
  }
  const digest = await loader.transport.read(30000);
  if (!(digest instanceof Uint8Array) || digest.length !== 16)
    throw Error("Missing flash read digest.");
  const actual = Array.from(digest, b => b.toString(16).padStart(2, "0")).join("");
  if (actual !== md5(data)) throw Error("Backup MD5 mismatch. No file downloaded.");
  return data;
}

export async function restoreSnapshot(loader, data, onProgress, onVerify, onWrite = () => {}) {
  // Repeat all validation at the write boundary. Never turn a rejected
  // restore into an ordinary firmware install or a separate chip erase.
  await validateSnapshot(data);
  await checkSnapshotDevice(loader);
  onWrite();
  await writeVerified(loader, [{ name: "16 MiB backup", address: 0, data }], onProgress, onVerify);
}
