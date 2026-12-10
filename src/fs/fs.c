#include "fs.h"
#include "libc/memory.h"
#include "libc/number.h"
#include "libc/string.h"
#include "drivers/screen.h"
#include "drivers/io.h"
#include "kernel/idt.h"
#include "drivers/ata.h"
#include "kernel/memory.h"
#include "libc/logger.h"

file_t fs[MAX_FILES];
uint16_t cawfat[CAWFAT_ENTRIES];
char current_dir[32];
int fs_use_ata = 0;
static uint8_t* fs_io_buf = NULL;
static uint16_t cawfat_disk[CAWFAT_ENTRIES];
extern void thunk_init(uint8_t drive);

static void fs_write_sector(uint32_t lba, uint8_t* buf) {
    if (fs_use_ata) {
        ata_write_sectors(0, lba, 1, buf);
    } else {
        bios_write_sector(lba, buf);
        pic_init();
        idt_reload();
        while (port_byte_in(0x64) & 1) port_byte_in(0x60);
        __asm__ volatile("sti");
    }
}

static void fs_read_sector(uint32_t lba, uint8_t* buf) {
    if (fs_use_ata) {
        ata_read_sectors(0, lba, 1, buf);
    } else {
        bios_read_sector(lba, buf);
        pic_init();
        idt_reload();
        while (port_byte_in(0x64) & 1) {
            port_byte_in(0x60);
        }
        __asm__ volatile("sti");
    }
}

/* boot.asm stores the BIOS drive number it booted from here. */
#define BOOTINFO_DRIVE_ADDR 0x0600

static uint8_t fs_boot_drive() {
    return *(volatile uint8_t*)BOOTINFO_DRIVE_ADDR;
}

static int find_free_cluster() {
    for (int i = 1; i < MAX_CLUSTERS; i++) {
        if (cawfat[i] == CLUSTER_EMPTY) {
            return i;
        }
    }
    return -1;
}

static void free_cluster_chain(uint16_t start_cluster) {
    if (start_cluster == CLUSTER_EOF || start_cluster == 0) return;
    uint16_t current = start_cluster;
    uint32_t steps = 0;
    while (current != CLUSTER_EOF && current != 0 && current < MAX_CLUSTERS) {
        if (++steps > MAX_CLUSTERS) break;
        uint16_t next = cawfat[current];
        cawfat[current] = CLUSTER_EMPTY;
        current = next;
    }
}

static int is_valid_filename(const char* name) {
    if (name == NULL || name[0] == '\0') return 0;
    if (strlen(name) >= 32) return 0;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return 0;

    for (int i = 0; name[i] != '\0'; i++) {
        char c = name[i];
        if (c == '/') return 0;
        if ((unsigned char)c < 0x20) return 0;
    }

    return 1;
}

void fs_flush() {
    if (!fs_io_buf) return;

    /* Write only table sectors that actually changed. */
    int table_bytes = (int)sizeof(file_t) * MAX_FILES;
    for (int i = 0; i < FS_TABLE_SECTORS; i++) {
        int off = i * 512;
        int len = table_bytes - off;
        if (len <= 0) break;
        if (len > 512) len = 512;

        uint8_t* src = ((uint8_t*)fs) + off;
        uint8_t* dst = fs_io_buf + off;
        if (memcmp(src, dst, len) == 0) continue;

        memcpy(dst, src, len);
        if (fs_use_ata) {
            ata_write_sectors(0, FS_TABLE_LBA + i, 1, dst);
        } else {
            fs_write_sector(FS_TABLE_LBA + i, dst);
        }
    }

    /* Same for CawFAT: skip unchanged sectors. */
    int fat_bytes = (int)MAX_CLUSTERS * 2;
    for (int i = 0; i < CAWFAT_SECTORS; i++) {
        int off = i * 512;
        int len = fat_bytes - off;
        if (len <= 0) break;
        if (len > 512) len = 512;

        uint8_t* src = ((uint8_t*)cawfat) + off;
        uint8_t* dst = ((uint8_t*)cawfat_disk) + off;
        if (memcmp(src, dst, len) == 0) continue;

        memcpy(dst, src, len);
        if (fs_use_ata) {
            ata_write_sectors(0, CAWFAT_LBA + i, 1, dst);
        } else {
            fs_write_sector(CAWFAT_LBA + i, dst);
        }
    }
}

void fs_init() {
    memset(current_dir, 0, 32);
    current_dir[0] = '/';
    uint8_t status = port_byte_in(0x1F7);
    if (status != 0xFF && status != 0x00) {
        fs_use_ata = 1;
    } else {
        fs_use_ata = 0;
        thunk_init(fs_boot_drive() ? fs_boot_drive() : 0x80);
    }

    /* The volume is exactly the size of the built image: MAX_CLUSTERS comes
       from the image geometry in scripts/build_img.py. */
    LOG_INFO("VFS", "Disk layout: %u clusters (%u KB)", MAX_CLUSTERS,
             MAX_CLUSTERS * (CLUSTER_SIZE / 1024));

    fs_io_buf = (uint8_t*)malloc(512 * FS_TABLE_SECTORS);
    if (!fs_io_buf) {
        LOG_ERROR("VFS", "Failed to allocate FS I/O buffer");
        return;
    }
    memset(fs_io_buf, 0, 512 * FS_TABLE_SECTORS);
    if (fs_use_ata) {
        for (int i = 0; i < FS_TABLE_SECTORS; i++) {
            ata_read_sectors(0, FS_TABLE_LBA + i, 1, fs_io_buf + i * 512);
        }
        for (int i = 0; i < CAWFAT_SECTORS && i * 512 < (int)sizeof(cawfat); i++) {
            ata_read_sectors(0, CAWFAT_LBA + i, 1, ((uint8_t*)cawfat) + i * 512);
        }
    } else {
        for (int i = 0; i < FS_TABLE_SECTORS; i++) {
            fs_read_sector(FS_TABLE_LBA + i, fs_io_buf + i * 512);
        }
        for (int i = 0; i < CAWFAT_SECTORS && i * 512 < (int)sizeof(cawfat); i++) {
            fs_read_sector(CAWFAT_LBA + i, ((uint8_t*)cawfat) + i * 512);
        }
    }
    memset(cawfat_disk, 0, sizeof(cawfat_disk));
    memcpy(cawfat_disk, cawfat, sizeof(cawfat));
    memcpy(fs, fs_io_buf, sizeof(file_t) * MAX_FILES);
    for (int i = 0; i < MAX_CLUSTERS; i++) {
        if (cawfat[i] != CLUSTER_EMPTY && cawfat[i] != CLUSTER_EOF &&
            cawfat[i] >= MAX_CLUSTERS) {
            cawfat[i] = CLUSTER_EOF;
        }
    }

    int entries = 0;
    for (int i = 0; i < MAX_FILES; i++) {
        if (fs[i].exists) entries++;
    }
    if (entries == 0) {
        LOG_WARN("VFS", "Filesystem mounted (%s) but empty",
                 fs_use_ata ? "ATA" : "BIOS");
    } else {
        LOG_INFO("VFS", "Filesystem mounted (%s), %d entries",
                 fs_use_ata ? "ATA" : "BIOS", entries);
    }
}

int fs_exists(char* name) {
    for (int i = 0; i < MAX_FILES; i++) {
        if (fs[i].exists && strcmp(fs[i].name, name) == 0 &&
            strcmp(fs[i].dir, current_dir) == 0) {
            return 1;
        }
    }
    return 0;
}

uint32_t fs_get_size(char* name) {
    for (int i = 0; i < MAX_FILES; i++) {
        if (fs[i].exists && strcmp(fs[i].name, name) == 0 &&
            strcmp(fs[i].dir, current_dir) == 0) {
            return fs[i].size_bytes;
        }
    }
    return 0;
}

static int fs_create_entry(char* name, int* row, int is_dir) {
    if (!is_valid_filename(name)) {
        print_line_scroll(is_dir ? "Error: Invalid directory name!"
                                 : "Error: Invalid file name!", 0, row, 0x0C);
        return 0;
    }
    if (strlen(name) >= 32) {
        print_line_scroll("Error: Name too long!", 0, row, 0x0C);
        return 0;
    }
    if (fs_exists(name)) return 0;

    for (int i = 0; i < MAX_FILES; i++) {
        if (!fs[i].exists) {
            memset(&fs[i], 0, sizeof(file_t));
            strcpy(fs[i].name, name);
            strcpy(fs[i].dir, current_dir);
            fs[i].first_cluster = CLUSTER_EOF;
            fs[i].size_bytes = 0;
            fs[i].exists = 1;
            fs[i].is_dir = is_dir;
            fs_flush();
            return 1;
        }
    }
    return 0;
}

int fs_create(char* name, int* row) {
    return fs_create_entry(name, row, 0);
}

int fs_mkdir(char* name, int* row) {
    return fs_create_entry(name, row, 1);
}

int fs_cd(char* path, int* row) {
    if (strcmp(path, "/") == 0) {
        memset(current_dir, 0, 32);
        current_dir[0] = '/';
        return 1;
    }
    if (strcmp(path, "..") == 0) {
        if (strcmp(current_dir, "/") == 0) return 1;
        int len = strlen(current_dir);
        int last_slash_idx = -1;
        for (int i = len - 1; i >= 0; i--) {
            if (current_dir[i] == '/') { last_slash_idx = i; break; }
        }
        if (last_slash_idx <= 0) {
            memset(current_dir, 0, 32);
            current_dir[0] = '/';
        } else {
            current_dir[last_slash_idx] = '\0';
        }
        return 1;
    }

    if (strlen(current_dir) + strlen(path) + 2 > 32) {
        print_line_scroll("Error: Path too long!", 0, row, 0x0C);
        return 0;
    }

    for (int i = 0; i < MAX_FILES; i++) {
        if (fs[i].exists && fs[i].is_dir &&
            strcmp(fs[i].name, path) == 0 &&
            strcmp(fs[i].dir, current_dir) == 0) {
            
            char new_dir[32];
            memset(new_dir, 0, 32);
            if (strcmp(current_dir, "/") == 0) {
                new_dir[0] = '/';
                strcpy(new_dir + 1, path);
            } else {
                strcpy(new_dir, current_dir);
                int len = strlen(new_dir);
                new_dir[len] = '/';
                strcpy(new_dir + len + 1, path);
            }
            strcpy(current_dir, new_dir);
            return 1;
        }
    }
    print_line_scroll("Error: Directory not found.", 0, row, 0x0C);
    return 0;
}

int fs_split_path(const char* path, char* dir, char* name) {
    const char* slash = NULL;
    for (const char* p = path; *p; p++) if (*p == '/') slash = p;
    if (!slash) return 0;
    int dlen = (int)(slash - path);
    if (dlen == 0) strcpy(dir, "/");
    else {
        if (dlen > 31) return 0;
        memcpy(dir, path, dlen);
        dir[dlen] = '\0';
    }
    const char* base = slash + 1;
    if (*base == '\0' || strlen(base) > 31) return 0;
    strcpy(name, base);
    return 1;
}

static int fs_enter_abs_dir(const char* path, char* name, char* saved) {
    char dir[32];
    if (!fs_split_path(path, dir, name)) return 0;
    strcpy(saved, current_dir);
    if (!fs_cd_abs(dir)) {
        fs_cd_abs(saved);
        return 0;
    }
    return 1;
}

uint32_t fs_get_size_abs(const char* path) {
    char name[32], saved[32];
    if (!fs_enter_abs_dir(path, name, saved)) return 0;
    uint32_t sz = fs_get_size(name);
    fs_cd_abs(saved);
    return sz;
}

int fs_load_to_memory_abs(const char* path, uint8_t* address) {
    char name[32], saved[32];
    if (!fs_enter_abs_dir(path, name, saved)) return 0;
    int ok = fs_load_to_memory(name, address);
    fs_cd_abs(saved);
    return ok;
}

static int fs_is_protected_dir_path(const char* abs_path) {
    return strcmp(abs_path, "/core") == 0 || strncmp(abs_path, "/core/", 6) == 0;
}

static void fs_abs_path_of(const char* dir, const char* name, char* out, int out_size) {
    if (strcmp(dir, "/") == 0) {
        safe_strcpy(out, "/", out_size);
    } else {
        safe_strcpy(out, dir, out_size);
        if ((int)strlen(out) + 1 < out_size) strcat(out, "/");
    }
    if ((int)strlen(out) + (int)strlen(name) < out_size) strcat(out, name);
}

static int fs_entry_is_in_core(const file_t* e) {
    if (e->is_dir) {
        char abs[64];
        fs_abs_path_of(e->dir, e->name, abs, sizeof(abs));
        return fs_is_protected_dir_path(abs);
    }
    return strcmp(e->dir, "/core") == 0 || strncmp(e->dir, "/core/", 6) == 0;
}

int fs_cd_abs(const char* path) {
    if (path == NULL || strlen(path) >= 32) return 0;
    int dummy_row = 0;
    if (!fs_cd("/", &dummy_row)) return 0;
    if (strcmp(path, "/") == 0) return 1;

    char tmp[32];
    strcpy(tmp, path);
    char* p = tmp;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        char* slash = strchr(p, '/');
        if (slash) *slash = '\0';
        if (!fs_cd(p, &dummy_row)) return 0;
        if (!slash) break;
        p = slash + 1;
    }
    return 1;
}

int fs_write(char* name, uint8_t* data, uint32_t len) {
    if (len > 0 && data == NULL) return 0;
    int idx = -1;
    for (int i = 0; i < MAX_FILES; i++) {
        if (fs[i].exists && !fs[i].is_dir &&
            strcmp(fs[i].name, name) == 0 &&
            strcmp(fs[i].dir, current_dir) == 0) {
            idx = i;
            break;
        }
    }

    if (idx < 0) return 0;

    if (len == 0) {
        uint16_t old_first = fs[idx].first_cluster;

        fs[idx].first_cluster = CLUSTER_EOF;
        fs[idx].size_bytes = 0;
        fs_flush();

        free_cluster_chain(old_first);
        fs_flush();
        return 1;
    }

    uint32_t clusters_needed = (len + CLUSTER_SIZE - 1) / CLUSTER_SIZE;
    uint16_t new_first = CLUSTER_EOF;
    uint16_t prev_cluster = CLUSTER_EOF;

    for (uint32_t c = 0; c < clusters_needed; c++) {
        int free_idx = find_free_cluster();

        if (free_idx == -1) {
            free_cluster_chain(new_first);
            return 0;
        }

        cawfat[free_idx] = CLUSTER_EOF;

        if (c == 0) {
            new_first = (uint16_t)free_idx;
        } else {
            cawfat[prev_cluster] = (uint16_t)free_idx;
        }

        for (uint32_t s = 0; s < CLUSTER_SECTORS; s++) {
            uint8_t buf[512];
            memset(buf, 0, 512);

            uint32_t offset = c * CLUSTER_SIZE + s * 512;
            if (offset < len) {
                uint32_t to_copy = (len - offset > 512) ? 512 : (len - offset);
                memcpy(buf, data + offset, to_copy);
            }

            fs_write_sector(DATA_REGION_START + (uint32_t)free_idx * CLUSTER_SECTORS + s, buf);
        }

        prev_cluster = (uint16_t)free_idx;
    }

    uint16_t old_first = fs[idx].first_cluster;
    fs[idx].first_cluster = new_first;
    fs[idx].size_bytes = len;
    fs_flush();
    free_cluster_chain(old_first);
    fs_flush();

    return 1;
}

int fs_write_file(char* name, uint8_t* data, uint32_t size) {
    return fs_write(name, data, size);
}

int fs_delete(char* name) {
    for (int i = 0; i < MAX_FILES; i++) {
        if (fs[i].exists && strcmp(fs[i].name, name) == 0 &&
            strcmp(fs[i].dir, current_dir) == 0) {
            if (fs_entry_is_in_core(&fs[i])) return 0;
            if (!fs[i].is_dir) {
                free_cluster_chain(fs[i].first_cluster);
            } else {
                char target_dir[32];
                memset(target_dir, 0, 32);
                if (strcmp(current_dir, "/") == 0) {
                    target_dir[0] = '/';
                    strcpy(target_dir + 1, name);
                } else {
                    strcpy(target_dir, current_dir);
                    int len = strlen(target_dir);
                    if (len < 30) {
                        target_dir[len] = '/';
                        strcpy(target_dir + len + 1, name);
                    }
                }
                for (int j = 0; j < MAX_FILES; j++) {
                    if (fs[j].exists) {
                        int match = 0;
                        if (strcmp(fs[j].dir, target_dir) == 0) {
                            match = 1;
                        } else {
                            int target_len = strlen(target_dir);
                            int k = 0;
                            while (k < target_len && fs[j].dir[k] != '\0' && fs[j].dir[k] == target_dir[k]) {
                                k++;
                            }
                            if (k == target_len && fs[j].dir[k] == '/') {
                                match = 1;
                            }
                        }
                        if (match) {
                            if (!fs[j].is_dir) {
                                free_cluster_chain(fs[j].first_cluster);
                            }
                            fs[j].exists = 0;
                        }
                    }
                }
            }
            fs[i].exists = 0;
            fs_flush();
            return 1;
        }
    }
    return 0;
}

void fs_format(uint32_t magic) {
    if (magic != 0xCA705) return;

    static file_t keep_buf[64];
    uint8_t* protected_map = (uint8_t*)malloc(MAX_CLUSTERS);
    if (!protected_map) return;
    memset(protected_map, 0, MAX_CLUSTERS);

    int keep_count = 0;
    for (int i = 0; i < MAX_FILES; i++) {
        if (!fs[i].exists) continue;
        if (!fs_entry_is_in_core(&fs[i])) continue;
        if (keep_count < 64) {
            memcpy(&keep_buf[keep_count++], &fs[i], sizeof(file_t));
        }
        uint16_t curr = fs[i].first_cluster;
        uint32_t steps = 0;
        while (curr != CLUSTER_EOF && curr < MAX_CLUSTERS) {
            if (++steps > MAX_CLUSTERS) break;   /* петля в FAT */
            protected_map[curr] = 1;
            curr = cawfat[curr];
        }
    }

    for (int i = 0; i < MAX_CLUSTERS; i++) {
        if (!protected_map[i]) {
            cawfat[i] = CLUSTER_EMPTY;
        }
    }
    memset(fs, 0, sizeof(file_t) * MAX_FILES);
    memset(current_dir, 0, 32);
    current_dir[0] = '/';
    for (int i = 0; i < keep_count; i++) {
        fs[i] = keep_buf[i];
    }
    free(protected_map);
    fs_flush();
}

int fs_rename(char* old_name, char* new_name) {
    if (!is_valid_filename(new_name)) return 0;
    if (fs_exists(new_name)) return 0;
    int idx = -1;
    for (int i = 0; i < MAX_FILES; i++) {
        if (fs[i].exists && strcmp(fs[i].name, old_name) == 0 &&
            strcmp(fs[i].dir, current_dir) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0) return 0;
    if (fs_entry_is_in_core(&fs[idx])) return 0;
    if (!fs[idx].is_dir) {
        strcpy(fs[idx].name, new_name);
        fs_flush();
        return 1;
    }
    int base_len = (strcmp(current_dir, "/") == 0)
        ? 1
        : (int)strlen(current_dir) + 1;
    int old_len = base_len + (int)strlen(old_name);
    int new_len = base_len + (int)strlen(new_name);
    if (old_len > 31 || new_len > 31) return 0;
    char old_abs[32];
    char new_abs[32];
    fs_abs_path_of(current_dir, old_name, old_abs, sizeof(old_abs));
    fs_abs_path_of(current_dir, new_name, new_abs, sizeof(new_abs));
    for (int j = 0; j < MAX_FILES; j++) {
        if (!fs[j].exists) continue;
        int suffix_len;
        if (strcmp(fs[j].dir, old_abs) == 0) {
            suffix_len = 0;
        } else if (strncmp(fs[j].dir, old_abs, old_len) == 0 &&
                   fs[j].dir[old_len] == '/') {
            suffix_len = (int)strlen(fs[j].dir) - old_len;
        } else {
            continue;
        }
        if (new_len + suffix_len > 31) return 0;
    }
    for (int j = 0; j < MAX_FILES; j++) {
        if (!fs[j].exists) continue;
        if (strcmp(fs[j].dir, old_abs) == 0) {
            strcpy(fs[j].dir, new_abs);
        } else if (strncmp(fs[j].dir, old_abs, old_len) == 0 &&
                   fs[j].dir[old_len] == '/') {
            char suffix[32];
            strcpy(suffix, fs[j].dir + old_len);
            strcpy(fs[j].dir, new_abs);
            strcat(fs[j].dir, suffix);
        }
    }
    strcpy(fs[idx].name, new_name);
    fs_flush();
    return 1;
}

int fs_load_to_memory(char* name, uint8_t* address) {
    if (address == NULL) return 0;
    for (int i = 0; i < MAX_FILES; i++) {
        if (fs[i].exists && !fs[i].is_dir &&
            strcmp(fs[i].name, name) == 0 &&
            strcmp(fs[i].dir, current_dir) == 0) {
            uint16_t current_cluster = fs[i].first_cluster;
            uint32_t remaining = fs[i].size_bytes;
            uint32_t offset = 0;
            uint32_t steps = 0;
            uint8_t tmp[512];
            while (current_cluster != CLUSTER_EOF &&
                   current_cluster != 0 &&
                   current_cluster < MAX_CLUSTERS &&
                   remaining > 0) {
                if (++steps > MAX_CLUSTERS) return 0;
                uint32_t lba = DATA_REGION_START + (uint32_t)current_cluster * CLUSTER_SECTORS;
                for (uint32_t s = 0; s < CLUSTER_SECTORS && remaining > 0; s++) {
                    fs_read_sector(lba + s, tmp);
                    uint32_t to_copy = (remaining > 512) ? 512 : remaining;
                    memcpy(address + offset, tmp, to_copy);
                    offset += to_copy;
                    remaining -= to_copy;
                }
                current_cluster = cawfat[current_cluster];
            }
            return 1;
        }
    }
    return 0;
}