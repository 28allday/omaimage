#pragma once
#include <QLibrary>
#include <string>

struct OrtApi;

// Keep the verified library mapped until all of the worker's model handles have been released.
class VerifiedRuntime {
    QLibrary library;
  public:
    enum class Task { Selection, Fill, Upscale };
    explicit VerifiedRuntime(Task task);
    const OrtApi *api = nullptr;
    std::string path;
    std::string device;
};
