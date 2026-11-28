#define _GNU_SOURCE
#include "core/module.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define MAX_MODULES 32

static EchoModule *s_modules[MAX_MODULES];
static int s_count;

const char *echo_module_state_name(EchoModuleState state)
{
    switch (state) {
    case ECHO_MODULE_READY:
        return "ready";
    case ECHO_MODULE_RUNNING:
        return "running";
    case ECHO_MODULE_STOPPED:
        return "stopped";
    case ECHO_MODULE_ERROR:
        return "error";
    default:
        return "uninit";
    }
}

void echo_module_register(EchoModule *module)
{
    if (!module || !module->id || s_count >= MAX_MODULES)
        return;
    if (echo_module_find(module->id))
        return;
    module->state = ECHO_MODULE_UNINIT;
    module->visiting = 0;
    s_modules[s_count++] = module;
}

EchoModule *echo_module_find(const char *id)
{
    if (!id)
        return NULL;
    for (int i = 0; i < s_count; i++) {
        if (s_modules[i] && strcmp(s_modules[i]->id, id) == 0)
            return s_modules[i];
    }
    return NULL;
}

int echo_module_count(void)
{
    return s_count;
}

EchoModule *echo_module_at(int index)
{
    if (index < 0 || index >= s_count)
        return NULL;
    return s_modules[index];
}

int echo_module_start(const char *id)
{
    EchoModule *m = echo_module_find(id);
    if (!m)
        return -1;
    if (m->state == ECHO_MODULE_RUNNING)
        return 0;
    if (m->state == ECHO_MODULE_ERROR)
        return -1;
    if (m->visiting) {
        fprintf(stderr, "module %s: dependency cycle\n", m->id);
        m->state = ECHO_MODULE_ERROR;
        m->last_error = ELOOP;
        return -1;
    }

    m->visiting = 1;
    if (m->deps) {
        for (int i = 0; m->deps[i]; i++) {
            EchoModule *dep = echo_module_find(m->deps[i]);
            if (!dep) {
                fprintf(stderr, "module %s: missing dependency %s\n", m->id,
                        m->deps[i]);
                m->state = ECHO_MODULE_ERROR;
                m->last_error = ENOENT;
                m->visiting = 0;
                return -1;
            }
            if (echo_module_start(dep->id) < 0) {
                fprintf(stderr, "module %s: dependency %s failed\n", m->id,
                        dep->id);
                m->state = ECHO_MODULE_ERROR;
                m->last_error = EIO;
                m->visiting = 0;
                return -1;
            }
        }
    }

    if (m->init && m->init(m) < 0) {
        m->state = ECHO_MODULE_ERROR;
        m->last_error = EIO;
        m->visiting = 0;
        return -1;
    }
    m->state = ECHO_MODULE_READY;
    if (m->start && m->start(m) < 0) {
        m->state = ECHO_MODULE_ERROR;
        m->last_error = EIO;
        m->visiting = 0;
        return -1;
    }
    m->state = ECHO_MODULE_RUNNING;
    m->last_error = 0;
    m->visiting = 0;
    return 0;
}

int echo_module_start_all(void)
{
    int failures = 0;
    for (int i = 0; i < s_count; i++) {
        if (s_modules[i] && echo_module_start(s_modules[i]->id) < 0)
            failures++;
    }
    return failures ? -1 : 0;
}

void echo_module_stop(const char *id)
{
    EchoModule *m = echo_module_find(id);
    if (!m || m->state != ECHO_MODULE_RUNNING)
        return;
    if (m->stop)
        m->stop(m);
    m->state = ECHO_MODULE_STOPPED;
}

void echo_module_stop_all(void)
{
    for (int i = s_count - 1; i >= 0; i--) {
        if (s_modules[i])
            echo_module_stop(s_modules[i]->id);
    }
}
