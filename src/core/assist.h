#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace oma::core::assist {
enum class Task { Subject, Sky, People, Animal, Object, Generate, Edit, Extend };
struct Input {
    Task task = Task::Subject;
    int document = -1, width = 0, height = 0;
    uint64_t revision = 0;
    std::vector<uint8_t> rgba, mask;
    // The snapshot stays at the original resolution. Only the returned
    // pixels include the new canvas margins.
    int left = 0, top = 0, right = 0, bottom = 0;
    bool newDocument = false;
    bool selects() const { return task != Task::Generate && task != Task::Edit && task != Task::Extend; }
    int resultWidth() const { return width + left + right; }
    int resultHeight() const { return height + top + bottom; }
    bool validSize() const {
        if (width < 1 || height < 1 || width > 32768 || height > 32768 ||
            left < 0 || left > 32768 || top < 0 || top > 32768 ||
            right < 0 || right > 32768 || bottom < 0 || bottom > 32768) return false;
        return (task == Task::Extend) == (left + right + top + bottom > 0) &&
               (!newDocument || task == Task::Generate) &&
               resultWidth() <= 32768 && resultHeight() <= 32768 &&
               int64_t(resultWidth()) * resultHeight() <= 32000000;
    }
};
bool capture(Task task, Input &input, std::string &error);
bool apply(const Input &input, const uint8_t *pixels, int stride, std::string &error, bool keepSelection = false,
           const uint8_t *clearPixels = nullptr);
} // namespace oma::core::assist
