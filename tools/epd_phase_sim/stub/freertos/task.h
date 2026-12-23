#pragma once
#include "FreeRTOS.h"
#include <sched.h>
static inline void vTaskSuspendAll(void){}
static inline BaseType_t xTaskResumeAll(void){return 0;}
void xTaskNotifyGive(TaskHandle_t t);
unsigned ulTaskNotifyTake(BaseType_t clear,TickType_t ms);
static inline void vTaskDelay(TickType_t t){(void)t;sched_yield();}
