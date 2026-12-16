#include "photowarp.h"
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#if CV_VERSION_MAJOR >= 5
#include <opencv2/geometry/2d.hpp>
#endif
#include <algorithm>
#include <cmath>
#include <numeric>

namespace oma::core::photography {
namespace {
using Point = cv::Point2d;

bool stopped(const Tick &tick, double fraction) {
    return tick && !tick(fraction);
}

// Inverse rigid moving least squares. Average translations and local
// rotations without shrinking the region around a pin. A single pin is a
// translation. Coincident samples take their pin's exact source position.
Point puppetPoint(Point q, const std::vector<Point> &anchors, const std::vector<Point> &targets) {
    double weights[32] = {};
    double sum = 0;
    Point from{}, to{};
    for (std::size_t i = 0; i < anchors.size(); ++i) {
        const auto delta = q - targets[i];
        const double d2 = delta.dot(delta);
        if (d2 < 1e-12) return anchors[i];
        weights[i] = 1. / d2;
        sum += weights[i];
        from += anchors[i] * weights[i];
        to += targets[i] * weights[i];
    }
    from *= 1. / sum;
    to *= 1. / sum;
    double dot = 0, cross = 0;
    for (std::size_t i = 0; i < anchors.size(); ++i) {
        const auto a = anchors[i] - from, b = targets[i] - to;
        dot += weights[i] * b.dot(a);
        cross += weights[i] * b.cross(a);
    }
    const auto r = q - to;
    const double magnitude = std::hypot(dot, cross);
    if (magnitude < 1e-12) return from + r;
    return from + Point(dot * r.x - cross * r.y, cross * r.x + dot * r.y) * (1. / magnitude);
}

bool puppet(const cv::Mat &src, const std::vector<Point> &from, const std::vector<Point> &to, cv::Mat &dst,
            const Tick &tick) {
    dst.create(src.size(), src.type());
    // Build the inverse mapping in strips, limiting memory even on tall layers.
    for (int y = 0; y < src.rows; y += 32) {
        if (stopped(tick, .1 + .8 * y / src.rows)) return false;
        const int rows = std::min(32, src.rows - y);
        cv::Mat mesh(rows, src.cols, CV_32FC2);
        for (int r = 0; r < rows; ++r) {
            auto *row = mesh.ptr<cv::Vec2f>(r);
            for (int x = 0; x < src.cols; ++x) {
                const auto p = puppetPoint({double(x), double(y + r)}, from, to);
                row[x] = cv::Vec2f(float(p.x), float(p.y));
            }
        }
        cv::Mat band = dst.rowRange(y, y + rows);
        cv::remap(src, band, mesh, cv::Mat(), cv::INTER_LINEAR, cv::BORDER_CONSTANT);
    }
    return true;
}

bool perspective(const cv::Mat &src, const std::vector<Point> &from, const std::vector<Point> &to, cv::Mat &dst,
                 const Tick &tick) {
    const int columns = int(from.size()) / 2;
    dst = cv::Mat::zeros(src.size(), src.type());
    for (int col = 0; col < columns - 1; ++col) {
        if (stopped(tick, .15 + .65 * col / (columns - 1))) return false;
        std::vector<cv::Point2f> a, b;
        std::vector<cv::Point> polygon;
        for (int i : {col, col + 1, col + 1 + columns, col + columns}) {
            a.push_back(from[i]);
            b.push_back(to[i]);
            polygon.emplace_back(cvRound(to[i].x), cvRound(to[i].y));
        }
        if (!cv::isContourConvex(a) || !cv::isContourConvex(b) || cv::contourArea(a, true) < 1 ||
            cv::contourArea(b, true) < 1)
            return false;
        const auto transform = cv::getPerspectiveTransform(a, b);
        if (!cv::checkRange(transform)) return false;
        cv::Mat plane;
        cv::warpPerspective(src, plane, transform, src.size(), cv::INTER_LINEAR, cv::BORDER_CONSTANT);
        // Adjacent planes share the endpoints of the dividing edge and
        // partition the output. Never paint the other half's extrapolation.
        cv::Mat mask = cv::Mat::zeros(src.size(), CV_8U);
        cv::fillConvexPoly(mask, polygon, cv::Scalar(255));
        plane.copyTo(dst, mask);
    }
    return true;
}

float distance(const cv::Vec4f &a, const cv::Vec4f &b) {
    const auto diff = a - b;
    return std::abs(diff[0]) * .3f + std::abs(diff[1]) * .6f + std::abs(diff[2]) * .1f + std::abs(diff[3]);
}

// One pass of forward-energy seam carving. In addition to existing
// gradients, charge for new edges created by joining the two sides.
// Work on disjoint paths in batches, updating energy after each batch.
cv::Mat seams(const cv::Mat &src, int target) {
    const int w = src.cols, h = src.rows;
    const bool grow = target > w;
    const int cap = std::min(std::abs(w - target), std::max(1, w / 24));
    std::vector<float> cost(w), previous(w);
    cv::Mat parent(h, w, CV_8S);
    for (int y = 0; y < h; ++y) {
        const auto *row = src.ptr<cv::Vec4f>(y), *above = src.ptr<cv::Vec4f>(std::max(0, y - 1));
        const auto *below = src.ptr<cv::Vec4f>(std::min(h - 1, y + 1));
        for (int x = 0; x < w; ++x) {
            const auto &left = row[std::max(0, x - 1)], &right = row[std::min(x + 1, w - 1)];
            float best = previous[x];
            int direction = 0;
            if (y && x > 0) {
                const auto l = previous[x - 1] + distance(above[x], left);
                if (l < best) {
                    best = l;
                    direction = -1;
                }
            }
            if (y && x < w - 1) {
                const auto r = previous[x + 1] + distance(above[x], right);
                if (r < best) {
                    best = r;
                    direction = 1;
                }
            }
            parent.at<signed char>(y, x) = direction;
            cost[x] = best + distance(left, right) + .5f * distance(above[x], below[x]) +
                      .5f * (distance(left, row[x]) + distance(row[x], right));
        }
        previous.swap(cost);
    }
    cv::Mat used = cv::Mat::zeros(h, w, CV_8U);
    std::vector<int> order(w), path(h);
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return previous[a] < previous[b]; });
    int count = 0;
    for (int x : order) {
        int column = x;
        bool available = true;
        for (int y = h - 1; y >= 0; --y) {
            if (used.at<unsigned char>(y, column)) {
                available = false;
                break;
            }
            path[y] = column;
            column += parent.at<signed char>(y, column);
        }
        if (!available) continue;
        for (int y = 0; y < h; ++y)
            used.at<unsigned char>(y, path[y]) = 1;
        if (++count == cap) break;
    }
    cv::Mat out(h, w + (grow ? count : -count), src.type());
    for (int y = 0; y < h; ++y) {
        const auto *row = src.ptr<cv::Vec4f>(y);
        auto *write = out.ptr<cv::Vec4f>(y);
        for (int x = 0; x < w; ++x) {
            const bool chosen = used.at<unsigned char>(y, x);
            if (grow || !chosen) *write++ = row[x];
            if (grow && chosen) *write++ = (row[x] + row[std::min(w - 1, x + 1)]) * .5f;
        }
    }
    return out;
}
} // namespace

bool deform(const Photo &source, const Deformation &op, Photo &output, std::string &error, int previewSize,
            const Tick &tick) {
    error.clear();
    const auto fail = [&](const char *s) {
        error = s;
        return false;
    };
    if (source.w < 2 || source.h < 2 || source.w > 30000 || source.h > 30000 ||
        std::size_t(source.w) * source.h > 32000000 || source.pixels.size() != std::size_t(source.w) * source.h * 4)
        return fail("Choose a photograph between 2 pixels and 32 megapixels.");
    if (op.kind == Deformation::Scale &&
        (op.width < (source.w + 1) / 2 || op.height < (source.h + 1) / 2 || op.width > source.w * 3 / 2 ||
         op.height > source.h * 3 / 2 || op.width > 30000 || op.height > 30000 ||
         std::size_t(op.width) * op.height > 32000000 ||
         std::size_t(std::max(source.w, op.width)) * std::max(source.h, op.height) > 48000000))
        return fail("Use dimensions from 50% to 150% of the original, up to 32 megapixels.");
    if (op.kind == Deformation::Puppet && (op.pins.empty() || op.pins.size() > 32))
        return fail("Place between 1 and 32 pins.");
    if (op.kind == Deformation::Perspective && op.pins.size() != 4 && op.pins.size() != 6)
        return fail("Use four corners or six for two connected planes.");
    if (op.pins.size() > 32) return fail("Too many controls.");
    try {
        if (stopped(tick, 0)) return fail("Cancelled.");
        const double ratio = previewSize > 0 ? std::min(1., double(previewSize) / std::max(source.w, source.h)) : 1.;
        const int w = std::max(2, int(std::round(ratio * source.w))), h = std::max(2, int(std::round(ratio * source.h)));
        std::vector<Point> from, to;
        for (const auto &pin : op.pins) {
            for (double axis : pin)
                if (!std::isfinite(axis) || axis < 0 || axis > 1) return fail("Place the pins inside the photograph.");
            const Point a(pin[0] * (w - 1), pin[1] * (h - 1)), b(pin[2] * (w - 1), pin[3] * (h - 1));
            for (std::size_t i = 0; i < from.size(); ++i)
                if (cv::norm(a - from[i]) < .5 || cv::norm(b - to[i]) < .5) return fail("Move overlapping pins apart.");
            from.push_back(a);
            to.push_back(b);
        }
        cv::Mat src(source.h, source.w, CV_32FC4, const_cast<float *>(source.pixels.data())), image;
        cv::Mat premul = src.clone();
        for (int y = 0; y < src.rows; ++y) {
            auto *row = premul.ptr<cv::Vec4f>(y);
            for (int x = 0; x < src.cols; ++x)
                for (int c = 0; c < 3; ++c)
                    row[x][c] *= row[x][3];
        }
        if (ratio < 1) cv::resize(premul, premul, {w, h}, 0, 0, cv::INTER_AREA);
        if (stopped(tick, .1)) return fail("Cancelled.");
        if (op.kind == Deformation::Puppet) {
            if (!puppet(premul, from, to, image, tick)) return fail("Cancelled.");
        } else if (op.kind == Deformation::Perspective) {
            if (!perspective(premul, from, to, image, tick))
                return fail(stopped(tick, .9) ? "Cancelled." : "Keep each plane convex and its corners in order.");
        } else if (op.kind == Deformation::Scale) {
            const int targetW = std::max(1, int(std::round(op.width * ratio)));
            const int targetH = std::max(1, int(std::round(op.height * ratio)));
            const double total = std::max(1, std::abs(w - targetW) + std::abs(h - targetH));
            image = std::move(premul);
            for (int axis = 0; axis < 2; ++axis) {
                const int target = axis ? targetH : targetW;
                if (axis && image.rows == target) break;
                if (axis) cv::transpose(image, image);
                while (image.cols != target) {
                    const int remaining = std::abs(image.cols - target) + (axis ? 0 : std::abs(h - targetH));
                    if (stopped(tick, .9 - .8 * remaining / total)) return fail("Cancelled.");
                    image = seams(image, target);
                }
                if (axis) cv::transpose(image, image);
            }
        } else if (op.kind == Deformation::Original)
            image = std::move(premul);
        else
            return fail("Unknown transformation.");
        Photo result{source.x, source.y, image.cols, image.rows, {}};
        result.pixels.resize(image.total() * 4);
        for (int y = 0; y < image.rows; ++y) {
            const auto *row = image.ptr<cv::Vec4f>(y);
            auto *dst = result.pixels.data() + std::size_t(y) * image.cols * 4;
            for (int x = 0; x < image.cols; ++x, dst += 4) {
                const auto &p = row[x];
                if (p[3] > 0)
                    for (int c = 0; c < 3; ++c)
                        dst[c] = p[c] / p[3];
                dst[3] = p[3];
            }
        }
        if (stopped(tick, 1)) return fail("Cancelled.");
        output = std::move(result);
        return true;
    } catch (const cv::Exception &) {
        return fail("This photograph could not be transformed.");
    } catch (const std::bad_alloc &) {
        return fail("Not enough memory to transform this photograph.");
    }
}
} // namespace oma::core::photography
