# OmaImage licences and credits

## Application source

You may use, modify and redistribute OmaImage under the
[GNU General Public License](LICENSE), version 3 or, at your option,
any later version. OmaImage is provided without warranty. The installed
copy of the licence is `/usr/share/licenses/omaimage/COPYING`.

OmaImage includes work ported from GIMP. The
[text layout](src/core/text/textlayout.cpp) and [font catalogue](src/core/text/fonts.cpp)
credit Spencer Kimball, Peter Mattis, Sven Neumann and Michael Natterer.
The [selection](src/core/selection.cpp) and [snapping](src/core/bridge_snap.inc)
implementations also credit upstream work. Their source notices are retained.

## Bundled components

Each component below retains its own licence. The package installs its
licences and notices in `/usr/share/licenses/omaimage/`. The [system libraries](BUILDING.md)
come from the operating system and retain their own terms.

| Component | Credit and terms |
| --- | --- |
| Interface icons | Lucide Icons and Contributors, ISC. Icons derived from Feather also carry Cole Bemis’s MIT notice. See the [icon list and both licences](src/icons/LICENSE.lucide). |
| RAW decoder | LibRaw 0.22.3, LibRaw LLC. OmaImage uses the [LGPL 2.1](third_party/libraw/LICENSE.LGPL) option. The [source and rebuild instructions](third_party/libraw/README.md), [copyright credits](third_party/libraw/COPYRIGHT) and [BSD notices](third_party/libraw/NOTICES) accompany the shared library. |
| Local model runtime | ONNX Runtime, its [C headers](src/core/worker/onnxruntime/README.md) and WebGPU execution provider by Microsoft Corporation, [MIT](src/core/worker/onnxruntime/LICENSE). The package also includes `/usr/libexec/omaimage/selection/ThirdPartyNotices.txt`. |
| YOLOX Nano | Megvii, Inc. and affiliates, [Apache 2.0](src/core/worker/LICENSE.yolox). |
| SAM 2.1 Hiera Tiny | Meta Platforms, Inc. and affiliates, [Apache 2.0](src/core/worker/LICENSE.sam2). The encoder and decoder are unmodified exports by nrl-ai. |
| LaMa | The [LaMa project](https://github.com/advimman/lama), [Apache 2.0](src/core/worker/LICENSE.lama). OmaImage uses the unmodified [ONNX export by Carve](https://huggingface.co/Carve/LaMa-ONNX). |
| [4x Nomos8k SPAN OTF Medium](https://openmodeldb.info/models/4x-Nomos8k-span-otf-medium) | Helaman (Philip Hofmann), [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). OmaImage converted the checkpoint to a fused FP32 ONNX graph with dynamic image dimensions. The weights were not retrained. [Full licence](src/core/worker/LICENSE.nomos8k). |

The [model notices](src/core/worker/NOTICE) and [component manifest](src/core/worker/selection.json)
record sources, versions and checksums. Optional models are downloaded
separately. Review their individual terms before installation, including the
[terms for SAM 3](https://huggingface.co/facebook/sam3).

## Noise gradient

The [noise gradient implementation](src/psd/noise-gradient.h) credits the
numeric model documented by Seth A. Robinson in Patchy and includes the
[MIT notice](src/psd/noise-gradient.h#L6-L23).
