#pragma once
#include <pthread.h>
#include <stdint.h>
#include <stdbool.h>
typedef int BaseType_t;
typedef unsigned TickType_t;
#define pdTRUE 1
#define pdFALSE 0
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define configMAX_PRIORITIES 25
typedef struct SimSem { pthread_mutex_t m; pthread_cond_t c; int count, max; } SimSem;
typedef SimSem* SemaphoreHandle_t;
typedef struct { SimSem s; } StaticSemaphore_t;
typedef struct SimTask { pthread_mutex_t m; pthread_cond_t c; unsigned notify; } SimTask;
typedef SimTask* TaskHandle_t;
extern __thread int sim_in_isr;
static inline int xPortInIsrContext(void){return sim_in_isr;}
static inline int xPortGetCoreID(void){return 0;}
#define portYIELD_FROM_ISR(...) do{}while(0)
