#!/usr/bin/env bash
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build the APK without Gradle: aapt2, javac, d8, zipalign, apksigner.
#
#	tools/apk-build.sh <build-dir>
#
# Environment (exported by the Makefile from config.mk):
#	ANDROID_SDK, ANDROID_PLATFORM, ANDROID_BUILD_TOOLS, RADIO_KEYSTORE
#	RADIO_KEYSTORE_PASS (optional, default "android": for local test builds only, a warning
#	says so; set it for any APK given out). Handed to keytool and apksigner through the
#	environment, not on their command lines (security review 2026-12-21: visible in ps)
#
# A missing keystore is created with keytool (local only, never committed).
#

set -euo pipefail

readonly C_PLATFORM="${ANDROID_PLATFORM:?ANDROID_PLATFORM not set}"
readonly C_SDK="${ANDROID_SDK:?ANDROID_SDK not set}"
readonly C_BT="${C_SDK}/build-tools/${ANDROID_BUILD_TOOLS:?ANDROID_BUILD_TOOLS not set}"
readonly C_JAR="${C_SDK}/platforms/android-${C_PLATFORM}/android.jar"
readonly C_KEY="${RADIO_KEYSTORE:?RADIO_KEYSTORE not set}"
if [[ -z "${RADIO_KEYSTORE_PASS:-}" ]]; then
	printf '%s\n' "warning: RADIO_KEYSTORE_PASS not set, the keystore password is \"android\" (not for a released APK)" >&2
	export RADIO_KEYSTORE_PASS="android"
fi
readonly C_SRC="platform/android"
readonly C_MIN_API="29"

G_OUT=""
G_TMP=""

#
# Remove the temporary work directory
#

cleanup() {
	if [[ -n "${G_TMP}" && -d "${G_TMP}" ]]; then
		rm -rf -- "${G_TMP}"
	fi
}

#
# Fail with a message on stderr
#

die() {
	local L_MSG="${1}"

	printf 'error: %s\n' "${L_MSG}" >&2
	exit 1
}

#
# Create the signing keystore when it does not exist yet
#

ensure_keystore() {
	if [[ -f "${C_KEY}" ]]; then
		return 0
	fi
	printf 'creating keystore %s\n' "${C_KEY}"
	mkdir -p -- "$(dirname -- "${C_KEY}")"
	keytool -genkeypair -keystore "${C_KEY}" -storepass:env RADIO_KEYSTORE_PASS -keypass:env RADIO_KEYSTORE_PASS \
		-alias radio -keyalg RSA -keysize 3072 -validity 10000 -dname "CN=libx6100_app"
}

#
# Rig files into assets/rigs; the licences of what libradio.so holds into assets/licences
# (2026-12-24): the program's own, LVGL's, Opus's, adpcm-xq's, and with RADE built in
# rade_c's and freedv-backend's (BSD 2-clause: their notices go with the binary)
#

stage_assets() {
	local L_DIR="${G_TMP}/assets/rigs"
	local L_LIC="${G_TMP}/assets/licences"
	local L_RADE="${G_OUT}/rade/install"
	local L_MBE="${G_OUT}/mbe/install"

	mkdir -p -- "${L_DIR}" "${L_LIC}"
	cp -- rigs/*.rig "${L_DIR}/"
	cp -- LICENSE "${L_LIC}/libx6100_app-LICENSE.txt"
	cp -- third_party/lvgl/LICENCE.txt "${L_LIC}/lvgl-LICENCE.txt"
	cp -- third_party/opus/COPYING "${L_LIC}/opus-COPYING.txt"
	cp -- third_party/adpcm/license.txt "${L_LIC}/adpcm-xq-license.txt"
	if [[ -f "${L_RADE}/LICENSE-rade_c.txt" ]]; then
		cp -- "${L_RADE}/LICENSE-rade_c.txt" "${L_LIC}/rade_c-LICENSE.txt"
	fi
	if [[ -f "${L_RADE}/LICENSE-freedv-backend.txt" ]]; then
		cp -- "${L_RADE}/LICENSE-freedv-backend.txt" "${L_LIC}/freedv-backend-LICENSE.txt"
	fi
	if [[ -f "${L_MBE}/LICENSE-mbelib-neo.txt" ]]; then	# C4FM speech (2027-01-02)
		cp -- "${L_MBE}/LICENSE-mbelib-neo.txt" "${L_LIC}/mbelib-neo-LICENSE.txt"
	fi
}

#
# Compile and link resources, manifest and assets into the unsigned base apk
#

build_resources() {
	local L_RES_ZIP="${G_TMP}/res.zip"

	"${C_BT}/aapt2" compile --dir "${C_SRC}/res" -o "${L_RES_ZIP}"
	"${C_BT}/aapt2" link -I "${C_JAR}" \
		--manifest "${C_SRC}/AndroidManifest.xml" \
		-A "${G_TMP}/assets" \
		-o "${G_TMP}/base.apk" "${L_RES_ZIP}"
}

#
# Compile java sources and convert to dex
#

build_dex() {
	local L_CLS="${G_TMP}/classes"
	local L_LIST="${G_TMP}/classes.list"

	mkdir -p -- "${L_CLS}"
	find "${C_SRC}/java" -name '*.java' -print0 \
		| xargs -0 javac --release 11 -classpath "${C_JAR}" -d "${L_CLS}"
	find "${L_CLS}" -name '*.class' > "${L_LIST}"
	"${C_BT}/d8" --release --min-api "${C_MIN_API}" --lib "${C_JAR}" --output "${G_TMP}" "@${L_LIST}"
}

#
# Add dex and native library (stored), align, sign, verify
#

package() {
	local L_APK="${G_OUT}/radio.apk"

	(cd -- "${G_TMP}" && zip -q base.apk classes.dex)
	(cd -- "${G_OUT}" && zip -q -0 "${G_TMP}/base.apk" lib/arm64-v8a/libradio.so)
	"${C_BT}/zipalign" -P 16 -f 4 "${G_TMP}/base.apk" "${G_TMP}/aligned.apk"
	# No v4 signature: its .idsig file next to the APK is only for adb install --incremental
	"${C_BT}/apksigner" sign --ks "${C_KEY}" --ks-pass env:RADIO_KEYSTORE_PASS --v4-signing-enabled false \
		--out "${L_APK}" "${G_TMP}/aligned.apk"
	"${C_BT}/apksigner" verify "${L_APK}"
	printf 'built %s\n' "${L_APK}"
}

main() {
	if [[ $# -ne 1 ]]; then
		die "usage: tools/apk-build.sh <build-dir>"
	fi
	G_OUT="${1}"

	[[ -f "${C_JAR}" ]] || die "android.jar not found: ${C_JAR}"
	[[ -x "${C_BT}/aapt2" ]] || die "build-tools not found: ${C_BT}"
	[[ -f "${G_OUT}/lib/arm64-v8a/libradio.so" ]] || die "libradio.so not built in ${G_OUT}"

	G_TMP="$(mktemp -d)"
	trap cleanup EXIT

	ensure_keystore
	stage_assets
	build_resources
	build_dex
	package
}

main "$@"
