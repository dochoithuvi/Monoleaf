#pragma once
#include <string>
#include <lvgl.h>
lv_obj_t* MonoleafAudiobooks_Create();
lv_obj_t* MonoleafAudioPlayer_CreateForPath(const std::string& path);
