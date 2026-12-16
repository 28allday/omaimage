#pragma once
#include "document.h"
#include <array>
#include <string>
#include <vector>

namespace oma::core::printing {
using Profile = std::vector<uint8_t>;
using Tick = std::function<bool(double)>;
enum Model { CMYK = 4, Lab = 9 };
struct Ink {
    std::string name;
    int solidity = 100;
    std::array<double, 3> colour{};
};
struct Page {
    int w = 0, h = 0;
    double dpiX = 72, dpiY = 72;
    Profile profile;
    Surface plates; // PSD sample convention, C M Y K = 1 - ink
    std::vector<SavedChannelPtr> spots;
};

Profile profileOf(const DocumentState &state);
// A print copy is independent of the editable original. Existing single
// native layers retain all original samples, including out-of-gamut Lab.
bool copyForPrint(const DocumentState &source, int id, Model mode, const Profile &profile, int depth, DocumentState &out,
                  std::string &error, const Tick &tick = {});
// Explicit plate values are CMYK 0..100; Lab L 0..100 and a,b -128..127.
// Paint through the selection or across the active layer if there is none.
bool setPlate(DocumentState &state, int id, int channel, double value, std::string &error, const Tick &tick = {});
bool spot(DocumentState &state, int id, const Ink &ink, bool replaceCoverage, std::string &error);
bool separate(const DocumentState &source, const Profile &outputProfile, Page &page, std::string &error,
              const Tick &tick = {});
bool pdf(const Page &page, bool separations, std::vector<uint8_t> &output, std::string &error, const Tick &tick = {});
} // namespace oma::core::printing

namespace oma::core::printing {
struct Job {
    enum Action { Inspect, Copy, Paint, InkSettings, Output } action = Inspect;
    int document = -1, layer = -1, depth = 16, channel = 0, inkId = -1;
    Model model = CMYK;
    Profile profile;
    double value = 0;
    Ink ink;
    bool replace = false, separations = false;
};
struct Report {
    int model = 0, depth = 0;
    bool tagged = false;
    std::vector<std::pair<int, Ink>> inks;
    std::vector<uint8_t> output;
};
bool runJob(const Job &job, Report &result, std::string &error);
} // namespace oma::core::printing
