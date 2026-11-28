/* System Information app module.  It has no background work of its own; the
 * page reads the shared runtime info and dashboard snapshot. */
#include "core/module.h"

#include <stdio.h>

static int system_module_start(EchoModule *m)
{
    fprintf(stderr, "module %s: running\n", m->id);
    return 0;
}

static EchoModule s_system_module = {
    .id = "system_info",
    .name = "System Info",
    .version = "1.0",
    .icon = "sys",
    .description = "Status & power",
    .deps = NULL,
    .start = system_module_start,
    .ui_page = "system",
};

__attribute__((constructor)) static void system_module_register(void)
{
    echo_module_register(&s_system_module);
}
