#include "commands.h"
#include "drivers/io.h"
#include "kernel/config.h"
#include "acpi.h"


void cmd_reboot(char* args, int* row) {
    // config_set_shutdown_clean(1);
    acpi_reboot();
}

REGISTER_COMMAND("reboot", cmd_reboot, 0);