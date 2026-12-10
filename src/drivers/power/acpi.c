#include <stdint.h>
#include "acpi.h"
#include "drivers/io.h"

uint32_t g_acpiCpuCount = 0;
uint8_t  g_acpiCpuIds[MAX_CPU_COUNT];
uint8_t* g_localApicAddr = 0;
uint8_t* g_ioApicAddr    = 0;

static uint16_t s_pm1a_cnt = 0;
static uint16_t s_slp_typa = 0;
static uint16_t s_slp_en   = 1 << 13;
static uint32_t s_fadtFlags = 0;
static uint16_t s_iapcBootArch = 0;
static AcpiGas  s_resetReg;
static uint8_t  s_resetValue = 0;

typedef struct {
    uint32_t signature;
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    uint8_t  oem[6];
    uint8_t  oemTableId[8];
    uint32_t oemRevision;
    uint32_t creatorId;
    uint32_t creatorRevision;
} PACKED AcpiHeader;

typedef struct {
    AcpiHeader header;
    uint32_t firmwareControl;
    uint32_t dsdt;
    uint8_t  reserved;
    uint8_t  preferredPMProfile;
    uint16_t sciInterrupt;
    uint32_t smiCommandPort;
    uint8_t  acpiEnable;
    uint8_t  acpiDisable;
    uint8_t  s4biosReq;
    uint8_t  pStateControl;
    uint32_t pm1aEventBlock;
    uint32_t pm1bEventBlock;
    uint32_t pm1aControlBlock;
    uint32_t pm1bControlBlock;
    uint32_t pm2ControlBlock;
    uint32_t pmTimerBlock;
    uint32_t gpe0Block;
    uint32_t gpe1Block;
    uint8_t  pm1EventLength;
    uint8_t  pm1ControlLength;
    uint8_t  pm2ControlLength;
    uint8_t  pmTimerLength;
    uint8_t  gpe0Length;
    uint8_t  gpe1Length;
    uint8_t  gpe1Base;
    uint8_t  cStateControl;
    uint16_t worstC2Latency;
    uint16_t worstC3Latency;
    uint16_t flushSize;
    uint16_t flushStride;
    uint8_t  dutyOffset;
    uint8_t  dutyWidth;
    uint8_t  dayAlarm;
    uint8_t  monthAlarm;
    uint8_t  century;
    uint16_t iapcBootArch;
    uint8_t  reserved2;
    uint32_t flags;
    AcpiGas  resetReg;
    uint8_t  resetValue;
} PACKED AcpiFadt;

typedef struct {
    AcpiHeader header;
    uint32_t localApicAddr;
    uint32_t flags;
} PACKED AcpiMadt;

typedef struct {
    uint8_t type;
    uint8_t length;
} PACKED ApicHeader;

typedef struct {
    ApicHeader header;
    uint8_t acpiProcessorId;
    uint8_t apicId;
    uint32_t flags;
} PACKED ApicLocalApic;

typedef struct {
    ApicHeader header;
    uint8_t  ioApicId;
    uint8_t  reserved;
    uint32_t ioApicAddress;
    uint32_t globalSystemInterruptBase;
} PACKED ApicIoApic;

#define APIC_TYPE_LOCAL_APIC         0
#define APIC_TYPE_IO_APIC            1

static void parse_fadt(AcpiFadt* fadt) {
    s_pm1a_cnt = (uint16_t)fadt->pm1aControlBlock;
    s_slp_typa = 5 << 10;
    s_iapcBootArch = fadt->iapcBootArch;
    
    if (fadt->header.length >= 129) {
        s_fadtFlags = fadt->flags;
        s_resetReg = fadt->resetReg;
        s_resetValue = fadt->resetValue;
    }
}

static void parse_madt(AcpiMadt* madt) {
    g_localApicAddr = (uint8_t*)(uintptr_t)madt->localApicAddr;

    uint8_t* p   = (uint8_t*)(madt + 1);
    uint8_t* end = (uint8_t*)madt + madt->header.length;

    while (p < end) {
        ApicHeader* header = (ApicHeader*)p;
        uint8_t type   = header->type;
        uint8_t length = header->length;

        if (type == APIC_TYPE_LOCAL_APIC) {
            ApicLocalApic* s = (ApicLocalApic*)p;
            if (g_acpiCpuCount < MAX_CPU_COUNT) {
                g_acpiCpuIds[g_acpiCpuCount++] = s->apicId;
            }
        } else if (type == APIC_TYPE_IO_APIC) {
            ApicIoApic* s = (ApicIoApic*)p;
            g_ioApicAddr = (uint8_t*)(uintptr_t)s->ioApicAddress;
        }

        p += length;
    }
}

static void parse_dt(AcpiHeader* header) {
    uint32_t sig = header->signature;
    if (sig == 0x50434146) parse_fadt((AcpiFadt*)header);
    else if (sig == 0x43495041) parse_madt((AcpiMadt*)header);
}

static void parse_sdt(AcpiHeader* sdt, int entry_size) {
    uint8_t* p   = (uint8_t*)(sdt + 1);
    uint8_t* end = (uint8_t*)sdt + sdt->length;
    while (p + entry_size <= end) {
        uint64_t addr = (entry_size == 8)
            ? *(uint64_t*)p
            : *(uint32_t*)p;
        parse_dt((AcpiHeader*)(uintptr_t)addr);
        p += entry_size;
    }
}

static int parse_rsdp(uint8_t* p) {
    uint8_t sum = 0;
    for (int i = 0; i < 20; i++) sum += p[i];
    if (sum) return 0;

    uint8_t revision = p[15];
    if (revision == 0) {
        uint32_t rsdt_addr = *(uint32_t*)(p + 16);
        parse_sdt((AcpiHeader*)(uintptr_t)rsdt_addr, 4);
    } else if (revision == 2) {
        uint64_t xsdt_addr = *(uint64_t*)(p + 24);
        if (xsdt_addr)
            parse_sdt((AcpiHeader*)(uintptr_t)xsdt_addr, 8);
        else {
            uint32_t rsdt_addr = *(uint32_t*)(p + 16);
            parse_sdt((AcpiHeader*)(uintptr_t)rsdt_addr, 4);
        }
    }
    return 1;
}

static int acpi_scan_for_rsdp(uint8_t* start, uint8_t* end) {
    uint8_t* p = start;
    while (p < end) {
        uint64_t sig = *(uint64_t*)p;
        if (sig == 0x2052545020445352) {
            if (parse_rsdp(p)) return 1;
        }
        p += 16;
    }
    return 0;
}

void acpi_init() {
    uint16_t ebda_seg = *(uint16_t*)0x40E;
    if (ebda_seg) {
        uint8_t* ebda_start = (uint8_t*)((uint32_t)ebda_seg << 4);
        uint8_t* ebda_end   = ebda_start + 1024;
        if (acpi_scan_for_rsdp(ebda_start, ebda_end)) return;
    }

    acpi_scan_for_rsdp((uint8_t*)0x000e0000, (uint8_t*)0x000fffff);
}

void acpi_shutdown() {
    if (s_pm1a_cnt) {
        port_word_out(s_pm1a_cnt, s_slp_typa | s_slp_en);
    }
    port_word_out(0x604, 0x2000);
    port_word_out(0x4004, 0x3400);
}

void acpi_reboot() {
    port_byte_out(0xCF9, 0x06);
    for (volatile int i = 0; i < 5000000; i++);
    if (s_iapcBootArch & (1 << 1)) {
        port_byte_out(0x64, 0xFE);
        for (volatile int i = 0; i < 5000000; i++);
    }  
    if (s_fadtFlags & (1 << 10)) {
        if (s_resetReg.addressSpace == 1) {
            port_byte_out((uint16_t)s_resetReg.address, s_resetValue);
        } else if (s_resetReg.addressSpace == 0) {
            volatile uint8_t* mmio = (volatile uint8_t*)(uintptr_t)s_resetReg.address;
            *mmio = s_resetValue;
        } else if (s_resetReg.addressSpace == 2) {
            uint32_t bus = (s_resetReg.address >> 16) & 0xFF;
            uint32_t slot = (s_resetReg.address >> 11) & 0x1F;
            uint32_t func = (s_resetReg.address >> 8) & 0x07;
            uint32_t reg = s_resetReg.address & 0xFF;
            uint32_t pci_addr = (1 << 31) | (bus << 16) | (slot << 11) | (func << 8) | (reg & 0xFC);
            port_dword_out(0xCF8, pci_addr);
            port_byte_out(0xCFC + (reg & 3), s_resetValue);
        }
        for (volatile int i = 0; i < 1000000; i++);
    }
}
