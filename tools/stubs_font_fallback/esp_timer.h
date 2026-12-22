#pragma once
#include <cstdint>
typedef int esp_err_t;
#define ESP_OK 0
typedef struct esp_timer* esp_timer_handle_t;
typedef void (*esp_timer_cb_t)(void*);
struct esp_timer_create_args_t { esp_timer_cb_t callback = nullptr; void* arg = nullptr; int dispatch_method = 0; const char* name = nullptr; bool skip_unhandled_events = false; };
int64_t esp_timer_get_time();
esp_err_t esp_timer_create(const esp_timer_create_args_t* args, esp_timer_handle_t* out);
esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t us);
