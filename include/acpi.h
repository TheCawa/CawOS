#ifndef ACPI_H
#define ACPI_H

#include <stdint.h>

#define MAX_CPU_COUNT 256
#define PACKED __attribute__((packed))

extern uint32_t g_acpiCpuCount;
extern uint8_t  g_acpiCpuIds[MAX_CPU_COUNT];
extern uint8_t* g_localApicAddr;
extern uint8_t* g_ioApicAddr;

typedef struct {
    uint8_t  addressSpace;
    uint8_t  bitWidth;
    uint8_t  bitOffset;
    uint8_t  accessSize;
    uint64_t address;
} __attribute__((packed)) AcpiGas;

void acpi_init();
void acpi_shutdown();
void acpi_reboot();

#endif