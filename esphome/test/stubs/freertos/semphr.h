#pragma once
// Single-threaded host stand-ins.
#include <cstdint>
typedef void *SemaphoreHandle_t;
typedef uint32_t TickType_t;
#define pdTRUE 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t) (ms))
inline SemaphoreHandle_t xSemaphoreCreateMutex() { static int m; return &m; }
inline SemaphoreHandle_t xSemaphoreCreateRecursiveMutex() { static int m; return &m; }
inline int xSemaphoreTake(SemaphoreHandle_t, TickType_t) { return pdTRUE; }
inline int xSemaphoreGive(SemaphoreHandle_t) { return pdTRUE; }
inline int xSemaphoreTakeRecursive(SemaphoreHandle_t, TickType_t) { return pdTRUE; }
inline int xSemaphoreGiveRecursive(SemaphoreHandle_t) { return pdTRUE; }
