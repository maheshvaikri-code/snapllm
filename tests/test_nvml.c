/* Stands in for the library of the NVIDIA driver: two cards, one of them a GeForce RTX 3090 */
#include <string.h>

#ifdef _WIN32
#define API __declspec(dllexport)
#else
#define API __attribute__((visibility("default")))
#endif

typedef struct { unsigned long long total, free, used; } Memory;
static int cards[2], running;

API int nvmlInit_v2(void) { running++; return 0; }
API int nvmlShutdown(void) { running--; return 0; }
API int nvmlDeviceGetCount_v2(unsigned int* count) { *count = 2; return running != 1; }
API int nvmlDeviceGetHandleByIndex_v2(unsigned int index, void** device) {
    if (running != 1 || index > 1) return 2;
    *device = &cards[index];
    return 0;
}
API int nvmlDeviceGetName(void* device, char* name, unsigned int length) {
    const char* text = device == &cards[1] ? "NVIDIA GeForce RTX 3090" : "NVIDIA T400";
    if (strlen(text) >= length) return 7;
    strcpy(name, text);
    return 0;
}
API int nvmlDeviceGetMemoryInfo(void* device, Memory* memory) {
    if (device != &cards[1]) return 2;
    memory->total = 24ULL << 30;
    memory->free = memory->total;
    memory->used = 0;
    return 0;
}
API int nvmlDeviceGetMemoryBusWidth(void* device, unsigned int* bits) { *bits = 384; return device != &cards[1]; }
API int nvmlDeviceGetMaxClockInfo(void* device, int clock, unsigned int* megahertz) { *megahertz = 9751; return device != &cards[1] || clock != 2; }
