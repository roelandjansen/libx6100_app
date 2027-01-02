# SPDX-License-Identifier: GPL-3.0-or-later
#
# Target: android-arm64 (NDK, bionic), output is the native library for the APK
#

ifeq ($(NDK),)
$(error NDK not set, see config.mk.example)
endif

ANDROID_API ?= 29

C_NDK_BIN := $(NDK)/toolchains/llvm/prebuilt/linux-x86_64/bin
CC := $(C_NDK_BIN)/aarch64-linux-android$(ANDROID_API)-clang

ifeq ($(wildcard $(CC)),)
$(error NDK compiler not found: $(CC))
endif

CFLAGS_TARGET := -fPIC
CFLAGS_TARGET_TP := -fPIC
LDFLAGS_TARGET := -shared -Wl,-z,max-page-size=16384 -Wl,--no-undefined
LDLIBS_TARGET := -laaudio -landroid -llog -lm

SRC_PLATFORM := $(wildcard platform/android/jni/*.c)
OBJS := $(call objs,$(SRC_COMMON) $(SRC_UI) $(SRC_PLATFORM))
DEPS := $(OBJS:.o=.d)

#
# FreeDV RADE (core additions 91 / 92, 2026-12-24): rade_c and FreeDV's reliable text
# cross-built once by tools/rade-build.sh under $(BUILD)/rade, linked into libradio.so.
# Their Opus (1.6.1, with the vocoders) serves the LAN audio too: the core's copy (1.5.2,
# the same API) is left out. The text is C++: the NDK's static libc++ goes in with it, so
# no libc++_shared.so to ship. make RADE=0: without (the FreeDV menu entry is not shown)
#
RADE ?= 1

ifeq ($(RADE),1)
RADE_DIR := $(BUILD)/rade
RADE_LIBS := $(RADE_DIR)/install/lib/librade_text.a $(RADE_DIR)/install/lib/librade_internal.a \
	$(RADE_DIR)/install/lib/libopus.a
C_NDK_LIBDIR := $(NDK)/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android
C_CXX_RT := $(C_NDK_LIBDIR)/libc++_static.a $(C_NDK_LIBDIR)/libc++abi.a
OBJS := $(filter-out $(call objs,$(SRC_OPUS)),$(OBJS))

$(RADE_LIBS) &:
	NDK=$(NDK) ANDROID_API=$(ANDROID_API) tools/rade-build.sh $(RADE_DIR) android-arm64 >/dev/null

$(OBJDIR)/core/fdv.o: core/fdv.c $(RADE_LIBS)
	@mkdir -p -- $(dir $@)
	$(CC) $(CFLAGS_COMMON) $(CFLAGS_TARGET) -DFDV_RADE -isystem $(RADE_DIR)/install/include -c -o $@ $<
else
RADE_LIBS :=
C_CXX_RT :=
endif

#
# The speech of C4FM (core additions 96, 98): mbelib-neo cross-built once by tools/mbe-build.sh
# under $(BUILD)/mbe, linked into libradio.so. make MBE=0: without (call signs, modes and the
# heard list, no speech, no C4FM transmit). make C4FM_TX=0: receive only, the encoder left out
#
MBE ?= 1
C4FM_TX ?= 1

ifeq ($(MBE),1)
MBE_DIR := $(BUILD)/mbe
MBE_LIBS := $(MBE_DIR)/install/lib/libmbe-neo.a

$(MBE_LIBS):
	tools/mbe-build.sh $(MBE_DIR) "$(CC)" $(C_NDK_BIN)/llvm-ar >/dev/null

# C4FM_TX as last built: rewritten only when it changes, so switching it rebuilds
C4FM_TX_STAMP := $(BUILD)/c4fm-tx.stamp

$(C4FM_TX_STAMP): FORCE
	@mkdir -p -- $(dir $@)
	@if [ "$$(cat -- $@ 2>/dev/null)" != "$(C4FM_TX)" ]; then printf '%s\n' "$(C4FM_TX)" > $@; fi

$(OBJDIR)/core/c4fm_voc.o: core/c4fm_voc.c $(MBE_LIBS) $(C4FM_TX_STAMP)
	@mkdir -p -- $(dir $@)
	$(CC) $(CFLAGS_COMMON) $(CFLAGS_TARGET) -DC4FM_MBE $(if $(filter 0,$(C4FM_TX)),-DC4FM_NO_ENC) -DMBE_STATIC=1 -isystem $(MBE_DIR)/install/include -c -o $@ $<
else
MBE_LIBS :=
endif

# The app's version for FreeDV Reporter's station list. The file changes only when the
# version does (2026-12-31): make does not see a changed -D, and the 0.1 APK carried the
# commit fdv_app.o was once compiled at
C_VERSION_STAMP := $(BUILD)/app-version

.PHONY: FORCE
FORCE:

$(C_VERSION_STAMP): FORCE
	@mkdir -p -- $(dir $@)
	@git describe --tags --match 'v[0-9]*' --always --dirty > $@.tmp 2>/dev/null || printf 'unknown\n' > $@.tmp
	@if cmp -s -- $@.tmp $@; then rm -f -- $@.tmp; else mv -f -- $@.tmp $@; fi

$(OBJDIR)/platform/android/jni/fdv_app.o: $(C_VERSION_STAMP)
$(OBJDIR)/platform/android/jni/fdv_app.o: CFLAGS_TARGET += '-DAPP_VERSION="$(shell cat -- $(C_VERSION_STAMP) 2>/dev/null)"'

# The platform glue uses LVGL and the operating screen
$(OBJDIR)/platform/android/jni/%.o: platform/android/jni/%.c
	@mkdir -p -- $(dir $@)
	$(CC) $(CFLAGS_COMMON) $(C_UI_FLAGS) $(CFLAGS_TARGET) -c -o $@ $<

OUT := $(BUILD)/lib/arm64-v8a/libradio.so
# The library as linked, with its debug info and symbols, for reading a crash trace
# (ndk-stack, llvm-symbolizer); the APK gets it stripped (2026-12-25: about 6 MB less)
OUT_DEBUG := $(BUILD)/libradio-debug.so

$(OUT_DEBUG): $(OBJS) $(RADE_LIBS) $(MBE_LIBS)
	@mkdir -p -- $(dir $@)
	$(CC) $(LDFLAGS_TARGET) -o $@ $(OBJS) $(RADE_LIBS) $(MBE_LIBS) $(C_CXX_RT) $(LDLIBS_TARGET)

$(OUT): $(OUT_DEBUG)
	@mkdir -p -- $(dir $@)
	$(C_NDK_BIN)/llvm-strip --strip-all -o $@ $<

export ANDROID_SDK ANDROID_PLATFORM ANDROID_BUILD_TOOLS RADIO_KEYSTORE RADIO_KEYSTORE_PASS

apk: $(OUT)
	tools/apk-build.sh $(BUILD)

#
# make TARGET=android-arm64 release (2026-12-31): the APK under its release name,
# $(BUILD)/dist/libx6100_app-<versionName>-arm64.apk, with its SHA-256. Signed with
# RADIO_KEYSTORE as make apk: every release needs the same key, or Android refuses it as
# an update of the one installed
#
C_APK_VERSION := $(shell sed -n 's/.*android:versionName="\([^"]*\)".*/\1/p' platform/android/AndroidManifest.xml)
C_APK_NAME := libx6100_app-$(C_APK_VERSION)-arm64.apk

.PHONY: release
release: apk
	@mkdir -p -- $(BUILD)/dist
	cp -- $(BUILD)/radio.apk $(BUILD)/dist/$(C_APK_NAME)
	cd $(BUILD)/dist && sha256sum -- $(C_APK_NAME) > $(C_APK_NAME).sha256
	@printf 'release %s\n' "$(BUILD)/dist/$(C_APK_NAME)"

test:
	$(error tests run on the host, use TARGET=native test)
