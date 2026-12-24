#!/usr/bin/env bash
set -euo pipefail

#
# RADE, FreeDV's neural speech codec, built from source for core/fdv.c (core addition 91)
# (2026-12-24): rade_c (github.com/freedv/rade_c, BSD 2-clause), which builds its own copy
# of Opus 1.6.1 (downloads.xiph.org, checked by rade_c against its SHA-256) for the
# vocoders; and the call sign text of a RADE over, FreeDV's "reliable text" (LDPC coded),
# from freedv-backend (github.com/freedv/freedv-backend, BSD 2-clause): v2.0.0's for RADE V2
# (streamed in the data symbols), v1.0.1's for RADE V1 (in the end-of-over frame). Static
# archives, linked into the program (wfba2) or libradio.so (the app). Needs cmake and a C++20
# compiler; no root.
#
# tools/rade-build.sh DIR [TARGET]    the tarballs, their builds and the archives under DIR,
#                                     for TARGET host (default) or android-arm64; prints
#                                     the directory holding include/rade and lib/
#

readonly C_RADE_VERSION="2.0.0"
readonly C_RADE_TARBALL="rade_c-${C_RADE_VERSION}.tar.gz"
readonly C_RADE_URL="https://github.com/freedv/rade_c/archive/refs/tags/v${C_RADE_VERSION}.tar.gz"
# SHA-256 of the tag archives as downloaded 2026-12-24; a change in one stops the build
readonly C_RADE_SHA256="6f7a31785bef33cd1bc2a19d3ccc7ecdaa625330b535d1d1ef065551694bb28e"
readonly C_FB2_URL="https://github.com/freedv/freedv-backend/archive/refs/tags/v2.0.0.tar.gz"
readonly C_FB2_SHA256="5bc43167201ab99c4a2f5bece00f3a3f83889f76775e57100c837acb8d604be6"
readonly C_FB1_URL="https://github.com/freedv/freedv-backend/archive/refs/tags/v1.0.1.tar.gz"
readonly C_FB1_SHA256="4137e0d37ba03edbddc2c7634b90fc31b50e316e711316a08809703d886d9576"

# V1's names, changed when compiling it: the same as V2's otherwise (both in one archive)
readonly C_V1_RENAMES=(rade_text_create rade_text_destroy rade_text_enable_stats_output
	rade_text_generate_tx_string rade_text_set_rx_callback rade_text_rx ldpc_encode ldpc_decode)

G_PARTIAL=""
G_CMAKE_ARGS=()
G_CXX="c++"
G_AR="ar"

#
# Remove a download that did not finish
#

cleanup() {
	if [[ -n "${G_PARTIAL}" ]]; then
		rm -f -- "${G_PARTIAL}"
	fi
}
trap cleanup EXIT

#
# A tarball fetched once into FILE and checked against SHA
#

fetch() {
	local L_URL="$1"
	local L_FILE="$2"
	local L_SHA="$3"
	local L_SUM

	if [[ ! -f "${L_FILE}" ]]; then
		printf 'rade-build: fetching %s\n' "${L_URL}" >&2
		G_PARTIAL="$(mktemp -- "${L_FILE}.XXXXXX")"
		curl -sSfL -o "${G_PARTIAL}" "${L_URL}"
		mv -- "${G_PARTIAL}" "${L_FILE}"
		G_PARTIAL=""
	fi
	L_SUM="$(sha256sum -- "${L_FILE}" | cut -d ' ' -f 1)"
	if [[ "${L_SUM}" != "${L_SHA}" ]]; then
		printf 'rade-build: %s has SHA-256 %s, expected %s\n' "${L_FILE}" "${L_SUM}" "${L_SHA}" >&2
		exit 1
	fi
}

#
# The compilers for TARGET: host (the build machine's c++ and ar) or android-arm64 (the NDK
# in NDK, API level ANDROID_API, default 29: its CMake toolchain file for rade_c and Opus,
# its clang++ and llvm-ar for the text)
#

toolchain() {
	local L_TARGET="$1"
	local L_BIN

	case "${L_TARGET}" in
	host)
		G_CMAKE_ARGS=()
		G_CXX="c++"
		G_AR="ar"
		;;
	android-arm64)
		if [[ -z "${NDK:-}" || ! -f "${NDK}/build/cmake/android.toolchain.cmake" ]]; then
			printf '%s\n' "rade-build: android-arm64 needs NDK set to the Android NDK" >&2
			exit 2
		fi
		L_BIN="${NDK}/toolchains/llvm/prebuilt/linux-x86_64/bin"
		G_CMAKE_ARGS=("-DCMAKE_TOOLCHAIN_FILE=${NDK}/build/cmake/android.toolchain.cmake"
			"-DANDROID_ABI=arm64-v8a" "-DANDROID_PLATFORM=android-${ANDROID_API:-29}")
		G_CXX="${L_BIN}/aarch64-linux-android${ANDROID_API:-29}-clang++"
		G_AR="${L_BIN}/llvm-ar"
		;;
	*)
		printf 'rade-build: unknown target %s (host, android-arm64)\n' "${L_TARGET}" >&2
		exit 2
		;;
	esac
}

#
# rade_c: unpack, configure, build the static rade_internal target (and Opus with it),
# then gather the headers and archives into DIR/install
#

build_rade() {
	local L_DIR="$1"
	local L_SRC="${L_DIR}/rade_c-${C_RADE_VERSION}"
	local L_OUT="${L_DIR}/install"
	local L_OPUS

	fetch "${C_RADE_URL}" "${L_DIR}/${C_RADE_TARBALL}" "${C_RADE_SHA256}"
	if [[ ! -d "${L_SRC}" ]]; then
		tar -xzf "${L_DIR}/${C_RADE_TARBALL}" -C "${L_DIR}"
	fi
	cmake -S "${L_SRC}" -B "${L_DIR}/build" -DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_POSITION_INDEPENDENT_CODE=ON "${G_CMAKE_ARGS[@]}" >&2
	cmake --build "${L_DIR}/build" --target rade_internal -j "$(nproc)" >&2

	L_OPUS="$(find "${L_DIR}/build" -name 'libopus.a' -print -quit)"
	if [[ -z "${L_OPUS}" ]]; then
		printf '%s\n' "rade-build: libopus.a not found in the build" >&2
		exit 1
	fi
	mkdir -p -- "${L_OUT}/include/rade" "${L_OUT}/lib"
	cp -- "${L_SRC}/src/rade_api.h" "${L_SRC}/src/rade_speech.h" "${L_OUT}/include/rade/"
	cp -- "$(find "${L_DIR}/build" -name 'librade_internal.a' -print -quit)" "${L_OUT}/lib/"
	cp -- "${L_OPUS}" "${L_OUT}/lib/"
	cp -- "${L_SRC}/LICENSE" "${L_OUT}/LICENSE-rade_c.txt"
}

#
# One freedv-backend version's reliable text: its rade_text and LDPC files copied unchanged
# into a staging tree, with a stand-in for its logging header (rade_text logs debug output
# only), compiled there. FLAGS: extra compiler flags (V1's renames)
#

build_text_one() {
	local L_DIR="$1"
	local L_VER="$2"
	local L_URL="$3"
	local L_SHA="$4"
	shift 4
	local L_SRC="${L_DIR}/freedv-backend-${L_VER}"
	local L_ST="${L_DIR}/text-${L_VER}"
	local L_F

	fetch "${L_URL}" "${L_DIR}/freedv-backend-${L_VER}.tar.gz" "${L_SHA}"
	if [[ ! -d "${L_SRC}" ]]; then
		tar -xzf "${L_DIR}/freedv-backend-${L_VER}.tar.gz" -C "${L_DIR}"
	fi
	mkdir -p -- "${L_ST}/pipeline" "${L_ST}/util/logging"
	cp -- "${L_SRC}"/src/pipeline/rade_text.cpp "${L_SRC}"/src/pipeline/rade_text.h "${L_SRC}"/src/pipeline/HRA_56_56.h \
		"${L_SRC}"/src/pipeline/ldpc_*.cpp "${L_SRC}"/src/pipeline/ldpc_*.h "${L_ST}/pipeline/"
	for L_F in audio_spin_mutex.h freedv_sanitizers.h; do
		if [[ -f "${L_SRC}/src/util/${L_F}" ]]; then
			cp -- "${L_SRC}/src/util/${L_F}" "${L_ST}/util/"
		fi
	done
	printf '%s\n' '#pragma once' '/* rade_text logs debug output only; not built in */' \
		'#define log_debug(...) ((void)0)' '#define log_info(...) ((void)0)' \
		'#define log_warn(...) ((void)0)' '#define log_error(...) ((void)0)' > "${L_ST}/util/logging/ulog.h"
	for L_F in "${L_ST}"/pipeline/*.cpp; do
		"${G_CXX}" -std=c++20 -O2 -fPIC -w "$@" -I"${L_DIR}/install/include/rade" -c -o "${L_F%.cpp}.o" "${L_F}"
	done
}

#
# Both versions' text into DIR/install/lib/librade_text.a, V2's header as rade/rade_text.h
#

build_text() {
	local L_DIR="$1"
	local L_OUT="${L_DIR}/install"
	local L_RENAME=()
	local L_N

	for L_N in "${C_V1_RENAMES[@]}"; do
		L_RENAME+=("-D${L_N}=${L_N}_v1")
	done
	build_text_one "${L_DIR}" 2.0.0 "${C_FB2_URL}" "${C_FB2_SHA256}"
	build_text_one "${L_DIR}" 1.0.1 "${C_FB1_URL}" "${C_FB1_SHA256}" "${L_RENAME[@]}"
	rm -f -- "${L_OUT}/lib/librade_text.a"
	"${G_AR}" rcs "${L_OUT}/lib/librade_text.a" "${L_DIR}"/text-2.0.0/pipeline/*.o "${L_DIR}"/text-1.0.1/pipeline/*.o
	cp -- "${L_DIR}/text-2.0.0/pipeline/rade_text.h" "${L_OUT}/include/rade/rade_text.h"
	cp -- "${L_DIR}/freedv-backend-2.0.0/LICENSE" "${L_OUT}/LICENSE-freedv-backend.txt"
}

#
# Once both archives and the licences are in DIR/install: the tarballs, sources, builds
# and staging trees removed (2026-12-24, about 300 MB); a rebuild fetches them again
#

tidy() {
	local L_DIR="$1"
	local L_E

	if [[ ! -f "${L_DIR}/install/lib/librade_internal.a" || ! -f "${L_DIR}/install/lib/librade_text.a" ]]; then
		return 0
	fi
	for L_E in "${L_DIR}"/* "${L_DIR}"/.[!.]*; do
		if [[ -e "${L_E}" && "${L_E}" != "${L_DIR}/install" ]]; then
			rm -rf -- "${L_E}"
		fi
	done
}

#
# Main
#

main() {
	local L_DIR

	if [[ $# -lt 1 || $# -gt 2 ]]; then
		printf '%s\n' "usage: tools/rade-build.sh DIR [host|android-arm64]" >&2
		exit 2
	fi
	toolchain "${2:-host}"
	mkdir -p -- "$1"
	L_DIR="$(cd -- "$1" && pwd)"
	if [[ ! -f "${L_DIR}/install/lib/librade_internal.a" ]]; then
		build_rade "${L_DIR}"
	fi
	if [[ ! -f "${L_DIR}/install/lib/librade_text.a" ]]; then
		build_text "${L_DIR}"
	fi
	tidy "${L_DIR}"
	printf '%s\n' "${L_DIR}/install"
}

main "$@"
