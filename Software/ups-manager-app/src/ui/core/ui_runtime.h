#ifndef ECHO_UI_RUNTIME_H
#define ECHO_UI_RUNTIME_H

#include "dashboard_data.h"
#include "ui/core/ui_info.h"

int ui_runtime_init(void);
int ui_runtime_show(const char *page_id);
int ui_runtime_update(const DashboardSnapshot *snapshot);
void ui_runtime_set_info(const EchoUiInfo *info);
void ui_runtime_set_theme(int dark);
void ui_runtime_destroy(void);
const char *ui_runtime_active(void);
int ui_runtime_is_known(const char *page_id);

#endif
