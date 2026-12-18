#include <cstring>
#include "business/bluetooth/bluetooth_control.h"
#include "ui/apps/settings/bluetooth/bluetooth_screen.h"
#include "ui/apps/settings/settings_common.h"
#include "ui/common/runtime/page_lifecycle.h"

namespace {
UiPageLifecycle page;
BluetoothControlSnapshot control;
lv_obj_t *root=nullptr,*output=nullptr,*status=nullptr,*scan=nullptr,*local=nullptr,*devices=nullptr;
BtMode shown_mode=BtMode::kNone;
ConnState shown_state=ConnState::kIdle;
unsigned shown_devices=~0U;
bool shown_busy=false, first=true;

void SetText(lv_obj_t* label,const char* text){
    if(label && std::strcmp(lv_label_get_text(label),text)!=0)lv_label_set_text(label,text);
}
void Enable(lv_obj_t* row,bool enabled){
    if(!row)return;
    if(enabled)lv_obj_remove_state(row,LV_STATE_DISABLED);
    else lv_obj_add_state(row,LV_STATE_DISABLED);
}
void Poll(){
    if(!root)return;
    const auto mode=BluetoothCurrentMode();
    const auto connection=BluetoothConnectionState();
    const bool busy=BluetoothCommandsBusy();
    const bool changed=BluetoothReadControl(control);
    if(!first&&!changed&&mode==shown_mode&&connection==shown_state&&busy==shown_busy)return;
    const char* current=mode==BtMode::kMode1?"Built-in speaker":mode==BtMode::kMode2?
        (connection==ConnState::kConnected?"Bluetooth connected":"Bluetooth audio"):"Not ready";
    SetText(output,current);
    const char* message=busy?"Switching audio output…":connection==ConnState::kScanning?"Searching for audio devices…":
        connection==ConnState::kConnecting?"Connecting…":connection==ConnState::kConnected?"Connected. Audio plays on your device.":
        control.status[0]?control.status:"Put your speaker or headphones in pairing mode, then tap Scan.";
    SetText(status,message);
    Enable(scan,!busy&&connection==ConnState::kIdle);
    Enable(local,!busy&&mode!=BtMode::kMode1);
    const bool show_devices=mode==BtMode::kMode2&&connection==ConnState::kIdle;
    if(first||shown_devices!=control.devices_revision||mode!=shown_mode||connection!=shown_state||busy!=shown_busy){
        lv_obj_clean(devices);
        if(show_devices){
            for(size_t i=0;i<control.devices.size();++i){
                const auto& device=control.devices[i];
                auto* row=SettingsCreateListRow(devices,device.name[0]?device.name:device.address,"",[](lv_event_t* e){
                    const auto index=static_cast<size_t>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
                    if(index<control.devices.size()&&BluetoothConnectionState()==ConnState::kIdle&&!BluetoothCommandsBusy())
                        BluetoothConnectDevice(control.devices[index].address);
                },static_cast<int>(i));
                Enable(row,!busy&&connection==ConnState::kIdle);
            }
        }
        lv_obj_set_flag(devices,LV_OBJ_FLAG_HIDDEN,!show_devices||control.devices.empty());
    }
    shown_mode=mode;shown_state=connection;shown_busy=busy;shown_devices=control.devices_revision;first=false;
}
}
void BluetoothScreen::BuildInto(lv_obj_t* parent){
    root=parent;control={};first=true;
    auto* section=SettingsCreateSection(parent,"Audio output");
    auto* group=SettingsCreateListGroup(section);
    auto* row=SettingsCreateListRow(group,"Current output","Not ready",nullptr,0,false);
    output=lv_obj_get_child(row,1);
    scan=SettingsCreateListRow(group,"Scan for speakers / headphones","",[](lv_event_t*){
        if(!BluetoothCommandsBusy())BluetoothScanDevices();
    });
    local=SettingsCreateListRow(group,"Use built-in speaker","",[](lv_event_t*){
        if(!BluetoothCommandsBusy())Bluetooth_send_mode_command(BtMode::kMode1);
    });
    status=SettingsCreateSectionHint(section,"Put your speaker or headphones in pairing mode, then tap Scan.");
    auto* nearby=SettingsCreateSection(parent,"Nearby audio devices");
    devices=SettingsCreateListGroup(nearby);
    page.Bind(parent,{Poll,nullptr,BluetoothScreen::OnDeactivated,350},true);
    Poll();
}
void BluetoothScreen::ResetUi(){
    page.Unbind();root=output=status=scan=local=devices=nullptr;control={};first=true;
}
void BluetoothScreen::OnActivated(){
    BluetoothStartControl();first=true;Poll();
}
void BluetoothScreen::OnDeactivated(){
    page.Unbind();Bluetooth_release_page_audio_power();
}
bool BluetoothScreen::DismissOverlay(){return false;}
