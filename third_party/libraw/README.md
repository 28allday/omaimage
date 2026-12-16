# Camera RAW decoder

`LibRaw-0.22.3-library.tar.gz` contains the library source, headers,
build files and notices from the [upstream source release](https://www.libraw.org/data/LibRaw-0.22.3.tar.gz).
OmaImage repacked these files on 16 December 2026 without changing their contents.

- Included library archive SHA-256 `16c3f8943c9f5856006d5687b94161328531436166a141bdd5ea01ebb60c1e17`
- Upstream release SHA-256 `789f3c33466210a1a0907f747a97c715d21bbf4af712f257fcbbd90111b227e4`

OmaImage uses LibRaw under the GNU Lesser General Public License version 2.1.
See `COPYRIGHT`, `LICENSE.LGPL` and `NOTICES` for the included code and credits.

`bin/build` calls `tools/build-raw-decoder` to check the archive and build the
thread-safe shared library with the optional X3F decoder. The executable
finds `raw/libraw_r-omaimage.so.25` relative to itself. No separate installation is required.

To rebuild the shared library independently, unpack this archive into `src`,
create a sibling `build` folder and run these commands there.

```sh
CPPFLAGS=-DUSE_X3FTOOLS CFLAGS='-O2 -pipe -fPIC' CXXFLAGS='-O2 -pipe -fPIC' \
  ../src/configure --disable-static --enable-shared --disable-examples --enable-openmp --enable-lcms
make lib/libraw_r.la 'lib_libraw_r_la_LDFLAGS=-no-undefined -version-info 25:0:0 -release omaimage'
```

The result in `lib/.libs/libraw_r-omaimage.so.25` can be substituted in a
private copy of the bundle under `libexec/omaimage/raw/`. A locally rebuilt
library changes the recorded bundle checksum.
