# shellcheck shell=bash
# Source from the Bash build scripts. Only pass flags when linking.
# Package builds and OMAIMAGE_MOLD=0 use the toolchain's standard linker.
oma_link_flags=()
oma_qmake_flags=()
oma_cmake_linker=DEFAULT
if [[ ${OMAIMAGE_PACKAGE:-0} == 0 && ${OMAIMAGE_RELEASE:-0} == 0 && ${OMAIMAGE_MOLD:-1} != 0 ]] && command -v mold >/dev/null 2>&1; then
  oma_link_flags=(-fuse-ld=mold)
  oma_qmake_flags=(QMAKE_LFLAGS+=-fuse-ld=mold)
  oma_cmake_linker=MOLD
fi
