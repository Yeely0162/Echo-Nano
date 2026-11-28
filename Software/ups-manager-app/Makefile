NATIVE ?= 0
ifeq ($(origin CC),default)
  ifeq ($(NATIVE),1)
    CC = gcc
  else
    CC = aarch64-linux-gnu-gcc
  endif
endif
ifeq ($(origin AR),default)
  ifeq ($(NATIVE),1)
    AR = ar
  else
    AR = aarch64-linux-gnu-ar
  endif
endif
SYSROOT ?= /tmp/echo-arm64-sysroot
# The GTK front end follows the same compiler choice as the rest of the tree;
# a cross build previously fell back to the host gcc here.
GTK_CC ?= $(CC)
CFLAGS ?= -O2 -Wall -Wextra -Wformat=2 -fstack-protector-strong
LDFLAGS ?= -Wl,-z,relro,-z,now
BUILD := build
APP_VERSION := $(shell sed -n 's/^Version:[[:space:]]*//p' packaging/debian/control | head -n 1)
APP_CFLAGS := -DECHO_APP_VERSION=\"$(APP_VERSION)\"

ifeq ($(NATIVE),1)
  CROSS_FLAGS :=
else
  CROSS_FLAGS := --sysroot=$(SYSROOT) -B$(SYSROOT)/usr/aarch64-linux-gnu/lib/ -L$(SYSROOT)/usr/aarch64-linux-gnu/lib -isystem $(SYSROOT)/usr/aarch64-linux-gnu/include
endif

LVGL_DIR := third_party/lvgl
LVGL_CFLAGS := -I$(LVGL_DIR) -I$(LVGL_DIR)/src -Isrc -DLV_CONF_INCLUDE_SIMPLE
LVGL_SRCS := $(shell find $(LVGL_DIR)/src -name '*.c')
LVGL_OBJS := $(patsubst $(LVGL_DIR)/src/%.c,$(BUILD)/lvgl/%.o,$(LVGL_SRCS))
LVGL_LIB := $(BUILD)/liblvgl.a

IMU_CFLAGS := -IDriver/imu/include -IDriver/imu/src
IMU_SRCS := Driver/imu/src/echo_imu.c Driver/imu/src/echo_imu_cal.c Driver/imu/src/echo_imu_math.c
IMU_OBJS := $(patsubst Driver/imu/src/%.c,$(BUILD)/imu/%.o,$(IMU_SRCS))
LDLIBS := -lm -pthread
CFLAGS += -pthread

.PHONY: all clean package studio sim geomtest teprobe unit battery

CORE_SRCS := src/core/provider.c src/core/module.c
PROVIDER_SRCS := $(wildcard src/providers/*.c)
MODULE_SRCS := $(wildcard src/modules/*.c)
CORE_HDRS := $(wildcard src/core/*.h) $(wildcard src/providers/*.h)
UI_SRCS := $(wildcard src/ui/core/*.c) $(wildcard src/ui/components/*.c) \
           $(wildcard src/ui/pages/*.c) $(wildcard src/ui/screen/*.c) \
           $(wildcard src/ui/fonts/*.c)
UI_HDRS := $(wildcard src/ui/core/*.h) $(wildcard src/ui/components/*.h) \
           $(wildcard src/ui/pages/*.h) $(wildcard src/ui/screen/*.h) \
           $(wildcard src/ui/fonts/*.h)

all: $(BUILD)/echodashd

$(BUILD)/lvgl/%.o: $(LVGL_DIR)/src/%.c src/lv_conf.h
	@mkdir -p $(dir $@)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) $(LVGL_CFLAGS) -c $< -o $@

$(LVGL_LIB): $(LVGL_OBJS)
	@mkdir -p $(dir $@)
	$(AR) rcs $@ $^

$(BUILD)/imu/%.o: Driver/imu/src/%.c Driver/imu/include/echo_imu.h Driver/imu/src/echo_imu_internal.h
	@mkdir -p $(dir $@)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) $(IMU_CFLAGS) -c $< -o $@

$(BUILD)/echodashd: src/echodash.c src/lvgl_port.c src/lvgl_ui.c src/board_data.c src/dashboard_data.c src/nv3007_init.inc src/panel_geom.h src/lvgl_port.h src/lvgl_ui.h src/board_data.h src/dashboard_data.h src/paths.h $(CORE_HDRS) $(UI_HDRS) $(CORE_SRCS) $(PROVIDER_SRCS) $(MODULE_SRCS) $(UI_SRCS) $(LVGL_LIB) $(IMU_OBJS)
	@mkdir -p $(BUILD)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) $(APP_CFLAGS) $(LVGL_CFLAGS) $(IMU_CFLAGS) -Isrc src/echodash.c src/lvgl_port.c src/lvgl_ui.c src/board_data.c src/dashboard_data.c $(CORE_SRCS) $(PROVIDER_SRCS) $(MODULE_SRCS) $(UI_SRCS) $(IMU_OBJS) -o $@ $(LVGL_LIB) $(LDLIBS) $(LDFLAGS)

# Host-side pipeline check; run with: make NATIVE=1 sim
$(BUILD)/lvgl_sim: tests/lvgl_sim.c src/lvgl_port.c src/lvgl_ui.c src/panel_geom.h src/lvgl_port.h src/lvgl_ui.h src/dashboard_data.h src/board_data.h src/paths.h $(UI_HDRS) $(UI_SRCS) $(LVGL_LIB)
	@mkdir -p $(BUILD)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) $(LVGL_CFLAGS) -Isrc tests/lvgl_sim.c src/lvgl_port.c src/lvgl_ui.c $(UI_SRCS) -o $@ $(LVGL_LIB) $(LDLIBS) $(LDFLAGS)

sim: $(BUILD)/lvgl_sim

$(BUILD)/panel_compose_test: tests/panel_compose_test.c src/panel_geom.h
	@mkdir -p $(BUILD)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) -Isrc tests/panel_compose_test.c -o $@ $(LDFLAGS)

geomtest: $(BUILD)/panel_compose_test
	./$(BUILD)/panel_compose_test

# Standalone TE diagnostic; run with echo-nano-display.service stopped.
$(BUILD)/te_probe: tests/te_probe.c src/nv3007_init.inc
	@mkdir -p $(BUILD)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) -Isrc tests/te_probe.c -o $@ $(LDFLAGS)

teprobe: $(BUILD)/te_probe

# Host unit tests for the provider/module registries and IMU reconnect logic.
$(BUILD)/registry_test: tests/registry_test.c $(CORE_SRCS) $(CORE_HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) -Isrc tests/registry_test.c $(CORE_SRCS) -o $@ $(LDFLAGS)

$(BUILD)/ui_runtime_test: tests/ui_runtime_test.c src/lvgl_port.c src/lvgl_ui.c src/panel_geom.h $(UI_HDRS) $(UI_SRCS) $(LVGL_LIB)
	@mkdir -p $(BUILD)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) $(LVGL_CFLAGS) -Isrc tests/ui_runtime_test.c src/lvgl_port.c src/lvgl_ui.c $(UI_SRCS) -o $@ $(LVGL_LIB) $(LDLIBS) $(LDFLAGS)

$(BUILD)/imu_provider_test: tests/imu_provider_test.c src/providers/imu_provider.c src/core/provider.c $(CORE_HDRS) $(IMU_OBJS)
	@mkdir -p $(BUILD)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) -DECHO_IMU_PROVIDER_TEST $(IMU_CFLAGS) -Isrc tests/imu_provider_test.c src/providers/imu_provider.c src/core/provider.c $(IMU_OBJS) -o $@ $(LDLIBS) $(LDFLAGS)

$(BUILD)/studio_model_test: tests/studio_model_test.c src/studio/studio_model.c src/studio/studio_model.h src/ui/screen/screen_model.c src/ui/screen/screen_model.h src/ui/screen/screen_registry.c src/ui/screen/screen_registry.h
	@mkdir -p $(BUILD)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) -Isrc tests/studio_model_test.c src/studio/studio_model.c src/ui/screen/screen_model.c src/ui/screen/screen_registry.c -o $@ $(LDFLAGS)

$(BUILD)/studio_widgets_test: tests/studio_widgets_test.c src/studio/studio_widgets.c src/studio/studio_widgets.h src/ui/screen/screen_model.c src/ui/screen/screen_model.h
	@mkdir -p $(BUILD)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) -Isrc tests/studio_widgets_test.c src/studio/studio_widgets.c src/ui/screen/screen_model.c -o $@ $(LDFLAGS)

$(BUILD)/screen_registry_test: tests/screen_registry_test.c src/ui/screen/screen_registry.c src/ui/screen/screen_registry.h src/ui/screen/screen_model.c src/ui/screen/screen_model.h
	@mkdir -p $(BUILD)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) -Isrc tests/screen_registry_test.c src/ui/screen/screen_registry.c src/ui/screen/screen_model.c -o $@ $(LDFLAGS)

$(BUILD)/screen_preview_dump: tests/screen_preview_dump.c src/studio/studio_preview.c $(UI_SRCS) $(UI_HDRS) $(LVGL_LIB)
	@mkdir -p $(BUILD)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) $(LVGL_CFLAGS) -Isrc tests/screen_preview_dump.c src/lvgl_port.c src/lvgl_ui.c src/studio/studio_preview.c $(UI_SRCS) -o $@ $(LVGL_LIB) $(LDLIBS) $(LDFLAGS)

$(BUILD)/preview_rebuild_test: tests/preview_rebuild_test.c src/studio/studio_preview.c $(UI_SRCS) $(UI_HDRS) $(LVGL_LIB)
	@mkdir -p $(BUILD)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) $(LVGL_CFLAGS) -Isrc tests/preview_rebuild_test.c src/lvgl_port.c src/lvgl_ui.c src/studio/studio_preview.c $(UI_SRCS) -o $@ $(LVGL_LIB) $(LDLIBS) $(LDFLAGS)

unit: $(BUILD)/registry_test $(BUILD)/imu_provider_test $(BUILD)/ui_runtime_test $(BUILD)/studio_model_test $(BUILD)/studio_widgets_test $(BUILD)/screen_registry_test
	./$(BUILD)/registry_test
	./$(BUILD)/imu_provider_test
	./$(BUILD)/ui_runtime_test
	./$(BUILD)/studio_model_test
	./$(BUILD)/studio_widgets_test
	./$(BUILD)/screen_registry_test

.PHONY: studio
studio: $(BUILD)/echonano-studio

BATTERY_SRCS := src/battery/battery_i2c.c src/battery/battery_config.c \
                src/battery/battery_backend.c
BATTERY_HDRS := $(wildcard src/battery/*.h)

.PHONY: battery
battery: $(BUILD)/echobattery-helper

$(BUILD)/echobattery-helper: $(BATTERY_SRCS) src/battery/echobattery-helper.c $(BATTERY_HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CROSS_FLAGS) $(CFLAGS) -Isrc $(BATTERY_SRCS) \
	    src/battery/echobattery-helper.c -o $@ $(LDLIBS) $(LDFLAGS)

GTK_CC ?= gcc
$(BUILD)/echonano-studio: src/echonano-studio.c src/studio/studio_model.c src/studio/studio_widgets.c src/studio/studio_widgets.h src/studio/studio_preview.c src/studio/studio_battery.c src/studio/studio_battery.h src/lvgl_port.c src/lvgl_ui.c src/panel_geom.h $(UI_HDRS) $(UI_SRCS) $(LVGL_LIB)
	mkdir -p $(BUILD)
	$(GTK_CC) $(CROSS_FLAGS) $(CFLAGS) $(LVGL_CFLAGS) -Isrc src/echonano-studio.c src/studio/studio_model.c src/studio/studio_widgets.c src/studio/studio_preview.c src/studio/studio_battery.c src/lvgl_port.c src/lvgl_ui.c $(UI_SRCS) -o $@ $$(pkg-config --cflags --libs gtk4) $(LVGL_LIB) $(LDLIBS) $(LDFLAGS)

clean:
	rm -rf $(BUILD)

package: all studio battery
	sh ./packaging/build-deb.sh
