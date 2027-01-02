#!/usr/bin/env bash
set -euo pipefail

#
# mbelib, the vocoder core/c4fm.c (core addition 96) makes C4FM's speech with, built from
# source (2027-01-02): github.com/szechyjs/mbelib, ISC licence, as its last release 1.3.0 and
# the fixes after it. A static archive of its five C files, linked into the program.
#
# tools/mbe-build.sh DIR [CC [AR [CFLAGS...]]]
#		the tarball and the archive under DIR: DIR/install/include, lib and the licence.
#		CC and AR default to cc and ar
#

readonly C_MBE_COMMIT="9a04ed5c78176a9965f3d43f7aa1b1f5330e771f"
readonly C_MBE_URL="https://github.com/szechyjs/mbelib/archive/${C_MBE_COMMIT}.tar.gz"
# SHA-256 of the archive as downloaded 2027-01-02; a change stops the build
readonly C_MBE_SHA256="c7d6ebbbf3ca44bc10ee0755dede7f74fd65c31d1568d4174f29a68ae2f92278"
readonly C_MBE_FILES=(ambe3600x2400 ambe3600x2450 ecc imbe7200x4400 mbelib)

G_TEMP=""

#
# Remove what an interrupted run left
#

cleanup() {
	if [[ -n "${G_TEMP}" ]]; then
		rm -rf -- "${G_TEMP}"
	fi
}
trap cleanup EXIT

#
# The SHA-256 of FILE: sha256sum (Linux) or shasum (macOS)
#

sha_of() {
	local L_FILE="$1"

	if command -v sha256sum >/dev/null; then
		sha256sum -- "${L_FILE}" | cut -d ' ' -f 1
	else
		shasum -a 256 -- "${L_FILE}" | cut -d ' ' -f 1
	fi
}

#
# The tarball fetched once into FILE and checked
#

fetch() {
	local L_FILE="$1"
	local L_SUM

	if [[ ! -f "${L_FILE}" ]]; then
		printf 'mbe-build: fetching %s\n' "${C_MBE_URL}" >&2
		curl -sSfL -o "${G_TEMP}/mbelib.tar.gz" "${C_MBE_URL}"
		mv -- "${G_TEMP}/mbelib.tar.gz" "${L_FILE}"
	fi
	L_SUM="$(sha_of "${L_FILE}")"
	if [[ "${L_SUM}" != "${C_MBE_SHA256}" ]]; then
		printf 'mbe-build: %s has SHA-256 %s, expected %s\n' "${L_FILE}" "${L_SUM}" "${C_MBE_SHA256}" >&2
		exit 1
	fi
}

#
# Unpack, compile, gather
#

build() {
	local L_DIR="$1"
	local L_CC
	local L_AR="$3"
	read -r -a L_CC <<< "$2"	# "ccache gcc" is two words
	shift 3
	local L_SRC="${G_TEMP}/mbelib-${C_MBE_COMMIT}"
	local L_OUT="${L_DIR}/install"
	local L_NAME
	local L_OBJS=()

	tar -xzf "${L_DIR}/mbelib-${C_MBE_COMMIT}.tar.gz" -C "${G_TEMP}"
	for L_NAME in "${C_MBE_FILES[@]}"; do
		"${L_CC[@]}" -O2 -fPIC -w "$@" -I"${L_SRC}" -c -o "${G_TEMP}/${L_NAME}.o" "${L_SRC}/${L_NAME}.c" >&2
		L_OBJS+=("${G_TEMP}/${L_NAME}.o")
	done
	mkdir -p -- "${L_OUT}/include" "${L_OUT}/lib"
	rm -f -- "${L_OUT}/lib/libmbe.a"
	"${L_AR}" rcs "${L_OUT}/lib/libmbe.a" "${L_OBJS[@]}" >&2
	cp -- "${L_SRC}/mbelib.h" "${L_OUT}/include/"
	cp -- "${L_SRC}/COPYRIGHT" "${L_OUT}/LICENSE-mbelib.txt"
}

main() {
	local L_DIR="${1:-}"
	local L_CC="${2:-cc}"
	local L_AR="${3:-ar}"

	if [[ -z "${L_DIR}" ]]; then
		printf '%s\n' "usage: tools/mbe-build.sh DIR [CC [AR [CFLAGS...]]]" >&2
		exit 2
	fi
	shift
	if [[ "$#" -gt 0 ]]; then shift; fi
	if [[ "$#" -gt 0 ]]; then shift; fi
	mkdir -p -- "${L_DIR}"
	G_TEMP="$(mktemp -d -- "${L_DIR}/mbe.XXXXXX")"
	fetch "${L_DIR}/mbelib-${C_MBE_COMMIT}.tar.gz"
	build "${L_DIR}" "${L_CC}" "${L_AR}" "$@"
	printf '%s\n' "${L_DIR}/install"
}

main "$@"
