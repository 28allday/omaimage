#include "photostack.h"
#include <opencv2/core.hpp>
#include <opencv2/features2d.hpp>
#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace oma::core::photography {
namespace {

using Matrix = cv::Matx33d;

Matrix offset(double x, double y) {
    return {1, 0, x, 0, 1, y, 0, 0, 1};
}

struct Features {
    std::vector<cv::KeyPoint> keys;
    cv::Mat descriptors;
    double scale = 1;
    int width = 0, height = 0;
};

cv::Mat view(const Photo &p) {
    return cv::Mat(p.h, p.w, CV_32FC4, const_cast<float *>(p.pixels.data()));
}

Features features(const Photo &p) {
    Features f;
    f.width = p.w;
    f.height = p.h;
    f.scale = std::min(1., 1800. / std::max(p.w, p.h));
    cv::Mat small = view(p);
    if (f.scale < 1) cv::resize(view(p), small, {}, f.scale, f.scale, cv::INTER_AREA);
    cv::Mat grey(small.size(), CV_8U), mask(small.size(), CV_8U);
    for (int y = 0; y < small.rows; ++y) {
        const auto *row = small.ptr<cv::Vec4f>(y);
        for (int x = 0; x < small.cols; ++x) {
            const auto &v = row[x];
            const float l = .2126f * v[0] + .7152f * v[1] + .0722f * v[2];
            grey.at<uint8_t>(y, x) = cv::saturate_cast<uint8_t>(255.f * std::sqrt(std::max(l, 0.f)));
            mask.at<uint8_t>(y, x) = v[3] > .95f ? 255 : 0;
        }
    }
    cv::erode(mask, mask, cv::Mat(), {-1, -1}, 4);
    cv::SIFT::create(2200, 3, .025)->detectAndCompute(grey, mask, f.keys, f.descriptors);
    return f;
}

// Match in both directions. A low ratio followed by a reciprocal match
// removes the ambiguous repeated patches common in architecture and foliage.
int registration(const Features &from, const Features &to, bool panorama, Matrix &transform) {
    if (from.keys.size() < 8 || to.keys.size() < 8) return 0;
    cv::BFMatcher matcher(cv::NORM_L2);
    std::vector<std::vector<cv::DMatch>> candidates;
    std::vector<cv::DMatch> reverse;
    matcher.knnMatch(from.descriptors, to.descriptors, candidates, 2);
    matcher.match(to.descriptors, from.descriptors, reverse);
    std::vector<cv::Point2f> a, b;
    for (const auto &pair : candidates) {
        if (pair.size() != 2 || pair[0].distance >= .75f * pair[1].distance) continue;
        const auto &m = pair[0];
        if (m.trainIdx < 0 || std::size_t(m.trainIdx) >= reverse.size() || reverse[m.trainIdx].trainIdx != m.queryIdx)
            continue;
        a.push_back(from.keys[m.queryIdx].pt / float(from.scale));
        b.push_back(to.keys[m.trainIdx].pt / float(to.scale));
    }
    if (a.size() < 8) return 0;
    const double tolerance = 2.5 / std::min(from.scale, to.scale);
    cv::Mat mask;
    const cv::Mat fit = panorama ? cv::findHomography(a, b, cv::RANSAC, tolerance, mask)
                                 : cv::estimateAffinePartial2D(a, b, mask, cv::RANSAC, tolerance);
    if (fit.empty() || !cv::checkRange(fit)) return 0;
    const int good = cv::countNonZero(mask);
    if (good < 8 || good < .4 * a.size()) return 0;
    // A straight pixel shift should not soften detail. Require agreement
    // from the inliers before snapping the transform to a whole pixel.
    std::vector<float> xs, ys;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (mask.ptr<uint8_t>()[i]) {
            xs.push_back(b[i].x - a[i].x);
            ys.push_back(b[i].y - a[i].y);
        }
    const auto centre = [](std::vector<float> v) {
        auto mid = v.begin() + v.size() / 2;
        std::nth_element(v.begin(), mid, v.end());
        return std::round(*mid);
    };
    const double dx = centre(xs), dy = centre(ys);
    int exact = 0;
    for (std::size_t i = 0; i < xs.size(); ++i)
        if (std::hypot(xs[i] - dx, ys[i] - dy) < .15) ++exact;
    // Defocus shifts feature centroids. When a well-supported fit stays
    // within a quarter pixel at every corner, preserve the original grid.
    bool nearTranslation = good >= 30 && !panorama;
    if (nearTranslation)
        for (double x : {0., double(from.width)})
            for (double y : {0., double(from.height)}) {
                const double u = fit.at<double>(0, 0) * x + fit.at<double>(0, 1) * y + fit.at<double>(0, 2);
                const double v = fit.at<double>(1, 0) * x + fit.at<double>(1, 1) * y + fit.at<double>(1, 2);
                if (std::hypot(u - x - dx, v - y - dy) > .25) nearTranslation = false;
            }
    if (exact >= .8 * good || nearTranslation)
        transform = offset(dx, dy);
    else {
        transform = Matrix::eye();
        for (int r = 0; r < fit.rows; ++r)
            for (int c = 0; c < fit.cols; ++c)
                transform(r, c) = fit.at<double>(r, c);
    }
    return good;
}

bool mapped(const Photo &p, const Matrix &m, cv::Rect &bounds) {
    double left = 1e7, top = 1e7, right = -1e7, bottom = -1e7;
    for (const double x : {0., double(p.w)})
        for (const double y : {0., double(p.h)}) {
            const auto q = m * cv::Vec3d(x, y, 1);
            if (!(q[2] > .2 && q[2] < 5)) return false;
            const double u = q[0] / q[2], v = q[1] / q[2];
            if (!std::isfinite(u) || !std::isfinite(v) || std::abs(u) > 600000 || std::abs(v) > 600000) return false;
            left = std::min(left, u);
            right = std::max(right, u);
            top = std::min(top, v);
            bottom = std::max(bottom, v);
        }
    const double ratio = (right - left) * (bottom - top) / (double(p.w) * p.h);
    if (ratio < .25 || ratio > 5 || cv::determinant(m) <= 0) return false;
    bounds = {int(std::floor(left)), int(std::floor(top)), int(std::ceil(right) - std::floor(left)),
              int(std::ceil(bottom) - std::floor(top))};
    return true;
}

// Warp associated colour to avoid dark fringes from transparent source
// pixels. Integer translations retain the source samples exactly.
cv::Mat render(const Photo &p, const Matrix &world, const cv::Rect &rect) {
    const Matrix local = offset(-rect.x, -rect.y) * world;
    if (local == Matrix::eye() && rect.width == p.w && rect.height == p.h) return view(p);
    cv::Mat premul = view(p).clone(), out;
    for (int y = 0; y < p.h; ++y) {
        auto *row = premul.ptr<cv::Vec4f>(y);
        for (int x = 0; x < p.w; ++x)
            for (int c = 0; c < 3; ++c)
                row[x][c] *= row[x][3];
    }
    cv::warpPerspective(premul, out, local, rect.size(), cv::INTER_LINEAR, cv::BORDER_CONSTANT);
    for (int y = 0; y < out.rows; ++y) {
        auto *row = out.ptr<cv::Vec4f>(y);
        for (int x = 0; x < out.cols; ++x)
            if (row[x][3] > 0)
                for (int c = 0; c < 3; ++c)
                    row[x][c] /= row[x][3];
    }
    return out;
}

cv::Mat weights(const cv::Mat &image, bool focus) {
    cv::Mat alpha, solid, dist;
    cv::extractChannel(image, alpha, 3);
    cv::compare(alpha, 0.001, solid, cv::CMP_GT);
    cv::copyMakeBorder(solid, solid, 1, 1, 1, 1, cv::BORDER_CONSTANT, cv::Scalar::all(0));
    cv::distanceTransform(solid, dist, cv::DIST_L2, 3);
    dist = dist(cv::Rect(1, 1, image.cols, image.rows));
    if (!focus) {
        cv::min(dist, 128., dist);
        return dist;
    }
    // Use local high-frequency energy at two scales. Suppress transparent
    // borders, which would otherwise win on artificial high contrast.
    cv::Mat grey, base, lap, energy;
    cv::cvtColor(image, grey, cv::COLOR_RGBA2GRAY);
    for (double scale : {.85, 1.8}) {
        cv::GaussianBlur(grey, base, {}, scale);
        cv::Laplacian(base, lap, CV_32F, 3, scale * scale);
        cv::multiply(lap, lap, lap);
        if (energy.empty())
            energy = lap.clone();
        else
            energy += lap;
    }
    energy.setTo(0, dist < 5);
    cv::GaussianBlur(energy, energy, {}, 3.);
    energy += 1e-6;
    cv::multiply(energy, energy, energy);
    cv::GaussianBlur(energy, energy, {}, 1.4);
    return energy;
}

} // namespace

bool compose(const std::vector<Photo> &photos, Mode mode, Result &out, std::string &error,
             const std::function<bool(int, int)> &progress) {
    const int n = int(photos.size());
    error.clear();
    const auto failed = [&](const std::string &reason) {
        error = reason;
        return false;
    };
    const auto stopped = [&](int step) { return progress && !progress(step, n * 2 + 1); };
    if (n < 2 || n > 16) return failed("Select between 2 and 16 photographs.");
    const char *tooLarge = "This stack exceeds the working memory limit. Try fewer or smaller photographs.";
    std::size_t total = 0;
    for (const Photo &p : photos) {
        if (p.w < 1 || p.h < 1 || p.w > 100000 || p.h > 100000 || p.pixels.size() != std::size_t(p.w) * p.h * 4)
            return failed("A selected layer has no usable pixels.");
        total += p.pixels.size() / 4;
        if (total > 64000000) return failed(tooLarge);
    }
    try {
        std::vector<Matrix> transforms(n);
        std::vector<cv::Rect> rects(n);
        std::vector<Features> keys;
        const bool registerImages = mode != Mode::Blend;
        for (int i = 0; i < n; ++i) {
            if (stopped(i)) return failed("Cancelled.");
            const Photo &p = photos[i];
            transforms[i] = offset(p.x, p.y);
            if (registerImages) keys.push_back(features(p));
        }
        // Extend the connected set one photograph at a time. In a wide
        // panorama the final frame can have no points in common with the first.
        if (registerImages) {
            std::vector<bool> placed(n, false);
            placed[0] = true;
            std::vector<int> strength(n, 0);
            int anchor = 0;
            for (int k = 1; k < n; ++k) {
                if (stopped(n)) return failed("Cancelled.");
                int best = -1;
                for (int i = 1; i < n; ++i)
                    if (!placed[i]) {
                        Matrix relative;
                        const int score = registration(keys[i], keys[anchor], mode == Mode::Panorama, relative);
                        if (score > strength[i]) {
                            const auto m = transforms[anchor] * relative;
                            if (mapped(photos[i], m, rects[i])) {
                                transforms[i] = m;
                                strength[i] = score;
                            }
                        }
                        if (strength[i] && (best < 0 || strength[i] > strength[best])) best = i;
                    }
                if (best < 0)
                    return failed("No reliable overlap between all photographs. Select images with more shared detail.");
                placed[best] = true;
                anchor = best;
            }
        }
        cv::Rect all;
        std::size_t warped = 0;
        for (int i = 0; i < n; ++i) {
            if (!mapped(photos[i], transforms[i], rects[i]))
                return failed("The alignment would distort a photograph too far.");
            all |= rects[i];
            warped += std::size_t(rects[i].width) * rects[i].height;
        }
        if (std::size_t(all.width) * all.height > 32000000 || warped > 96000000) return failed(tooLarge);
        Result result{all.x, all.y, all.width, all.height, {}};
        const bool align = mode == Mode::Align;
        cv::Mat colour, weight;
        if (!align) {
            result.layers.push_back(
                {all.x, all.y, all.width, all.height, std::vector<float>(std::size_t(all.width) * all.height * 4)});
            colour = view(result.layers.front());
            weight = cv::Mat::zeros(all.size(), CV_32F);
        }
        for (int i = 0; i < n; ++i) {
            if (stopped(n + i + 1)) return failed("Cancelled.");
            const auto &r = rects[i];
            const cv::Mat image = render(photos[i], transforms[i], r);
            if (align) {
                result.layers.push_back({r.x, r.y, r.width, r.height, {}});
                result.layers.back().pixels.assign(image.ptr<float>(), image.ptr<float>() + image.total() * 4);
                continue;
            }
            const cv::Mat w = weights(image, mode == Mode::Focus);
            for (int y = 0; y < image.rows; ++y) {
                const auto *row = image.ptr<cv::Vec4f>(y);
                auto *dst = colour.ptr<cv::Vec4f>(y + r.y - all.y) + (r.x - all.x);
                auto *sum = weight.ptr<float>(y + r.y - all.y) + (r.x - all.x);
                for (int x = 0; x < image.cols; ++x) {
                    const float a = std::clamp(row[x][3], 0.f, 1.f);
                    if (a <= 0) continue;
                    const float amount = std::max(w.at<float>(y, x), 1e-15f) * a;
                    sum[x] += amount;
                    const float share = amount / sum[x];
                    for (int c = 0; c < 3; ++c)
                        dst[x][c] += (row[x][c] - dst[x][c]) * share;
                    dst[x][3] = std::max(dst[x][3], a);
                }
            }
        }
        if (stopped(2 * n + 1)) return failed("Cancelled.");
        out = std::move(result);
        return true;
    } catch (const cv::Exception &) {
        return failed("Unable to align or blend these photographs.");
    } catch (const std::bad_alloc &) {
        return failed(tooLarge);
    }
}
} // namespace oma::core::photography
