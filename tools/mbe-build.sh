#!/usr/bin/env bash
set -euo pipefail

#
# mbelib-neo, the vocoder of C4FM's speech both ways (core/c4fm_voc.c; core additions 96 and
# 98), built from source: github.com/arancormonk/mbelib-neo, release 2.6.16, GPL 2 or later,
# and the FFT it uses, github.com/arancormonk/pffft-neo, as that release pins it. A static
# archive of their plain C files, without the CPU-dependent code. Its TETRA part is left out:
# not used here, and the licence of its tables is not settled. (Until 2027-01-02 this built
# szechyjs/mbelib: no encoder, and it read four bits of each frame in another order than the
# radios' chips.)
#
# tools/mbe-build.sh DIR [CC [AR [CFLAGS...]]]
#		the tarballs and the archive under DIR: DIR/install/include, lib and the licences.
#		CC and AR default to cc and ar
#

readonly C_NEO_VERSION="2.6.16"
readonly C_NEO_COMMIT="4fd42bd0fe379c4cbef8ab7b5a8b6a06c5e11385"
readonly C_FFT_COMMIT="e8596da7ce2b28b325b3224bf95bcf88427aefbb"
readonly C_URL="https://github.com/arancormonk"
# SHA-256 of the archives as downloaded 2027-01-02; a change stops the build
readonly C_NEO_SHA256="e944c3bedce9c7cefeca28761f9404c287f9835bb2b3545d20db5462b2682b4b"
readonly C_FFT_SHA256="db95437f1deb7022cc5c551a35743e94635c6bf9e1124c6ab710a7ba727a7c09"
readonly C_FLAGS=(-std=gnu99 -O2 -fPIC -w -DMBE_STATIC=1 -DPFFFT_STATIC_DEFINE -DPFFFT_SIMD_DISABLE=1)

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
# The tarball of NAME at COMMIT fetched once into DIR, checked and unpacked
#

fetch() {
	local L_DIR="$1"
	local L_NAME="$2"
	local L_COMMIT="$3"
	local L_WANT="$4"
	local L_FILE="${L_DIR}/${L_NAME}-${L_COMMIT}.tar.gz"
	local L_URL="${C_URL}/${L_NAME}/archive/${L_COMMIT}.tar.gz"
	local L_SUM

	if [[ ! -f "${L_FILE}" ]]; then
		printf 'mbe-build: fetching %s\n' "${L_URL}" >&2
		curl -sSfL -o "${G_TEMP}/fetched.tar.gz" "${L_URL}"
		mv -- "${G_TEMP}/fetched.tar.gz" "${L_FILE}"
	fi
	L_SUM="$(sha_of "${L_FILE}")"
	if [[ "${L_SUM}" != "${L_WANT}" ]]; then
		printf 'mbe-build: %s has SHA-256 %s, expected %s\n' "${L_FILE}" "${L_SUM}" "${L_WANT}" >&2
		exit 1
	fi
	tar -xzf "${L_FILE}" -C "${G_TEMP}"
}

#
# Compile, gather
#

build() {
	local L_DIR="$1"
	local L_CC
	local L_AR="$3"
	read -r -a L_CC <<< "$2"	# "ccache gcc" is two words
	shift 3
	local L_NEO="${G_TEMP}/mbelib-neo-${C_NEO_COMMIT}"
	local L_FFT="${G_TEMP}/pffft-neo-${C_FFT_COMMIT}"
	local L_OUT="${L_DIR}/install"
	local L_INC="${L_DIR}/install/include/mbelib-neo"
	local L_FILE
	local L_OBJ
	local L_OBJS=()

	mkdir -p -- "${L_INC}" "${L_OUT}/lib"
	cp -- "${L_NEO}/include/mbelib-neo/mbelib.h" "${L_INC}/"
	sed "s/@PROJECT_VERSION@/${C_NEO_VERSION}/" "${L_NEO}/include/mbelib-neo/version.h.in" > "${L_INC}/version.h"

	for L_FILE in "${L_NEO}"/src/{ambe,core,ecc,imbe}/*.c "${L_FFT}"/src/{pffft,pffft_common}.c; do
		case "${L_FILE}" in
			*_avx2.c) continue ;;
		esac
		L_OBJ="${G_TEMP}/$(basename -- "${L_FILE}" .c).o"
		"${L_CC[@]}" "${C_FLAGS[@]}" "$@" -I"${L_OUT}/include" -I"${L_NEO}" -I"${L_NEO}/src/internal" \
			-I"${L_FFT}/include/pffft" -c -o "${L_OBJ}" "${L_FILE}" >&2
		L_OBJS+=("${L_OBJ}")
	done
	rm -f -- "${L_OUT}/lib/libmbe-neo.a"
	"${L_AR}" rcs "${L_OUT}/lib/libmbe-neo.a" "${L_OBJS[@]}" >&2

	{
		printf 'mbelib-neo %s (%s/mbelib-neo) and pffft-neo (%s/pffft-neo):\n' "${C_NEO_VERSION}" "${C_URL}" "${C_URL}"
		printf '%s\n\n' "GPL 2 or later; parts from mbelib and DSD (ISC) and from PFFFT, as follows."
		cat -- "${L_NEO}/LICENSES/ISC.txt"
		printf '\n'
		cat -- "${L_NEO}/LICENSES/LicenseRef-PFFFT.txt"
		printf '\n'
		cat -- "${L_NEO}/LICENSES/GPL-2.0-or-later.txt"
	} > "${L_OUT}/LICENSE-mbelib-neo.txt"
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
	fetch "${L_DIR}" mbelib-neo "${C_NEO_COMMIT}" "${C_NEO_SHA256}"
	fetch "${L_DIR}" pffft-neo "${C_FFT_COMMIT}" "${C_FFT_SHA256}"
	build "${L_DIR}" "${L_CC}" "${L_AR}" "$@"
	printf '%s\n' "${L_DIR}/install"
}

main "$@"
