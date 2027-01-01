// Minimal CDC-ACM SerialPort-compatible transport for Espressif 303a:1001.
// Uses only control interface 0 and CDC data interface 1, never JTAG interface 2.
export class EspUsbCdcPort {
  constructor(device,log=()=>{}){
    if(device.vendorId!==0x303a||device.productId!==0x1001)throw Error("Only Espressif USB JTAG/Serial 303a:1001 is supported.");
    this.device=device;this.log=log;this.readable=null;this.writable=null;
    this.generation=0;this.dtr=false;this.rts=false;this.claimed=[];
  }
  getInfo(){return {usbVendorId:this.device.vendorId,usbProductId:this.device.productId};}
  async control(request,value,data){
    const r=await this.device.controlTransferOut({requestType:"class",recipient:"interface",request,value,index:0},data);
    if(r.status!=="ok")throw Error("CDC control 0x"+request.toString(16)+": "+r.status);
    if(data && r.bytesWritten!==data.byteLength)throw Error("CDC control write truncated");
  }
  async setBaudRate(rate){
    const data=new Uint8Array(7);
    new DataView(data.buffer).setUint32(0,rate,true);data[6]=8;
    await this.control(0x20,0,data);
  }
  async setSignals(s){
    if(s.dataTerminalReady!==undefined)this.dtr=!!s.dataTerminalReady;
    if(s.requestToSend!==undefined)this.rts=!!s.requestToSend;
    if(s.dataTerminalReady!==undefined||s.requestToSend!==undefined)await this.control(0x22,(this.dtr?1:0)|(this.rts?2:0));
    if(s.break===true)await this.control(0x23,0xffff);
    // The loader does not use BREAK; false/default does not issue unnecessary control transfers.
  }
  async open(options={}){
    if(this.device.opened)await this.close();
    this.dtr=false;this.rts=false;this.claimed=[];
    try{
      await this.device.open();
      if(!this.device.configuration)await this.device.selectConfiguration(1);
      const conf=this.device.configuration;
      const ctrl=conf.interfaces.find(i=>i.interfaceNumber===0);
      const data=conf.interfaces.find(i=>i.interfaceNumber===1);
      if(ctrl?.alternate?.interfaceClass!==2||ctrl.alternate.interfaceSubclass!==2||data?.alternate?.interfaceClass!==10)throw Error("CDC-ACM interface 0/1 not found.");
      const input=data.alternate.endpoints.find(e=>e.type==="bulk"&&e.direction==="in");
      const output=data.alternate.endpoints.find(e=>e.type==="bulk"&&e.direction==="out");
      if(!input||!output||!input.packetSize)throw Error("Missing CDC bulk endpoint.");
      for(const i of [0,1]){await this.device.claimInterface(i);this.claimed.push(i);this.log("Claim interface "+i+" PASS");}
      this.log("CDC bulk IN="+input.endpointNumber+" OUT="+output.endpointNumber+" packet="+input.packetSize);
      await this.setBaudRate(options.baudRate||115200);
      await this.setSignals({dataTerminalReady:false,requestToSend:false});
      const g=++this.generation,device=this.device;
      let cancelled=false;
      // The reader drops a byte that is not fetched within about 50 ms. With a receive buffer asked for,
      // transfers wait ahead for a whole packet, so a busy page does not lose any. Each is still one USB
      // packet: a larger transfer would only end at a short one, which need not come.
      const ahead=Math.min(128,Math.max(1,Math.floor((options.bufferSize||0)/input.packetSize))),waiting=[];
      if(ahead>1)this.log("CDC transfers waiting ahead: "+ahead);
      this.readable=new ReadableStream({
        pull:async controller=>{
          try{
            while(!cancelled&&g===this.generation&&device.opened){
              while(waiting.length<ahead){
                const t=device.transferIn(input.endpointNumber,input.packetSize);
                t.catch(()=>{});waiting.push(t); // a failure is reported in its turn
              }
              const r=await waiting.shift();
              if(cancelled||g!==this.generation)return;
              if(r.status!=="ok")throw Error("USB IN: "+r.status);
              if(r.data?.byteLength){
                controller.enqueue(new Uint8Array(r.data.buffer,r.data.byteOffset,r.data.byteLength).slice());
                return;
              }
            }
          }catch(e){if(!cancelled&&g===this.generation)controller.error(e);}
        },
        cancel:()=>{cancelled=true;}
      },{highWaterMark:0});
      this.writable=new WritableStream({
        write:async chunk=>{
          if(g!==this.generation||!device.opened)throw Error("USB disconnected.");
          const bytes=chunk instanceof Uint8Array?chunk:new Uint8Array(chunk);
          // Limit each USB transaction; a SLIP frame can span many transfers.
          for(let offset=0;offset<bytes.length;offset+=4096){
            const part=bytes.subarray(offset,offset+4096);
            const r=await device.transferOut(output.endpointNumber,part);
            if(r.status!=="ok"||r.bytesWritten!==part.length)throw Error("USB OUT failed or short write: "+r.status);
          }
        }
      });
    }catch(e){await this.close().catch(()=>{});throw e;}
  }
  async close(){
    ++this.generation;
    const readable=this.readable,writable=this.writable;
    this.readable=null;this.writable=null;
    if(readable&&!readable.locked)await readable.cancel().catch(()=>{});
    if(writable&&!writable.locked)await writable.abort().catch(()=>{});
    // Closing the device cancels any pending transferIn; no additional DTR/RTS
    // transitions here, as these could unexpectedly reset or enter boot mode.
    try{if(this.device.opened)await this.device.close();}
    finally{this.claimed=[];}
  }
}
