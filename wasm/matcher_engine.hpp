#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace ttweb {

struct IndexEntry {
    std::string id;
    uint64_t phash = 0;
    uint64_t dhash = 0;
    int32_t norm_width = 0;
    int32_t norm_height = 0;
    std::array<float, 32> color_hist{};
    std::array<uint8_t, 256> tiny_gray{};
    cv::Mat ref_gray; // aspect-preserving <=96px grayscale reference for aligned SSIM/NCC & fallback
    std::vector<cv::Point2f> kp_pts;
    cv::Mat descriptors; // CV_8U [N x 32]
};

struct MatchResult {
    bool found = false;
    std::string id;
    double confidence = 0.0;
    int inliers = 0;
    int good_matches = 0;
    double aligned_ssim = 0.0;
    double ncc_score = 0.0;
    double elapsed_ms = 0.0;
    std::string method = "None";
};

class MatcherEngine {
public:
    static uint64_t ComputePHash(const cv::Mat& img);
    static uint64_t ComputeDHash(const cv::Mat& img);
    static int HammingDistance(uint64_t a, uint64_t b);

    // Build IndexEntry from BGR clue image (used by native index_builder).
    static bool ExtractEntry(const std::string& id, const cv::Mat& bgr_clue, IndexEntry& out);

    // Serialize / deserialize compact binary feature index (TTWB0001).
    static bool SerializeIndex(const std::vector<IndexEntry>& entries, std::vector<uint8_t>& out_bytes);
    static bool DeserializeIndex(const uint8_t* data, size_t size, std::vector<IndexEntry>& out_entries);

    // Multi-stage query matching (Stage A -> B -> C -> D).
    static MatchResult MatchQueryBgr(const cv::Mat& query_bgr, const std::vector<IndexEntry>& db);
    static MatchResult MatchQueryRgba(const uint8_t* rgba, int width, int height, const std::vector<IndexEntry>& db);
};

} // namespace ttweb
