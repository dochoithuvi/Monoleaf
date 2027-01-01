// What the page says when an installation cannot start. Plain functions, tested by tools/test_installer_guide.mjs.
export const READER_USB=0x303a; // Espressif: "USB JTAG/serial debug unit"

/** What is still to do before Install can be pressed; "" when nothing is. */
export function missing({usb,firmware,release,unofficial,confirm,clean}){
  if(!usb)return "This browser cannot install. Open this page in Chrome or Edge on a computer.";
  const todo=[];
  if(!firmware)todo.push("press Download & verify firmware (step 1)");
  else if(!release&&!unofficial)todo.push("confirm the source of the file (step 1)");
  if(!clean)todo.push("agree to erase all flash (step 2)");
  if(!confirm)todo.push("tick the confirmation (step 2)");
  return todo.length?"Before you can install: "+todo.join(", then ")+".":"";
}

const BOOT="Unplug the cable, hold the orange BOOT button, plug the cable in again and then let go. Tick \"Device is already in BOOT mode\" under Advanced connection, and try again.";

/** What to try after a failure before anything was written; "" when the message itself says all. */
export function problem(error,{mac=false,manualBoot=false}={}){
  const name=error?.name||"",text=String(error?.message||error||"");
  if(name==="NotFoundError")
    return "No reader was chosen. If the list was empty: turn the reader on and close USB Transfer, "+
      (mac?"choose Allow if macOS asks about the accessory, unplug and plug in again, ":"unplug and plug in again, ")+
      "then try another USB-C data cable or another port of the computer, without a hub. Still empty? "+BOOT;
  if(/flash read stopped|backup md5 mismatch/i.test(text))
    return "The reader answered, but data was lost on the way to this computer, also after several tries. Keep this tab in front and the computer awake until the backup is done. Plug the cable into the computer itself, without a hub or dock, and try another port, another USB-C data cable or another computer. Chrome on an Android phone works too. If it still fails, press Copy log and send us the text.";
  if(/partition table mismatch/i.test(text))
    return "This reader has another layout, as it can have with other firmware. Choose Full install in step 2, tick the confirmation and press Install again. Settings, Wi-Fi passwords and reading progress stored in the reader can be erased; the microSD card is not touched.";
  if(name==="InvalidStateError"||/failed to open|already open|access denied|unable to claim/i.test(text))
    return "Something else is using the reader. Close other tabs with this page and programs such as Arduino or a serial monitor, unplug the cable, plug it in again and try once more.";
  if(/wrong chip|not 16 MB/i.test(text))
    return "This is not a Metalio E-Ink 4 Plus (470-global), or another device was chosen. Unplug other USB devices and try again.";
  if(name==="NetworkError"||/failed to connect|timeout|timed out|device has been lost|no serial data|invalid head|disconnected/i.test(text))
    return "The reader was found but did not answer. "+(manualBoot?"Leave BOOT mode: unplug the cable, hold Power for 20\u201325 seconds, plug in again and untick \"Device is already in BOOT mode\". If that does not help, use another cable.":BOOT);
  return "";
}
