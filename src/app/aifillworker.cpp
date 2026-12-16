// Private one-shot helper. No paths or programs are accepted on the pipe.
#include "verifiedruntime.h"
#include "../core/worker/lama.h"
#include <cstdio>

int omaAiFillWorker() try {
    OmaFillHeader header{};
    if (std::fread(&header, sizeof header, 1, stdin) != 1 || header.magic != OMA_LAMA_MAGIC ||
        !header.width || !header.height || header.width > OMA_LAMA_SIDE || header.height > OMA_LAMA_SIDE ||
        header.radius > 512 || (header.radius && header.radius < 8)) return 2;
    std::vector<float> pixels(size_t(header.width) * header.height * 4);
    if (std::fread(pixels.data(), sizeof(float), pixels.size(), stdin) != pixels.size() ||
        std::fgetc(stdin) != EOF) return 2;
    size_t donors = 0;
    for (size_t i = 0; i < pixels.size(); i += 4) {
        for (int c = 0; c < 3; ++c)
            if (!std::isfinite(pixels[i + c])) return 2;
        if (pixels[i + 3] == 1) ++donors;
        else if (pixels[i + 3] != 0) return 2;
    }
    if (donors < 16 || donors == pixels.size() / 4) return 2;
    VerifiedRuntime runtime(VerifiedRuntime::Task::Fill);
    oma::inference::Lama model(*runtime.api, runtime.path, runtime.device);
    if (model.repair(header.width, header.height, pixels)) header.magic = OMA_LAMA_GPU;
    if (std::fwrite(&header, sizeof header, 1, stdout) != 1 ||
        std::fwrite(pixels.data(), sizeof(float), pixels.size(), stdout) != pixels.size() ||
        std::fflush(stdout)) return 5;
    return 0;
} catch (const std::exception &e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
} catch (...) {
    return 6;
}
