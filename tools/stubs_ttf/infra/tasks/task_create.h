#pragma once
#include <freertos/FreeRTOS.h>
#define tskNO_AFFINITY 0x7FFFFFFF
inline BaseType_t FirmwareCreateTask(TaskFunction_t entry, const char*, uint32_t, void* argument, UBaseType_t,
                                     TaskHandle_t* handle, BaseType_t, uint32_t) {
    auto* task = new StubTask;
    task->thread = std::thread([=] {
        stub_self = task;
        entry(argument);
    });
    if (handle) {
        *handle = task;
    } else {
        task->thread.detach();
    }
    return pdPASS;
}
