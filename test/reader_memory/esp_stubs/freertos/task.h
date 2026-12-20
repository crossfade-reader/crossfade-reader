#pragma once
// Host stand-in (test/reader_memory/PsramRoutingTest.cpp): the current task is the test's pretend task.
typedef struct PretendTask* TaskHandle_t;

extern "C" TaskHandle_t xTaskGetCurrentTaskHandle(void);
