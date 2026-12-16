# Build OmaImage

Use a full checkout on an up-to-date x86_64 Omarchy or Arch Linux system.
For the ready-made package, see [Install](README.md#install).

## Dependencies

OmaImage builds its own engine. Install Qt 6 (including
its matching private GUI headers, Shader Tools and the TIFF and WebP plugins
in `qt6-imageformats`), OpenColorIO, OpenEXR, libjpeg,
Lensfun, libjxl, zlib, OpenCV with DNN, image codecs, features, geometry and FLANN,
Little CMS, TIFF, libwebp and libwebpmux, Pango, HarfBuzz, FreeType and
fontconfig. The build needs C/C++ compilers, Python, clang, CMake, qmake6 and
pkg-config. The build compiles the [included LibRaw source](third_party/libraw/README.md)
with X3F support. Vulkan headers and libplacebo support the optional GPU module.

## Build and run

From the project root, run

```sh
bin/build
bin/install-selection-model --download
bin/run
```

The model installer verifies the files listed in the [runtime manifest](src/core/worker/selection.json).
For an offline build, use `bin/install-selection-model --from-dir DIRECTORY` with
the matching files. The upscaler is included in the repository.
Optional models are available through **Help → Local AI Setup**.

Use `OMAIMAGE_BUILD_JOBS=3 bin/build` to limit parallel jobs. Development builds
use mold when available. Set `OMAIMAGE_MOLD=0` to use the default linker.

## Build the Arch package

From a clean checkout, run

```sh
OMAIMAGE_PACKAGE=1 bin/build
bin/install-selection-model --download
bin/package-local
```

This uses the standard linker. The package builder needs `patchelf`, `objcopy`
and `pacman`. Open the printed directory containing `PKGBUILD` and
`omaimage-local.tar.gz` and run `makepkg` as a regular user. The package
version includes the Git revision count and abbreviated commit ID.

See the [application licence](LICENSE) and [third-party notices](THIRD_PARTY.md).
