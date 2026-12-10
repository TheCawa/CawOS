#include "drivers/ata.h"
#include "drivers/io.h"
#include "drivers/screen.h"

#define ATA_PRIMARY_IO      0x1F0
#define ATA_SECONDARY_IO    0x170

#define ATA_PRIMARY_CTRL    0x3F6
#define ATA_SECONDARY_CTRL  0x376

#define ATA_REG_DATA        0x00
#define ATA_REG_ERROR       0x01
#define ATA_REG_SECCOUNT    0x02
#define ATA_REG_LBA_LO      0x03
#define ATA_REG_LBA_MID     0x04
#define ATA_REG_LBA_HI      0x05
#define ATA_REG_DRIVE       0x06
#define ATA_REG_STATUS      0x07
#define ATA_REG_COMMAND     0x07
#define ATA_REG_ALTSTATUS   0x00

#define ATA_SR_BSY          0x80
#define ATA_SR_DRDY         0x40
#define ATA_SR_DF           0x20
#define ATA_SR_DRQ          0x08
#define ATA_SR_CORR         0x04
#define ATA_SR_IDX          0x02
#define ATA_SR_ERR          0x01

#define ATA_CMD_READ_PIO    0x20
#define ATA_CMD_WRITE_PIO   0x30
#define ATA_CMD_CACHE_FLUSH 0xE7
#define ATA_CMD_IDENTIFY    0xEC

static uint16_t ata_get_ctrl_base(uint16_t io_base) {
    return (io_base == ATA_PRIMARY_IO) ? ATA_PRIMARY_CTRL : ATA_SECONDARY_CTRL;
}

static int ata_wait_busy(uint16_t io_base) {
    uint16_t ctrl_base = ata_get_ctrl_base(io_base);
    uint32_t timeout = 10000000;
    while ((port_byte_in(ctrl_base + ATA_REG_ALTSTATUS) & ATA_SR_BSY) && timeout--)
        ;
    return timeout > 0 ? 1 : 0;
}

static void ata_select_drive(uint8_t dev_id, uint32_t lba) {
    uint16_t io_base = (dev_id < 2) ? ATA_PRIMARY_IO : ATA_SECONDARY_IO;
    uint16_t ctrl_base = ata_get_ctrl_base(io_base);
    uint8_t slave = (dev_id % 2);
    uint8_t drive_head = 0xE0 | (slave << 4) | ((lba >> 24) & 0x0F);
    
    port_byte_out(io_base + ATA_REG_DRIVE, drive_head);
    
    for(int i = 0; i < 4; i++) {
        port_byte_in(ctrl_base + ATA_REG_ALTSTATUS);
    }
}

static ata_status_t ata_begin_command(uint8_t dev_id, uint32_t lba, uint8_t count,
                                      uint8_t command, uint16_t* io_base,
                                      uint16_t* ctrl_base) {
    *io_base = (dev_id < 2) ? ATA_PRIMARY_IO : ATA_SECONDARY_IO;
    *ctrl_base = ata_get_ctrl_base(*io_base);

    if (!ata_wait_busy(*io_base)) return ATA_ERR_TIMEOUT;
    ata_select_drive(dev_id, lba);

    port_byte_out(*io_base + ATA_REG_SECCOUNT, count);
    port_byte_out(*io_base + ATA_REG_LBA_LO, (uint8_t)(lba));
    port_byte_out(*io_base + ATA_REG_LBA_MID, (uint8_t)(lba >> 8));
    port_byte_out(*io_base + ATA_REG_LBA_HI, (uint8_t)(lba >> 16));
    port_byte_out(*io_base + ATA_REG_COMMAND, command);
    return ATA_OK;
}

static ata_status_t ata_wait_drq(uint16_t ctrl_base) {
    uint32_t timeout = 100000;
    while (timeout--) {
        uint8_t status = port_byte_in(ctrl_base + ATA_REG_ALTSTATUS);
        if (status & ATA_SR_ERR) return ATA_ERR_DEVICE;
        if (status & ATA_SR_DRQ) return ATA_OK;
    }
    return ATA_ERR_TIMEOUT;
}

ata_status_t ata_identify(uint8_t dev_id, uint32_t* sectors, uint8_t* lba48) {
    uint16_t io_base = (dev_id < 2) ? ATA_PRIMARY_IO : ATA_SECONDARY_IO;
    uint16_t ctrl_base = ata_get_ctrl_base(io_base);
    uint8_t slave = (dev_id % 2);
    uint16_t ident[256];

    if (sectors) *sectors = 0;
    if (lba48) *lba48 = 0;

    /* Select the drive and wait 400 ns. */
    port_byte_out(io_base + ATA_REG_DRIVE, 0xA0 | (slave << 4));
    for (int i = 0; i < 4; i++) {
        (void)port_byte_in(ctrl_base + ATA_REG_ALTSTATUS);
    }

    port_byte_out(io_base + ATA_REG_SECCOUNT, 0);
    port_byte_out(io_base + ATA_REG_LBA_LO, 0);
    port_byte_out(io_base + ATA_REG_LBA_MID, 0);
    port_byte_out(io_base + ATA_REG_LBA_HI, 0);
    port_byte_out(io_base + ATA_REG_COMMAND, ATA_CMD_IDENTIFY);

    uint8_t status = port_byte_in(io_base + ATA_REG_STATUS);
    if (status == 0 || status == 0xFF) return ATA_ERR_DEVICE;  /* no drive */
    if (!ata_wait_busy(io_base)) return ATA_ERR_TIMEOUT;

    /* Non-zero LBA mid/high means ATAPI, not a plain ATA disk. */
    if (port_byte_in(io_base + ATA_REG_LBA_MID) != 0 ||
        port_byte_in(io_base + ATA_REG_LBA_HI) != 0) {
        return ATA_ERR_DEVICE;
    }
    if (ata_wait_drq(ctrl_base) != ATA_OK) return ATA_ERR_TIMEOUT;

    for (int i = 0; i < 256; i++) {
        ident[i] = port_word_in(io_base + ATA_REG_DATA);
    }

    uint32_t total = (uint32_t)ident[60] | ((uint32_t)ident[61] << 16);
    uint8_t has48 = (ident[83] & 0x0400) ? 1 : 0;
    if (lba48) *lba48 = has48;

    /* Some controllers/emulators leave the LBA capacity empty and only fill
       the "current capacity" words (57/58). */
    if (total == 0) {
        total = (uint32_t)ident[57] | ((uint32_t)ident[58] << 16);
    }

    /* Fall back to LBA48 capacity when the 28-bit field is empty. */
    if (total == 0 && has48) {
        uint32_t lo = (uint32_t)ident[100] | ((uint32_t)ident[101] << 16);
        uint32_t hi = (uint32_t)ident[102] | ((uint32_t)ident[103] << 16);
        total = (hi != 0) ? 0xFFFFFFFFu : lo;
    }

    /* Last resort: CHS geometry reported by IDENTIFY (words 1/3/6). */
    if (total == 0) {
        uint32_t cyl = ident[1];
        uint32_t heads = ident[3];
        uint32_t spt = ident[6];
        if (cyl > 0 && heads > 0 && heads < 256 && spt > 0 && spt < 256) {
            total = cyl * heads * spt;
        }
    }

    if (sectors) *sectors = total;
    return (total > 0) ? ATA_OK : ATA_ERR_DEVICE;
}

ata_status_t ata_read_sectors(uint8_t dev_id, uint32_t lba, uint8_t count, uint8_t* buffer) {
    uint16_t sectors = (count == 0) ? 256 : count;
    uint16_t io_base, ctrl_base;
    ata_status_t status = ata_begin_command(dev_id, lba, count, ATA_CMD_READ_PIO,
                                            &io_base, &ctrl_base);
    if (status != ATA_OK) return status;

    for (int s = 0; s < sectors; s++) {
        status = ata_wait_drq(ctrl_base);
        if (status != ATA_OK) return status;

        for (int i = 0; i < 256; i++) {
            uint16_t data = port_word_in(io_base + ATA_REG_DATA);
            *buffer++ = (uint8_t)(data & 0xFF);
            *buffer++ = (uint8_t)((data >> 8) & 0xFF);
        }
        (void)port_byte_in(io_base + ATA_REG_STATUS);
    }
    return ATA_OK;
}

ata_status_t ata_write_sectors(uint8_t dev_id, uint32_t lba, uint8_t count, const uint8_t* buffer) {
    uint16_t sectors = (count == 0) ? 256 : count;
    uint16_t io_base, ctrl_base;
    ata_status_t status = ata_begin_command(dev_id, lba, count, ATA_CMD_WRITE_PIO,
                                            &io_base, &ctrl_base);
    if (status != ATA_OK) return status;

    for (int s = 0; s < sectors; s++) {
        status = ata_wait_drq(ctrl_base);
        if (status != ATA_OK) return status;

        for (int i = 0; i < 256; i++) {
            uint16_t data = *buffer++;
            data |= (*buffer++ << 8);
            port_word_out(io_base + ATA_REG_DATA, data);
        }
        (void)port_byte_in(io_base + ATA_REG_STATUS); 
    }

    // Сброс кэша
    if (!ata_wait_busy(io_base)) return ATA_ERR_TIMEOUT;
    uint8_t st = port_byte_in(io_base + ATA_REG_STATUS);
    if (st & (ATA_SR_ERR | ATA_SR_DF)) return ATA_ERR_DEVICE;
    port_byte_out(io_base + ATA_REG_COMMAND, ATA_CMD_CACHE_FLUSH);
    ata_wait_busy(io_base);
    return ATA_OK;

}