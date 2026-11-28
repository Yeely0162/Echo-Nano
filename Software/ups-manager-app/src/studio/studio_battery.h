#ifndef ECHO_STUDIO_BATTERY_H
#define ECHO_STUDIO_BATTERY_H

#include <gtk/gtk.h>

/* The Battery page.  It owns no I2C access: every reading and every change
 * goes through echobattery-helper, which is the only process allowed to talk
 * to the BQ27220 and BQ25895. */
typedef struct StudioBattery StudioBattery;

StudioBattery *studio_battery_new(void);
GtkWidget *studio_battery_widget(StudioBattery *b);
void studio_battery_set_dark(StudioBattery *b, int dark);
void studio_battery_refresh(StudioBattery *b);

#endif
