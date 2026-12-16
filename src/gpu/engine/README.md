# OmaImage GPU engine

OmaImage's own GPU engine, built into the application. Float image
pipelines with a CPU reference for every operation (affine RGB matrices,
exposure, separable Gaussian blur, straight-alpha compositing and
OpenColorIO colour transforms), Vulkan compute through libplacebo as the
accelerator, and a Qt Quick interface adapter that probes Vulkan in a child
process before any document is opened and restarts the application in
software rendering after a late renderer failure.

Automatic processing stays on the CPU until the same pipeline and size pass
float parity and are at least 15% faster end to end, uploads and the final
download included. Shader, allocation and device failures replay the whole
chain from the original pixels on the CPU. One context serialises its GPU
work, reuses two intermediates and a foreground texture, and caches OCIO
shaders and LUTs; the default resource budget is 512 MiB.

The engine is part of OmaImage and is licensed under [GPL-3.0-or-later](../../../LICENSE).
