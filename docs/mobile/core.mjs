// Pinned, manual-install-only Atelier Preview 1. No OTA or arbitrary binaries.
export const RELEASE = Object.freeze({
  tag: "v0.5.0-atelier-preview.1",
  size: 16621589,
  sha256: "c300711800c2f1b1b793c16ab3502008fe3e59355fadf00e99b74fdf1e39be2a",
  url: "https://github.com/dochoithuvi/Monoleaf/releases/download/v0.5.0-atelier-preview.1/monoleaf-full-v0.5.0-atelier-preview.1.bin",
  flashSize: 0x1000000,
  app: {address:0x80000,size:5082400},
  fonts: {address:0xae4000,size:5201941},
  ota: {address:0xd000,size:8192}
});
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
export async function verifyFull(data) {
  if (!(data instanceof Uint8Array) || data.length!==RELEASE.size) throw Error("Sai dung lượng. Chọn đúng Full BIN Atelier Preview 1.");
  if(await sha256(data)!==RELEASE.sha256) throw Error("SHA-256 không khớp. Không thể cài file này.");
  if(data[0x2000]!==0xe9 || data[RELEASE.app.address]!==0xe9 ||
     String.fromCharCode(...data.subarray(RELEASE.fonts.address,RELEASE.fonts.address+4))!=="EFNT")
    throw Error("Sai cấu trúc firmware.");
  return data;
}
export function makePlan(data,mode) {
  if(mode==="full") return [{name:"Full firmware",address:0,data}];
  if(mode!=="keep") throw Error("Chế độ cài không hợp lệ");
  return ["app","fonts","ota"].map(name=>{
    const {address,size}=RELEASE[name];
    return {name,address,data:data.slice(address,address+size)};
  });
}
export async function checkDevice(loader,data,mode) {
  if(!loader.chip || loader.chip.CHIP_NAME!=="ESP32-S31") throw Error("Sai chip: chỉ hỗ trợ ESP32-S31. Chưa ghi dữ liệu.");
  const size=await loader.detectFlashSize();
  if(String(size).replace(/\s/g,"").toUpperCase()!=="16MB") throw Error("Flash không phải 16 MB ("+size+"). Chưa ghi dữ liệu.");
  if(mode==="keep"){
    // The existing partition table must match the release before writing app/font/OTA.
    // Compare exactly 0xC00 bytes of partition-table data (not unused sector padding).
    const expected=md5(data.subarray(0x8000,0x8c00));
    const actual=await loader.flashMd5sum(0x8000,0xc00);
    if(String(actual).toLowerCase()!==expected) throw Error("Bảng phân vùng không khớp Atelier. Không ghi; dùng máy tính để kiểm tra, không tự chuyển sang Full.");
  }
}
export async function writeVerified(loader,parts,onProgress,onVerify) {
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
    if(String(actual).toLowerCase()!==md5(part.data))throw Error("MD5 đọc lại không khớp: "+part.name);
  }
}
