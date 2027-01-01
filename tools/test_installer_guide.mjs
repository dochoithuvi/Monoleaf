import assert from "node:assert/strict";
import { missing,problem,READER_USB } from "../docs/mobile/guide.mjs";
const all={usb:true,firmware:true,release:true,unofficial:false,confirm:true,clean:true};
assert.equal(READER_USB,0x303a);
assert.equal(missing(all),"");
assert.match(missing({...all,firmware:false,release:false,confirm:false}),/Download & verify.*then tick the confirmation/);
assert.match(missing({...all,release:false}),/source of the file/);
assert.equal(missing({...all,release:false,unofficial:true}),"");
assert.match(missing({...all,clean:false}),/erase all flash/);
assert.match(missing({...all,usb:false}),/Chrome or Edge/);
const err=(name,message)=>Object.assign(new Error(message),{name});
const none=err("NotFoundError","Failed to execute 'requestPort' on 'Serial': No port selected by the user.");
assert.match(problem(none,{mac:true}),/macOS asks/);assert.doesNotMatch(problem(none),/macOS/);
assert.match(problem(err("NetworkError","Failed to execute 'open' on 'SerialPort': Failed to open serial port.")),/Something else is using/);
assert.match(problem(err("InvalidStateError","The port is already open.")),/Something else is using/);
assert.match(problem(err("NetworkError","The device has been lost.")),/did not answer.*BOOT button/);
assert.match(problem(err("Error","Failed to connect with the device"),{manualBoot:true}),/Leave BOOT mode/);
assert.match(problem(err("Error","Partition table mismatch. No data written; full installation is not selected automatically.")),/Choose Full install/);
assert.match(problem(err("Error","Wrong chip: ESP32-S31 required. No data written.")),/not a Metalio/);
// Data lost during a backup is not a reader that does not answer: no BOOT button for it.
for(const text of ["Flash read stopped at 37% (0x5f0000): Invalid SLIP escape (0xdb, 0x0)","Flash read stopped at 37% (0x5f0000): Invalid head of packet (0x12)","Flash read stopped while checking: No serial data received.","Backup MD5 mismatch. No file downloaded."]){
  assert.match(problem(err("Error",text)),/lost on the way.*without a hub.*Copy log/);assert.doesNotMatch(problem(err("Error",text)),/BOOT/);
}
assert.match(problem(err("Error","Invalid head of packet (0x12): Possible serial noise or corruption.")),/BOOT button/);
assert.equal(problem(err("Error","Something new")),"");
console.log("PASS what the installer says before it can start, and when it cannot");
