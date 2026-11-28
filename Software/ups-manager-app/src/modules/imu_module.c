/* IMU Monitor module.
 *
 * Declares the optional "imu" UI page and its provider dependency.  The page
 * itself is implemented in Phase 2-D; until then the module only proves the
 * registry lifecycle and keeps the app entry visible to the Apps page.
 */
#include "core/module.h"
#include "core/provider.h"

#include <errno.h>
#include <stdio.h>

static int imu_module_init(EchoModule *m)
{
    if (!echo_provider_find("imu")) {
        m->last_error = ENODEV;
        return -1;
    }
    return 0;
}

static int imu_module_start(EchoModule *m)
{
    EchoDataMeta meta = {0};
    EchoProvider *provider = echo_provider_find("imu");
    if (provider && provider->meta)
        meta = provider->meta(provider);
    fprintf(stderr, "module %s: running (imu provider %s)\n", m->id,
            echo_data_state_name(meta.state));
    return 0;
}

static void imu_module_stop(EchoModule *m)
{
    (void)m;
}

static EchoModule s_imu_module = {
    .id = "imu_monitor",
    .name = "IMU Monitor",
    .version = "1.0",
    .icon = "imu",
    .description = "Attitude & motion",
    .deps = NULL,
    .init = imu_module_init,
    .start = imu_module_start,
    .stop = imu_module_stop,
    .ui_page = "imu",
};

__attribute__((constructor)) static void imu_module_register(void)
{
    echo_module_register(&s_imu_module);
}
