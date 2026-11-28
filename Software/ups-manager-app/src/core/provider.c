#define _GNU_SOURCE
#include "core/provider.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define MAX_PROVIDERS 24

static EchoProvider *s_providers[MAX_PROVIDERS];
static int s_count;
static int s_all_started;

const char *echo_data_state_name(EchoDataState state)
{
    switch (state) {
    case ECHO_DATA_VALID:
        return "valid";
    case ECHO_DATA_STALE:
        return "stale";
    case ECHO_DATA_ERROR:
        return "error";
    default:
        return "invalid";
    }
}

uint64_t echo_monotonic_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

void echo_provider_register(EchoProvider *provider)
{
    if (!provider || !provider->id || s_count >= MAX_PROVIDERS)
        return;
    if (echo_provider_find(provider->id))
        return;
    provider->started = 0;
    s_providers[s_count++] = provider;
}

EchoProvider *echo_provider_find(const char *id)
{
    if (!id)
        return NULL;
    for (int i = 0; i < s_count; i++) {
        if (s_providers[i] && strcmp(s_providers[i]->id, id) == 0)
            return s_providers[i];
    }
    return NULL;
}

int echo_provider_count(void)
{
    return s_count;
}

int echo_provider_start_all(void)
{
    int failures = 0;

    if (s_all_started)
        return 0;

    for (int i = 0; i < s_count; i++) {
        EchoProvider *p = s_providers[i];
        if (!p || p->started)
            continue;
        if (p->init && p->init(p) < 0) {
            fprintf(stderr, "provider %s: init failed\n", p->id);
            failures++;
            continue;
        }
        if (p->start && p->start(p) < 0) {
            fprintf(stderr, "provider %s: start failed\n", p->id);
            failures++;
            continue;
        }
        p->started = 1;
    }

    s_all_started = 1;
    return failures ? -1 : 0;
}

void echo_provider_stop_all(void)
{
    for (int i = s_count - 1; i >= 0; i--) {
        EchoProvider *p = s_providers[i];
        if (!p || !p->started)
            continue;
        if (p->stop)
            p->stop(p);
        p->started = 0;
    }
    s_all_started = 0;
}
