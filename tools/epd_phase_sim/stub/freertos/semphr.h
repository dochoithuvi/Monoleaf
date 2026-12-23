#pragma once
#include "FreeRTOS.h"
SemaphoreHandle_t sim_sem(int initial,int max);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s,TickType_t ms);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
#define xSemaphoreGiveFromISR(s,w) xSemaphoreGive(s)
#define xSemaphoreCreateBinary() sim_sem(0,1)
#define xSemaphoreCreateMutexStatic(st) sim_sem(1,1)
