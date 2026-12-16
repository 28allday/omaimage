#pragma once
#include <array>
#include <memory>
#include <string>
#include <vector>

struct OrtApi;

namespace oma::selection {
using Point = std::array<float, 3>; // Normalized x, y and SAM label (1 includes, 0 excludes).
using Box = std::array<float, 4>;
struct Prompts {
    std::vector<Point> points;
    std::vector<Box> boxes;
};

// Radii, edge offset and Gaussian sigma are in source pixels.
struct EdgeSettings {
    int radius = 0;
    double shift = 0, feather = 0;
    int brushRadius = 0;
};
void refineFiles(const EdgeSettings &edges);
// Expand an 8-bit coverage plane in place for clearing an object.
bool expandForDelete(unsigned char *pixels, int width, int height, int stride, int margin);

// One private worker per draft. Reuse the embedding for all subsequent
// point, box and brush requests against the immutable source.
class Model {
  public:
    Model(const OrtApi &api, const std::string &directory, const std::string &gpu);
    ~Model();
    void locate(const std::string &action, Prompts &prompts);
    void select(const std::string &action, Prompts &prompts);
    std::string backend() const;

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace oma::selection
