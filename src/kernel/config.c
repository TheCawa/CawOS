#include "kernel/config.h"
#include "fs.h"
#include "libc/format.h"
#include "libc/memory.h"
#include "libc/number.h"
#include "libc/string.h"
#include "libc/logger.h"
#include "kernel/memory.h"

#define CONFIG_DIR_CORE "core"
#define CONFIG_DIR_PATH "core/config"
#define CONFIG_FILE "shutdown"
#define CONFIG_FILE_IDLE "idle"

static void config_ensure_dir() {
    int dummy_row = 0;
    fs_cd("/", &dummy_row);
    if (!fs_exists(CONFIG_DIR_CORE)) {
        fs_mkdir(CONFIG_DIR_CORE, &dummy_row);
    }
    fs_cd(CONFIG_DIR_CORE, &dummy_row);
    if (!fs_exists("config")) {
        fs_mkdir("config", &dummy_row);
    }
    fs_cd("/", &dummy_row);
}

void config_init() {
    config_ensure_dir();
    config_set_shutdown_clean(0);
}

static void config_write_file(const char* file, const char* content) {
    char saved_dir[32];
    strcpy(saved_dir, current_dir);

    config_ensure_dir();

    int dummy_row = 0;
    fs_cd("/", &dummy_row);
    fs_cd(CONFIG_DIR_CORE, &dummy_row);
    fs_cd("config", &dummy_row);
    if (!fs_exists((char*)file)) {
        if (!fs_create((char*)file, &dummy_row)) {
            LOG_ERROR("CONFIG", "Failed to create %s", file);
            fs_cd_abs(saved_dir);
            return;
        }
    }
    if (!fs_write((char*)file, (uint8_t*)content, strlen(content))) {
        LOG_ERROR("CONFIG", "Failed to write %s", file);
    }

    fs_cd_abs(saved_dir);
}

void config_set_shutdown_clean(int clean) {
    char content[64];
    snprintf(content, sizeof(content), "shutdown=%s\n", clean ? "True" : "False");
    config_write_file(CONFIG_FILE, content);
}

void config_set_idle(int enabled, int minutes) {
    char content[32];
    memset(content, 0, 32);
    if (enabled) {
        snprintf(content, sizeof(content), "idle=%d\n", minutes);
    } else {
        strcpy(content, "idle=off\n");
    }
    config_write_file(CONFIG_FILE_IDLE, content);
}

void config_get_idle(int* enabled, int* minutes) {
    *enabled = 1;
    *minutes = 1;

    char saved_dir[32];
    strcpy(saved_dir, current_dir);

    int dummy_row = 0;
    fs_cd("/", &dummy_row);
    if (!fs_exists(CONFIG_DIR_CORE)) { fs_cd_abs(saved_dir); return; }
    fs_cd(CONFIG_DIR_CORE, &dummy_row);
    if (!fs_exists("config")) { fs_cd_abs(saved_dir); return; }
    fs_cd("config", &dummy_row);
    if (!fs_exists(CONFIG_FILE_IDLE)) { fs_cd_abs(saved_dir); return; }

    uint32_t size = fs_get_size(CONFIG_FILE_IDLE);
    if (size == 0) { fs_cd_abs(saved_dir); return; }

    uint32_t sectors = (size / 512) + 1;
    uint8_t* buffer = (uint8_t*)malloc(sectors * 512 + 1);
    if (!buffer) { fs_cd_abs(saved_dir); return; }
    memset(buffer, 0, sectors * 512 + 1);

    if (fs_load_to_memory(CONFIG_FILE_IDLE, buffer)) {
        buffer[size] = '\0';
        char* p = strstr((char*)buffer, "idle=");
        if (p != NULL) {
            p += 5;
            if (strncasecmp(p, "off", 3) == 0) {
                *enabled = 0;
            } else {
                int m = atoi(p);
                if (m > 0) {
                    *enabled = 1;
                    *minutes = m;
                } else {
                    *enabled = 0;
                }
            }
        }
    }

    free(buffer);
    fs_cd_abs(saved_dir);
}