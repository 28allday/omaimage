// Local selection matting runs on the captured composite, in source pixels.
// The worker receives no project handle or user-supplied filenames.
#include "selectionedge.h"
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace oma::selection {
namespace {
// Weighted variant of OmaRAW's RGB guided filter (He et al., ECCV 2010,
// eqs. 14–16). The halo covers the certainty, fit and coefficient windows,
// so even a 32 MP source does not need full-frame covariance buffers.
void guideEdges(const cv::Mat &photo, const cv::Mat &mask, cv::Mat &result, int radius, const cv::Mat &brush) {
    if (!radius) return;
    const cv::Size window(2 * radius + 1, 2 * radius + 1);
    constexpr float regularization = .0008f;
    auto mean = [&](const cv::Mat &v) {
        cv::Mat result;
        cv::boxFilter(v, result, CV_32F, window, {-1, -1}, true, cv::BORDER_REPLICATE);
        return result;
    };
    const cv::Rect bounds(0, 0, photo.cols, photo.rows);
    for (int y = 0; y < photo.rows; y += 384) {
        for (int x = 0; x < photo.cols; x += 512) {
            const auto tile = cv::Rect(x, y, 512, 384) & bounds;
            if (!brush.empty() && !cv::countNonZero(brush(tile))) continue;
            const int pad = 3 * radius;
            const auto region = cv::Rect(x - pad, y - pad, tile.width + 2 * pad, tile.height + 2 * pad) & bounds;
            cv::Mat binary = mask(region) >= 128;
            const auto count = size_t(cv::countNonZero(binary));
            if (!count || count == binary.total()) continue;
            // A hard model outline is least reliable at its boundary.
            // Fit foreground and background colours mainly from either side
            // of that band, keeping a small weight for narrow features.
            const cv::Mat neighbours = mean(binary) * (1.f / 255);
            const cv::Mat certainty = neighbours * 2 - 1;
            const cv::Mat weight = certainty.mul(certainty) + .04f;
            const cv::Mat total = mean(weight);
            auto weighted = [&](const cv::Mat &v) -> cv::Mat {
                return mean(v.mul(weight)) / total;
            };
            cv::Mat guide, coverage;
            photo(region).convertTo(guide, CV_32F, 1. / 255.);
            mask(region).convertTo(coverage, CV_32F, 1. / 255.);
            std::array<cv::Mat, 3> channels, avg, cross;
            cv::split(guide, channels.data());
            auto alpha = weighted(coverage);
            std::array<std::array<cv::Mat, 3>, 3> covariance;
            for (int i = 0; i < 3; ++i) avg[i] = weighted(channels[i]);
            for (int i = 0; i < 3; ++i) {
                for (int j = i; j < 3; ++j) {
                    cv::Mat c = weighted(channels[i].mul(channels[j])) - avg[i].mul(avg[j]);
                    if (i == j) c += regularization;
                    covariance[i][j] = covariance[j][i] = c;
                }
                cross[i] = weighted(channels[i].mul(coverage)) - avg[i].mul(alpha);
            }
            cv::Mat coeff(guide.size(), CV_32FC4), score(guide.size(), CV_32F);
            for (int row = 0; row < guide.rows; ++row) {
                auto *dst = coeff.ptr<cv::Vec4f>(row);
                auto *reliability = score.ptr<float>(row);
                for (int col = 0; col < guide.cols; ++col) {
                    const float t = alpha.at<float>(row, col);
                    if (t <= 0 || t >= 1) {
                        reliability[col] = .01f;
                        dst[col] = {0, 0, 0, t * reliability[col]};
                        continue;
                    }
                    cv::Matx33f matrix;
                    cv::Vec3f v, mu;
                    for (int i = 0; i < 3; ++i) {
                        mu[i] = avg[i].at<float>(row, col);
                        v[i] = cross[i].at<float>(row, col);
                        for (int j = 0; j < 3; ++j) matrix(i, j) = covariance[i][j].at<float>(row, col);
                    }
                    const auto a = matrix.inv() * v;
                    // Prefer windows whose colours explain the mask. The
                    // maximum variance of coverage in [0,1] is one quarter.
                    reliability[col] = .01f + std::max(0.f, 4 * a.dot(v));
                    dst[col] = cv::Vec4f(a[0], a[1], a[2], t - a.dot(mu)) * reliability[col];
                }
            }
            const auto smooth = mean(coeff), support = mean(score);
            // A half-pixel transition also smooths stair steps where
            // the photograph contains too little contrast to guide us.
            cv::Mat antialias;
            cv::GaussianBlur(coverage, antialias, {5, 5}, .65, .65, cv::BORDER_REPLICATE);
            for (int row = y; row < y + tile.height; ++row) {
                auto *dst = result.ptr<uchar>(row);
                for (int col = x; col < x + tile.width; ++col) {
                    const cv::Point p(col - region.x, row - region.y);
                    const auto n = neighbours.at<float>(p);
                    if (n <= 0 || n >= 1) continue;
                    const int amount = brush.empty() ? 255 : brush.at<uchar>(row, col);
                    if (!amount) continue;
                    const float trace = covariance[0][0].at<float>(p) + covariance[1][1].at<float>(p) +
                                        covariance[2][2].at<float>(p);
                    const auto a = smooth.at<cv::Vec4f>(p);
                    const auto rgb = guide.at<cv::Vec3f>(p);
                    const float edge = a.dot({rgb[0], rgb[1], rgb[2], 1}) / support.at<float>(p);
                    if (!std::isfinite(edge)) throw std::runtime_error("Cannot refine these edges.");
                    const float guided = std::clamp((edge - .12f) / .76f, 0.f, 1.f);
                    // Fall back to a narrow antialias at weak or uncorrelated
                    // edges. Taper the outer band to avoid a second contour.
                    const float contrast = std::clamp((trace - 3 * regularization) / .006f, 0.f, 1.f);
                    const float fit = std::clamp((support.at<float>(p) - .04f) * 4.f, 0.f, 1.f);
                    const float band = std::clamp((std::min(n, 1 - n) - .015f) * 8, 0.f, 1.f);
                    const float confidence = std::min(contrast, fit) * band;
                    const float refined = confidence * guided + (1 - confidence) * antialias.at<float>(p);
                    dst[col] = cv::saturate_cast<uchar>(refined * amount + dst[col] * ((255 - amount) / 255.f));
                }
            }
        }
    }
}

void shiftEdge(cv::Mat &mask, double shift) {
    const auto offset = [&](int amount) {
        if (!amount) return mask;
        cv::Mat result;
        const int size = 2 * amount + 1;
        auto kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, {size, size});
        cv::morphologyEx(mask, result, shift < 0 ? cv::MORPH_ERODE : cv::MORPH_DILATE, kernel);
        return result;
    };
    const int whole = int(std::abs(shift));
    const double fraction = std::abs(shift) - whole;
    if (fraction) cv::addWeighted(offset(whole), 1 - fraction, offset(whole + 1), fraction, 0, mask);
    else mask = offset(whole);
}

// Predictions for an object clipped by the photograph can trail off in
// the last few rows or columns. Close only short notches with full erase
// coverage on both sides and all the way across their inner edge. Open
// gaps (e.g. between two people) and the rest of the contour stay put.
void cleanFrameEdge(cv::Mat &plane, int margin) {
    const int depth = std::min({2 * margin, 4, plane.cols - 1, plane.rows - 1});
    auto scan = [depth](int length, auto at) {
        for (int d = depth - 1; d >= 0; --d) {
            int left = -1;
            for (int i = 0; i < length; ++i) {
                if (at(i, d) == 255) {
                    if (left >= 0 && i - left - 1 <= 2 * depth + 1)
                        for (int x = left + 1; x < i; ++x) at(x, d) = 255;
                    left = i;
                } else if (at(i, d + 1) != 255) left = -1;
            }
        }
    };
    scan(plane.cols, [&](int x, int d) -> uchar & { return plane.at<uchar>(d, x); });
    scan(plane.cols, [&](int x, int d) -> uchar & { return plane.at<uchar>(plane.rows - 1 - d, x); });
    scan(plane.rows, [&](int y, int d) -> uchar & { return plane.at<uchar>(y, d); });
    scan(plane.rows, [&](int y, int d) -> uchar & { return plane.at<uchar>(y, plane.cols - 1 - d); });
}
} // namespace

cv::Mat loadPhoto() {
    cv::setNumThreads(2);
    auto photo = cv::imread("source.ppm", cv::IMREAD_COLOR);
    if (photo.empty() || photo.total() > 32000000 || photo.cols > 32768 || photo.rows > 32768)
        throw std::runtime_error("Cannot read the preview photograph.");
    return photo;
}

cv::Mat refineEdges(const cv::Mat &photo, const cv::Mat &mask, const cv::Mat &brush, const EdgeSettings &edges) {
    if (photo.empty() || photo.type() != CV_8UC3 || mask.type() != CV_8UC1 || mask.size() != photo.size() ||
        (edges.brushRadius && (brush.type() != CV_8UC1 || brush.size() != photo.size())))
        throw std::runtime_error("Missing selection for edge refinement.");
    if (edges.radius < 0 || edges.radius > 32 || edges.brushRadius < 0 || edges.brushRadius > 48 ||
        !std::isfinite(edges.shift) || std::abs(edges.shift) > 8 ||
        !std::isfinite(edges.feather) || edges.feather < 0 || edges.feather > 8)
        throw std::runtime_error("Invalid edge settings.");
    cv::Mat result = mask.clone();
    guideEdges(photo, mask, result, edges.radius, {});
    if (edges.brushRadius) {
        cv::Mat blend;
        cv::GaussianBlur(brush, blend, {5, 5}, 1., 1., cv::BORDER_REPLICATE);
        cv::min(blend, brush, blend); // Never edit pixels outside the stroke.
        guideEdges(photo, mask, result, edges.brushRadius, blend);
    }
    if (!cv::countNonZero(result >= 128)) result = mask.clone();
    if (edges.shift) shiftEdge(result, edges.shift);
    if (edges.feather) cv::GaussianBlur(result, result, {}, edges.feather, edges.feather, cv::BORDER_REPLICATE);
    return result;
}

bool expandForDelete(unsigned char *pixels, int width, int height, int stride, int margin) {
    if (!pixels || width <= 0 || height <= 0 || stride < width || margin < 0 || margin > 8) return false;
    if (margin == 0) return true;
    try {
        // The photograph already contains mixed foreground/background
        // colours. A proportional erase alone leaves some foreground in
        // those pixels. Take full coverage through the rim and keep a
        // short antialiased transition on the background side.
        cv::Mat plane(height, width, CV_8UC1, pixels, stride);
        const int side = 2 * margin + 1;
        cv::dilate(plane, plane, cv::getStructuringElement(cv::MORPH_ELLIPSE, {side, side}));
        plane.convertTo(plane, CV_8U, 2.);
        cleanFrameEdge(plane, margin);
        return true;
    } catch (const cv::Exception &) {
        return false;
    }
}

void refineFiles(const EdgeSettings &edges) {
    const auto photo = loadPhoto();
    const auto mask = cv::imread("current.pgm", cv::IMREAD_GRAYSCALE);
    const auto brush = edges.brushRadius ? cv::imread("detail.pgm", cv::IMREAD_GRAYSCALE) : cv::Mat{};
    auto result = refineEdges(photo, mask, brush, edges);
    if (!cv::imwrite("result.pgm", result)) throw std::runtime_error("Cannot write the refined mask.");
}
} // namespace oma::selection
