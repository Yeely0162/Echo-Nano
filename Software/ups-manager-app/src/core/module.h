#ifndef ECHO_CORE_MODULE_H
#define ECHO_CORE_MODULE_H

#include <stdint.h>

/* Application modules register themselves at load time.  A module may own a
 * provider dependency, expose an optional UI page, and must release every
 * thread/timer it creates in stop().  One failing module never prevents the
 * others from starting. */
typedef enum {
    ECHO_MODULE_UNINIT = 0,
    ECHO_MODULE_READY,
    ECHO_MODULE_RUNNING,
    ECHO_MODULE_STOPPED,
    ECHO_MODULE_ERROR
} EchoModuleState;

typedef struct EchoModule EchoModule;

struct EchoModule {
    const char *id;
    const char *name;
    const char *version;
    const char *icon;
    const char *description;   /* one-line app/module description */
    const char *const *deps;   /* NULL-terminated module ids */
    int  (*init)(EchoModule *m);
    int  (*start)(EchoModule *m);
    void (*stop)(EchoModule *m);
    void (*release)(EchoModule *m);
    const char *ui_page;       /* optional page id, NULL when headless */
    EchoModuleState state;     /* owned by the registry */
    int visiting;              /* cycle detection, registry-owned */
    int last_error;
    void *priv;
};

void echo_module_register(EchoModule *module);
EchoModule *echo_module_find(const char *id);
int  echo_module_start(const char *id);   /* starts deps first */
int  echo_module_start_all(void);
void echo_module_stop(const char *id);
void echo_module_stop_all(void);
int  echo_module_count(void);
EchoModule *echo_module_at(int index);
const char *echo_module_state_name(EchoModuleState state);

#endif
