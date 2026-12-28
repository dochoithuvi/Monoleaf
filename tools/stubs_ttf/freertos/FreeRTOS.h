#pragma once
// FreeRTOS on threads, as far as ttf_runtime.cc needs it.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>
using TickType_t = uint32_t;
using BaseType_t = int;
using UBaseType_t = unsigned;
using TaskFunction_t = void (*)(void*);
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY UINT32_MAX
#define tskIDLE_PRIORITY 0
#define pdMS_TO_TICKS(ms) (static_cast<TickType_t>(ms))
struct StubQueue {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<std::vector<uint8_t>> items;
    size_t capacity = 1, size = 0;
};
using QueueHandle_t = StubQueue*;
using SemaphoreHandle_t = StubQueue*;
struct StubTask {
    std::thread thread;
    std::atomic<bool> deleted{false};
    std::atomic<StubQueue*> waits_on{nullptr};
};
using TaskHandle_t = StubTask*;
inline thread_local StubTask* stub_self = nullptr;
inline TaskHandle_t xTaskGetCurrentTaskHandle() {
    static thread_local StubTask other;
    return stub_self ? stub_self : &other;
}
template <typename Ready>
inline bool StubWait(StubQueue& q, std::unique_lock<std::mutex>& lock, TickType_t ticks, Ready ready) {
    if (ticks == portMAX_DELAY) {
        q.changed.wait(lock, ready);
        return true;
    }
    return q.changed.wait_for(lock, std::chrono::milliseconds(ticks), ready);
}
inline QueueHandle_t xQueueCreate(size_t count, size_t size) {
    auto* q = new StubQueue;
    q->capacity = count;
    q->size = size;
    return q;
}
inline void vQueueDelete(QueueHandle_t q) { delete q; }
inline BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t ticks) {
    std::unique_lock<std::mutex> lock(q->mutex);
    if (!StubWait(*q, lock, ticks, [&] { return q->items.size() < q->capacity; })) return pdFALSE;
    const auto* bytes = static_cast<const uint8_t*>(item);
    q->items.emplace_back(bytes, bytes + q->size);
    q->changed.notify_all();
    return pdTRUE;
}
inline BaseType_t xQueueReceive(QueueHandle_t q, void* item, TickType_t ticks) {
    std::unique_lock<std::mutex> lock(q->mutex);
    if (stub_self) stub_self->waits_on.store(q);
    const bool any = StubWait(*q, lock, ticks, [&] {
        return !q->items.empty() || (stub_self && stub_self->deleted.load());
    });
    if (!any || q->items.empty()) return pdFALSE;
    if (q->size) std::memcpy(item, q->items.front().data(), q->size);
    q->items.pop_front();
    q->changed.notify_all();
    return pdTRUE;
}
inline SemaphoreHandle_t xSemaphoreCreateBinary() { return xQueueCreate(1, 0); }
inline void vSemaphoreDelete(SemaphoreHandle_t s) { delete s; }
inline BaseType_t xSemaphoreGive(SemaphoreHandle_t s) {
    const uint8_t none = 0;
    return xQueueSend(s, &none, 0);
}
inline BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks) { return xQueueReceive(s, nullptr, ticks); }
inline void vTaskDelay(TickType_t ticks) { std::this_thread::sleep_for(std::chrono::milliseconds(ticks)); }
// A FreeRTOS task can be deleted while it waits for its queue; a thread is woken there and ends by itself.
inline void vTaskDeleteWithCaps(TaskHandle_t task) {
    if (!task) return;
    task->deleted.store(true);
    while (!task->waits_on.load()) std::this_thread::yield();
    {
        std::lock_guard<std::mutex> lock(task->waits_on.load()->mutex);
        task->waits_on.load()->changed.notify_all();
    }
    task->thread.join();
    delete task;
}
