#pragma once
#include "segmentmodel.h"
#include <opencv2/core.hpp>

namespace oma::selection {
cv::Mat loadPhoto();
cv::Mat refineEdges(const cv::Mat &photo, const cv::Mat &mask, const cv::Mat &brush, const EdgeSettings &edges);
} // namespace oma::selection
