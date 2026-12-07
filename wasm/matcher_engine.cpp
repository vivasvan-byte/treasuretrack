#include "matcher_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include <opencv2/calib3d.hpp>
#include <opencv2/features2d.hpp>
#include <opencv2/imgproc.hpp>

namespace ttweb {

namespace {

constexpr char kMagic[8] = {'T', 'T', 'W', 'B', '0', '0', '0', '1'};
constexpr int kNormMaxSide = 640;
constexpr int kRefMaxSide = 96;
constexpr int kOrbDb = 480;
constexpr int kOrbQuery = 520;
constexpr size_t kShortlistCount = 40;

cv::Ptr<cv::ORB> MakeOrb(int nfeatures) {
    return cv::ORB::create(nfeatures, 1.2f, 8, 25, 0, 2, cv::ORB::HARRIS_SCORE, 25, 16);
}

int PopCount64(uint64_t x) {
    return __builtin_popcountll(x);
}

cv::Mat EnsureBgr(const cv::Mat& input) {
    if (input.empty()) return {};
    if (input.channels() == 3) return input;
    cv::Mat out;
    if (input.channels() == 4) cv::cvtColor(input, out, cv::COLOR_RGBA2BGR);
    else if (input.channels() == 1) cv::cvtColor(input, out, cv::COLOR_GRAY2BGR);
    else out = input.clone();
    return out;
}

cv::Mat TrimUniformBorders(const cv::Mat& bgr) {
    if (bgr.empty() || bgr.rows < 64 || bgr.cols < 64) return bgr;
    cv::Mat gray;
    cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);

    auto is_uniform_row = [&](int r) {
        cv::Scalar mean, stddev;
        cv::meanStdDev(gray.row(r), mean, stddev);
        return stddev[0] < 6.5 && (mean[0] < 24.0 || mean[0] > 236.0);
    };
    auto is_uniform_col = [&](int c, int top, int bot) {
        cv::Scalar mean, stddev;
        cv::meanStdDev(gray.col(c).rowRange(top, bot), mean, stddev);
        return stddev[0] < 6.5 && (mean[0] < 24.0 || mean[0] > 236.0);
    };

    int top = 0, bot = bgr.rows;
    int max_y = static_cast<int>(bgr.rows * 0.22);
    while (top < max_y && is_uniform_row(top)) ++top;
    while ((bgr.rows - bot) < max_y && bot - 1 > top && is_uniform_row(bot - 1)) --bot;

    int left = 0, right = bgr.cols;
    int max_x = static_cast<int>(bgr.cols * 0.22);
    while (left < max_x && is_uniform_col(left, top, bot)) ++left;
    while ((bgr.cols - right) < max_x && right - 1 > left && is_uniform_col(right - 1, top, bot)) --right;

    int nw = right - left, nh = bot - top;
    if (nw >= bgr.cols * 0.55 && nh >= bgr.rows * 0.55 && (nw < bgr.cols || nh < bgr.rows)) {
        return bgr(cv::Rect(left, top, nw, nh)).clone();
    }
    return bgr;
}

struct PreparedImage {
    cv::Mat norm_bgr;
    cv::Mat norm_gray;
    cv::Mat feature_gray;
    cv::Mat ref_gray;
    uint64_t phash = 0;
    uint64_t dhash = 0;
    std::array<float, 32> color_hist{};
    std::array<uint8_t, 256> tiny_gray{};
};

std::array<float, 32> ComputeColorHist(const cv::Mat& bgr) {
    std::array<float, 32> hist{};
    cv::Mat hsv;
    cv::cvtColor(bgr, hsv, cv::COLOR_BGR2HSV);
    const int total = hsv.rows * hsv.cols;
    if (total <= 0) return hist;
    for (int y = 0; y < hsv.rows; ++y) {
        const cv::Vec3b* row = hsv.ptr<cv::Vec3b>(y);
        for (int x = 0; x < hsv.cols; ++x) {
            int h = std::min(15, (static_cast<int>(row[x][0]) * 16) / 180);
            int s = std::min(7, (static_cast<int>(row[x][1]) * 8) / 256);
            int v = std::min(7, (static_cast<int>(row[x][2]) * 8) / 256);
            hist[h] += 1.0f;
            hist[16 + s] += 1.0f;
            hist[24 + v] += 1.0f;
        }
    }
    const float inv = 1.0f / static_cast<float>(total);
    for (float& x : hist) x *= inv;
    return hist;
}

float CompareColorHist(const std::array<float, 32>& a, const std::array<float, 32>& b) {
    float inter = 0.0f;
    for (int i = 0; i < 32; ++i) inter += std::min(a[i], b[i]);
    return inter / 3.0f;
}

std::array<uint8_t, 256> ComputeTinyGray(const cv::Mat& gray) {
    std::array<uint8_t, 256> out{};
    cv::Mat small, eq;
    cv::resize(gray, small, cv::Size(16, 16), 0, 0, cv::INTER_AREA);
    cv::normalize(small, eq, 0, 255, cv::NORM_MINMAX);
    std::memcpy(out.data(), eq.data, 256);
    return out;
}

double ComputeTinyGrayNcc(const std::array<uint8_t, 256>& a, const std::array<uint8_t, 256>& b) {
    double ma = 0.0, mb = 0.0;
    for (int i = 0; i < 256; ++i) { ma += a[i]; mb += b[i]; }
    ma /= 256.0; mb /= 256.0;
    double num = 0.0, da = 0.0, db = 0.0;
    for (int i = 0; i < 256; ++i) {
        double xa = a[i] - ma, xb = b[i] - mb;
        num += xa * xb; da += xa * xa; db += xb * xb;
    }
    double den = std::sqrt(da * db);
    return (den > 1e-6) ? (num / den) : 0.0;
}

PreparedImage Preprocess(const cv::Mat& input_bgr, bool is_query) {
    PreparedImage p;
    cv::Mat clean = EnsureBgr(input_bgr);
    if (is_query) {
        clean = TrimUniformBorders(clean);
    }

    int w = clean.cols, h = clean.rows;
    int max_dim = std::max(w, h);
    double scale = 1.0;
    if (max_dim > kNormMaxSide) {
        scale = static_cast<double>(kNormMaxSide) / max_dim;
    } else if (is_query && max_dim < 320 && max_dim > 0) {
        scale = 480.0 / max_dim;
    }

    if (std::abs(scale - 1.0) > 1e-3) {
        int nw = std::max(16, static_cast<int>(std::round(w * scale)));
        int nh = std::max(16, static_cast<int>(std::round(h * scale)));
        cv::resize(clean, p.norm_bgr, cv::Size(nw, nh), 0, 0, (scale < 1.0) ? cv::INTER_AREA : cv::INTER_CUBIC);
    } else {
        p.norm_bgr = clean.clone();
    }

    cv::cvtColor(p.norm_bgr, p.norm_gray, cv::COLOR_BGR2GRAY);

    cv::Ptr<cv::CLAHE> clahe = cv::createCLAHE(2.0, cv::Size(8, 8));
    cv::Mat clahe_gray;
    clahe->apply(p.norm_gray, clahe_gray);
    cv::addWeighted(p.norm_gray, 0.45, clahe_gray, 0.55, 0.0, p.feature_gray);

    double rscale = static_cast<double>(kRefMaxSide) / std::max(p.norm_gray.cols, p.norm_gray.rows);
    int rw = std::max(12, static_cast<int>(std::round(p.norm_gray.cols * rscale)));
    int rh = std::max(12, static_cast<int>(std::round(p.norm_gray.rows * rscale)));
    cv::resize(p.norm_gray, p.ref_gray, cv::Size(rw, rh), 0, 0, cv::INTER_AREA);

    p.phash = MatcherEngine::ComputePHash(p.norm_gray);
    p.dhash = MatcherEngine::ComputeDHash(p.norm_gray);
    p.color_hist = ComputeColorHist(p.norm_bgr);
    p.tiny_gray = ComputeTinyGray(p.norm_gray);
    return p;
}

bool IsHomographyValid(const cv::Mat& H, int q_w, int q_h, int db_w, int db_h) {
    if (H.empty() || H.rows != 3 || H.cols != 3) return false;
    if (std::abs(H.at<double>(2, 0)) > 0.004 || std::abs(H.at<double>(2, 1)) > 0.004) return false;

    std::vector<cv::Point2f> q_corners = {
        {0.0f, 0.0f},
        {static_cast<float>(q_w), 0.0f},
        {static_cast<float>(q_w), static_cast<float>(q_h)},
        {0.0f, static_cast<float>(q_h)},
    };
    std::vector<cv::Point2f> dst;
    cv::perspectiveTransform(q_corners, dst, H);

    int pos = 0, neg = 0;
    for (int i = 0; i < 4; ++i) {
        cv::Point2f a = dst[i], b = dst[(i + 1) % 4], c = dst[(i + 2) % 4];
        if (!std::isfinite(a.x) || !std::isfinite(a.y)) return false;
        double cross = (b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x);
        if (cross > 1e-3) ++pos;
        else if (cross < -1e-3) ++neg;
    }
    if (pos != 4 && neg != 4) return false;

    double area = std::abs(cv::contourArea(dst));
    double db_area = static_cast<double>(db_w) * db_h;
    if (area < db_area * 0.06 || area > db_area * 6.0) return false;

    auto dist = [](cv::Point2f p, cv::Point2f q) { return std::hypot(p.x - q.x, p.y - q.y); };
    double min_e = std::min({dist(dst[0], dst[1]), dist(dst[1], dst[2]), dist(dst[2], dst[3]), dist(dst[3], dst[0])});
    double max_e = std::max({dist(dst[0], dst[1]), dist(dst[1], dst[2]), dist(dst[2], dst[3]), dist(dst[3], dst[0])});
    if (min_e < 24.0 || max_e > std::max(db_w, db_h) * 4.0) return false;
    return true;
}

void ComputeAlignedSimilarityRef(const cv::Mat& q_ref_gray,
                                 const cv::Mat& db_ref_gray,
                                 const cv::Mat& H_full,
                                 int q_full_w, int q_full_h,
                                 int db_full_w, int db_full_h,
                                 double& out_ssim,
                                 double& out_ncc) {
    out_ssim = 0.0;
    out_ncc = 0.0;
    if (q_ref_gray.empty() || db_ref_gray.empty() || H_full.empty()) return;

    // Rescale H_full (q_full -> db_full) into H_ref (q_ref -> db_ref)
    cv::Mat S_q_inv = cv::Mat::eye(3, 3, CV_64F);
    S_q_inv.at<double>(0, 0) = static_cast<double>(q_full_w) / q_ref_gray.cols;
    S_q_inv.at<double>(1, 1) = static_cast<double>(q_full_h) / q_ref_gray.rows;

    cv::Mat S_db = cv::Mat::eye(3, 3, CV_64F);
    S_db.at<double>(0, 0) = static_cast<double>(db_ref_gray.cols) / db_full_w;
    S_db.at<double>(1, 1) = static_cast<double>(db_ref_gray.rows) / db_full_h;

    cv::Mat H_ref = S_db * H_full * S_q_inv;

    cv::Mat warped_q, mask;
    cv::warpPerspective(q_ref_gray, warped_q, H_ref, db_ref_gray.size(), cv::INTER_LINEAR, cv::BORDER_CONSTANT, 0);
    cv::Mat ones(q_ref_gray.size(), CV_8UC1, cv::Scalar(255));
    cv::warpPerspective(ones, mask, H_ref, db_ref_gray.size(), cv::INTER_NEAREST, cv::BORDER_CONSTANT, 0);

    int valid_px = cv::countNonZero(mask);
    if (valid_px < 120) return;

    cv::Scalar mq, sq, md, sd;
    cv::meanStdDev(warped_q, mq, sq, mask);
    cv::meanStdDev(db_ref_gray, md, sd, mask);
    if (sq[0] < 1.5 || sd[0] < 1.5) return;

    cv::Mat fq, fd;
    warped_q.convertTo(fq, CV_32F);
    db_ref_gray.convertTo(fd, CV_32F);
    fq = (fq - static_cast<float>(mq[0])) / static_cast<float>(sq[0]);
    fd = (fd - static_cast<float>(md[0])) / static_cast<float>(sd[0]);

    double dot = 0.0;
    int count = 0;
    for (int y = 0; y < mask.rows; ++y) {
        const uint8_t* mptr = mask.ptr<uint8_t>(y);
        const float* qptr = fq.ptr<float>(y);
        const float* dptr = fd.ptr<float>(y);
        for (int x = 0; x < mask.cols; ++x) {
            if (mptr[x]) {
                dot += static_cast<double>(qptr[x]) * static_cast<double>(dptr[x]);
                ++count;
            }
        }
    }
    if (count > 0) out_ncc = std::clamp(dot / count, -1.0, 1.0);

    cv::Mat mu1, mu2, s1_2, s2_2, s12;
    cv::GaussianBlur(fq, mu1, cv::Size(5, 5), 1.2);
    cv::GaussianBlur(fd, mu2, cv::Size(5, 5), 1.2);
    cv::GaussianBlur(fq.mul(fq), s1_2, cv::Size(5, 5), 1.2);
    cv::GaussianBlur(fd.mul(fd), s2_2, cv::Size(5, 5), 1.2);
    cv::GaussianBlur(fq.mul(fd), s12, cv::Size(5, 5), 1.2);
    s1_2 -= mu1.mul(mu1);
    s2_2 -= mu2.mul(mu2);
    s12 -= mu1.mul(mu2);

    const float C1 = 0.01f, C2 = 0.03f;
    cv::Mat num = (2.0f * mu1.mul(mu2) + C1).mul(2.0f * s12 + C2);
    cv::Mat den = (mu1.mul(mu1) + mu2.mul(mu2) + C1).mul(s1_2 + s2_2 + C2);
    cv::Mat ssim_map;
    cv::divide(num, den, ssim_map);
    out_ssim = std::clamp(cv::mean(ssim_map, mask)[0], 0.0, 1.0);
}

struct CandidateScore {
    int db_index = -1;
    double score = 0.0;
    int inliers = 0;
    int good_matches = 0;
    double inlier_coverage = 0.0;
    double aligned_ssim = 0.0;
    double aligned_ncc = 0.0;
    bool valid_homography = false;
    cv::Mat homography;
};

CandidateScore EvaluateCandidateORB(int db_idx,
                                    const IndexEntry& entry,
                                    const std::vector<cv::KeyPoint>& q_kps,
                                    const cv::Mat& q_desc,
                                    int q_w,
                                    int q_h,
                                    int min_good = 10,
                                    int max_ransac_iters = 600) {
    CandidateScore cs;
    cs.db_index = db_idx;
    if (q_desc.empty() || entry.descriptors.empty() || q_kps.size() < 8 || entry.kp_pts.size() < 8) {
        return cs;
    }

    cv::BFMatcher matcher(cv::NORM_HAMMING);
    std::vector<std::vector<cv::DMatch>> knn;
    matcher.knnMatch(q_desc, entry.descriptors, knn, 2);

    std::vector<cv::DMatch> ratio_matches;
    ratio_matches.reserve(knn.size());
    for (const auto& pair : knn) {
        if (pair.size() >= 2 && pair[0].distance < 0.75f * pair[1].distance) {
            ratio_matches.push_back(pair[0]);
        }
    }
    if (static_cast<int>(ratio_matches.size()) < min_good) return cs;

    std::sort(ratio_matches.begin(), ratio_matches.end(),
              [](const cv::DMatch& a, const cv::DMatch& b) { return a.distance < b.distance; });

    std::vector<bool> used_train(entry.kp_pts.size(), false);
    std::vector<cv::DMatch> good;
    good.reserve(ratio_matches.size());
    for (const auto& m : ratio_matches) {
        if (m.trainIdx >= 0 && m.trainIdx < static_cast<int>(used_train.size()) && !used_train[m.trainIdx]) {
            used_train[m.trainIdx] = true;
            good.push_back(m);
        }
    }

    cs.good_matches = static_cast<int>(good.size());
    if (cs.good_matches < min_good) return cs;

    std::vector<cv::Point2f> pts_q, pts_db;
    pts_q.reserve(good.size());
    pts_db.reserve(good.size());
    for (const auto& m : good) {
        pts_q.push_back(q_kps[m.queryIdx].pt);
        pts_db.push_back(entry.kp_pts[m.trainIdx]);
    }

    std::vector<uint8_t> inlier_mask;
    cv::Mat H = cv::findHomography(pts_q, pts_db, cv::RANSAC, 5.5, inlier_mask, max_ransac_iters, 0.99);
    if (H.empty() || !IsHomographyValid(H, q_w, q_h, entry.norm_width, entry.norm_height)) {
        return cs;
    }

    std::vector<cv::Point2f> inlier_pts_q;
    int inlier_count = 0;
    for (size_t i = 0; i < inlier_mask.size(); ++i) {
        if (inlier_mask[i]) {
            ++inlier_count;
            inlier_pts_q.push_back(pts_q[i]);
        }
    }
    if (inlier_count < 7) return cs;

    cv::Rect bbox = cv::boundingRect(inlier_pts_q);
    double cov = static_cast<double>(bbox.area()) / std::max(1.0, static_cast<double>(q_w) * q_h);

    cs.valid_homography = true;
    cs.homography = H;
    cs.inliers = inlier_count;
    cs.inlier_coverage = std::clamp(cov, 0.0, 1.0);
    double inlier_ratio = static_cast<double>(inlier_count) / std::max(1, cs.good_matches);
    cs.score = inlier_count * 1.4 + inlier_ratio * 15.0 + cs.inlier_coverage * 12.0;
    return cs;
}

template <typename T>
void AppendPod(std::vector<uint8_t>& buf, const T& v) {
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    buf.insert(buf.end(), p, p + sizeof(T));
}

template <typename T>
bool ReadPod(const uint8_t* data, size_t size, size_t& off, T& v) {
    if (off + sizeof(T) > size) return false;
    std::memcpy(&v, data + off, sizeof(T));
    off += sizeof(T);
    return true;
}

} // namespace

uint64_t MatcherEngine::ComputePHash(const cv::Mat& img) {
    cv::Mat gray = (img.channels() == 1) ? img : cv::Mat();
    if (gray.empty()) cv::cvtColor(img, gray, cv::COLOR_BGR2GRAY);
    cv::Mat small, f32, dct_mat;
    cv::resize(gray, small, cv::Size(32, 32), 0, 0, cv::INTER_AREA);
    small.convertTo(f32, CV_32F);
    cv::dct(f32, dct_mat);

    std::array<float, 64> vals{};
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            vals[y * 8 + x] = dct_mat.at<float>(y, x);
    std::array<float, 63> ac{};
    std::copy(vals.begin() + 1, vals.end(), ac.begin());
    std::nth_element(ac.begin(), ac.begin() + 31, ac.end());
    float median = ac[31];

    uint64_t hash = 0;
    for (int i = 0; i < 64; ++i) hash = (hash << 1) | (vals[i] > median ? 1ULL : 0ULL);
    return hash;
}

uint64_t MatcherEngine::ComputeDHash(const cv::Mat& img) {
    cv::Mat gray = (img.channels() == 1) ? img : cv::Mat();
    if (gray.empty()) cv::cvtColor(img, gray, cv::COLOR_BGR2GRAY);
    cv::Mat small;
    cv::resize(gray, small, cv::Size(9, 8), 0, 0, cv::INTER_AREA);
    uint64_t hash = 0;
    for (int y = 0; y < 8; ++y) {
        const uint8_t* row = small.ptr<uint8_t>(y);
        for (int x = 0; x < 8; ++x) hash = (hash << 1) | (row[x + 1] > row[x] ? 1ULL : 0ULL);
    }
    return hash;
}

int MatcherEngine::HammingDistance(uint64_t a, uint64_t b) {
    return PopCount64(a ^ b);
}

bool MatcherEngine::ExtractEntry(const std::string& id, const cv::Mat& bgr_clue, IndexEntry& out) {
    if (bgr_clue.empty()) return false;
    PreparedImage prep = Preprocess(bgr_clue, false);

    out.id = id;
    out.phash = prep.phash;
    out.dhash = prep.dhash;
    out.norm_width = prep.norm_bgr.cols;
    out.norm_height = prep.norm_bgr.rows;
    out.color_hist = prep.color_hist;
    out.tiny_gray = prep.tiny_gray;
    out.ref_gray = prep.ref_gray;

    cv::Ptr<cv::ORB> orb = MakeOrb(kOrbDb);
    std::vector<cv::KeyPoint> kps;
    orb->detectAndCompute(prep.feature_gray, cv::noArray(), kps, out.descriptors);
    out.kp_pts.reserve(kps.size());
    for (const auto& k : kps) out.kp_pts.push_back(k.pt);
    return true;
}

bool MatcherEngine::SerializeIndex(const std::vector<IndexEntry>& entries, std::vector<uint8_t>& out_bytes) {
    out_bytes.clear();
    out_bytes.insert(out_bytes.end(), kMagic, kMagic + 8);
    uint32_t count = static_cast<uint32_t>(entries.size());
    AppendPod(out_bytes, count);

    for (const auto& e : entries) {
        uint16_t id_len = static_cast<uint16_t>(std::min<size_t>(e.id.size(), 128));
        AppendPod(out_bytes, id_len);
        out_bytes.insert(out_bytes.end(), e.id.begin(), e.id.begin() + id_len);

        AppendPod(out_bytes, e.phash);
        AppendPod(out_bytes, e.dhash);
        AppendPod(out_bytes, e.norm_width);
        AppendPod(out_bytes, e.norm_height);
        for (float f : e.color_hist) AppendPod(out_bytes, f);
        out_bytes.insert(out_bytes.end(), e.tiny_gray.begin(), e.tiny_gray.end());

        uint16_t rw = static_cast<uint16_t>(e.ref_gray.cols);
        uint16_t rh = static_cast<uint16_t>(e.ref_gray.rows);
        AppendPod(out_bytes, rw);
        AppendPod(out_bytes, rh);
        if (rw > 0 && rh > 0) {
            cv::Mat cont = e.ref_gray.isContinuous() ? e.ref_gray : e.ref_gray.clone();
            out_bytes.insert(out_bytes.end(), cont.data, cont.data + static_cast<size_t>(rw) * rh);
        }

        uint16_t kp_count = static_cast<uint16_t>(std::min<size_t>(e.kp_pts.size(), 4096));
        AppendPod(out_bytes, kp_count);
        for (uint16_t i = 0; i < kp_count; ++i) {
            uint16_t xq = static_cast<uint16_t>(std::clamp<int>(static_cast<int>(std::round(e.kp_pts[i].x * 16.0f)), 0, 65535));
            uint16_t yq = static_cast<uint16_t>(std::clamp<int>(static_cast<int>(std::round(e.kp_pts[i].y * 16.0f)), 0, 65535));
            AppendPod(out_bytes, xq);
            AppendPod(out_bytes, yq);
        }
        if (kp_count > 0 && e.descriptors.rows >= kp_count && e.descriptors.cols == 32) {
            cv::Mat cont = e.descriptors.isContinuous() ? e.descriptors : e.descriptors.clone();
            out_bytes.insert(out_bytes.end(), cont.data, cont.data + static_cast<size_t>(kp_count) * 32);
        }
    }
    return true;
}

bool MatcherEngine::DeserializeIndex(const uint8_t* data, size_t size, std::vector<IndexEntry>& out_entries) {
    out_entries.clear();
    if (!data || size < 12 || std::memcmp(data, kMagic, 8) != 0) return false;
    size_t off = 8;
    uint32_t count = 0;
    if (!ReadPod(data, size, off, count) || count > 20000) return false;
    out_entries.resize(count);

    for (uint32_t i = 0; i < count; ++i) {
        auto& e = out_entries[i];
        uint16_t id_len = 0;
        if (!ReadPod(data, size, off, id_len) || off + id_len > size) return false;
        e.id.assign(reinterpret_cast<const char*>(data + off), id_len);
        off += id_len;

        if (!ReadPod(data, size, off, e.phash) || !ReadPod(data, size, off, e.dhash) ||
            !ReadPod(data, size, off, e.norm_width) || !ReadPod(data, size, off, e.norm_height)) return false;

        for (float& f : e.color_hist) {
            if (!ReadPod(data, size, off, f)) return false;
        }
        if (off + 256 > size) return false;
        std::memcpy(e.tiny_gray.data(), data + off, 256);
        off += 256;

        uint16_t rw = 0, rh = 0;
        if (!ReadPod(data, size, off, rw) || !ReadPod(data, size, off, rh)) return false;
        size_t ref_bytes = static_cast<size_t>(rw) * rh;
        if (off + ref_bytes > size) return false;
        if (rw > 0 && rh > 0) {
            e.ref_gray.create(rh, rw, CV_8UC1);
            std::memcpy(e.ref_gray.data, data + off, ref_bytes);
        }
        off += ref_bytes;

        uint16_t kp_count = 0;
        if (!ReadPod(data, size, off, kp_count)) return false;
        e.kp_pts.resize(kp_count);
        for (uint16_t k = 0; k < kp_count; ++k) {
            uint16_t xq = 0, yq = 0;
            if (!ReadPod(data, size, off, xq) || !ReadPod(data, size, off, yq)) return false;
            e.kp_pts[k] = cv::Point2f(xq / 16.0f, yq / 16.0f);
        }
        if (kp_count > 0) {
            size_t desc_bytes = static_cast<size_t>(kp_count) * 32;
            if (off + desc_bytes > size) return false;
            e.descriptors.create(kp_count, 32, CV_8U);
            std::memcpy(e.descriptors.data, data + off, desc_bytes);
            off += desc_bytes;
        }
    }
    return true;
}

MatchResult MatcherEngine::MatchQueryRgba(const uint8_t* rgba, int width, int height, const std::vector<IndexEntry>& db) {
    if (!rgba || width <= 0 || height <= 0) return {};
    cv::Mat wrap(height, width, CV_8UC4, const_cast<uint8_t*>(rgba));
    cv::Mat bgr;
    cv::cvtColor(wrap, bgr, cv::COLOR_RGBA2BGR);
    return MatchQueryBgr(bgr, db);
}

MatchResult MatcherEngine::MatchQueryBgr(const cv::Mat& query_bgr, const std::vector<IndexEntry>& db) {
    auto t0 = std::chrono::steady_clock::now();
    MatchResult res;
    if (query_bgr.empty() || db.empty()) return res;

    PreparedImage qprep = Preprocess(query_bgr, true);
    cv::Scalar q_mean, q_std;
    cv::meanStdDev(qprep.norm_gray, q_mean, q_std);
    if (q_std[0] < 6.0) {
        auto t1 = std::chrono::steady_clock::now();
        res.elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return res;
    }

    cv::Ptr<cv::ORB> orb = MakeOrb(kOrbQuery);
    std::vector<cv::KeyPoint> q_kps;
    cv::Mat q_desc;
    orb->detectAndCompute(qprep.feature_gray, cv::noArray(), q_kps, q_desc);

    struct StageBItem { int index; double score; };
    std::vector<StageBItem> ranked;
    ranked.reserve(db.size());
    for (size_t i = 0; i < db.size(); ++i) {
        const auto& e = db[i];
        int hp = HammingDistance(qprep.phash, e.phash);
        int hd = HammingDistance(qprep.dhash, e.dhash);
        float csim = CompareColorHist(qprep.color_hist, e.color_hist);
        double tncc = ComputeTinyGrayNcc(qprep.tiny_gray, e.tiny_gray);
        double s = (hp + hd) * 0.5 - csim * 18.0 - std::max(0.0, tncc) * 16.0;
        ranked.push_back({static_cast<int>(i), s});
    }
    std::sort(ranked.begin(), ranked.end(),
              [](const StageBItem& a, const StageBItem& b) { return a.score < b.score; });

    std::vector<CandidateScore> verified;
    if (q_kps.size() >= 14 && !q_desc.empty()) {
        size_t tier1 = std::min(kShortlistCount, ranked.size());
        for (size_t i = 0; i < tier1; ++i) {
            auto cs = EvaluateCandidateORB(ranked[i].index, db[ranked[i].index], q_kps, q_desc,
                                           qprep.norm_bgr.cols, qprep.norm_bgr.rows, 10, 600);
            if (cs.valid_homography) verified.push_back(std::move(cs));
        }

        bool strong_t1 = false;
        for (const auto& c : verified) {
            if (c.inliers >= 16 && c.inlier_coverage >= 0.05) { strong_t1 = true; break; }
        }
        if (!strong_t1 && ranked.size() > tier1) {
            for (size_t i = tier1; i < ranked.size(); ++i) {
                auto cs = EvaluateCandidateORB(ranked[i].index, db[ranked[i].index], q_kps, q_desc,
                                               qprep.norm_bgr.cols, qprep.norm_bgr.rows, 14, 300);
                if (cs.valid_homography) verified.push_back(std::move(cs));
            }
        }
    }

    std::sort(verified.begin(), verified.end(),
              [](const CandidateScore& a, const CandidateScore& b) { return a.score > b.score; });

    const size_t refine_n = std::min<size_t>(6, verified.size());
    for (size_t i = 0; i < refine_n; ++i) {
        auto& cand = verified[i];
        const auto& e = db[cand.db_index];
        ComputeAlignedSimilarityRef(qprep.ref_gray, e.ref_gray, cand.homography,
                                    qprep.norm_gray.cols, qprep.norm_gray.rows,
                                    e.norm_width, e.norm_height,
                                    cand.aligned_ssim, cand.aligned_ncc);
        cand.score += std::max(0.0, cand.aligned_ncc) * 38.0 + cand.aligned_ssim * 28.0;
    }

    std::sort(verified.begin(), verified.end(),
              [](const CandidateScore& a, const CandidateScore& b) { return a.score > b.score; });

    if (!verified.empty()) {
        const auto& best = verified[0];
        bool strong_inliers = (best.inliers >= 16 && best.aligned_ncc >= 0.45 &&
                               best.aligned_ssim >= 0.46 && best.inlier_coverage >= 0.04);
        bool high_similarity = (best.inliers >= 10 && best.aligned_ncc >= 0.65 &&
                                best.aligned_ssim >= 0.55 && best.inlier_coverage >= 0.04);
        bool very_high_inliers = (best.inliers >= 32 && best.aligned_ncc >= 0.32 &&
                                  best.aligned_ssim >= 0.42);
        if (strong_inliers || high_similarity || very_high_inliers) {
            res.found = true;
            res.id = db[best.db_index].id;
            res.inliers = best.inliers;
            res.good_matches = best.good_matches;
            res.aligned_ssim = best.aligned_ssim;
            res.ncc_score = best.aligned_ncc;
            double raw_conf = 55.0 + std::min(25.0, best.inliers * 0.7) + std::max(0.0, best.aligned_ncc) * 20.0;
            res.confidence = std::clamp(raw_conf, 55.0, 99.9);
            res.method = "ORB+RANSAC";
        }
    }

    if (!res.found && (q_kps.size() < 25 || verified.empty())) {
        double best_fb = -1.0, best_ncc = 0.0;
        int best_idx = -1;
        size_t fb_limit = std::min<size_t>(20, ranked.size());
        for (size_t i = 0; i < fb_limit; ++i) {
            int idx = ranked[i].index;
            const auto& e = db[idx];
            int hp = HammingDistance(qprep.phash, e.phash);
            int hd = HammingDistance(qprep.dhash, e.dhash);
            float csim = CompareColorHist(qprep.color_hist, e.color_hist);
            double tncc = ComputeTinyGrayNcc(qprep.tiny_gray, e.tiny_gray);
            if ((std::min(hp, hd) <= 16 || tncc >= 0.55) && !e.ref_gray.empty()) {
                double max_tm = 0.0;
                for (double s : {0.85, 1.0, 1.15}) {
                    cv::Mat qs;
                    cv::resize(qprep.ref_gray, qs,
                               cv::Size(std::max(10, static_cast<int>(e.ref_gray.cols * s)),
                                        std::max(10, static_cast<int>(e.ref_gray.rows * s))),
                               0, 0, cv::INTER_AREA);
                    if (qs.cols <= e.ref_gray.cols && qs.rows <= e.ref_gray.rows) {
                        cv::Mat tm;
                        cv::matchTemplate(e.ref_gray, qs, tm, cv::TM_CCOEFF_NORMED);
                        double mv = 0.0;
                        cv::minMaxLoc(tm, nullptr, &mv);
                        max_tm = std::max(max_tm, mv);
                    } else if (e.ref_gray.cols <= qs.cols && e.ref_gray.rows <= qs.rows) {
                        cv::Mat tm;
                        cv::matchTemplate(qs, e.ref_gray, tm, cv::TM_CCOEFF_NORMED);
                        double mv = 0.0;
                        cv::minMaxLoc(tm, nullptr, &mv);
                        max_tm = std::max(max_tm, mv);
                    }
                }
                double score = max_tm * 0.70 + csim * 0.20 + (1.0 - std::min(hp, hd) / 64.0) * 0.10;
                if (max_tm >= 0.72 && score > best_fb) {
                    best_fb = score;
                    best_idx = idx;
                    best_ncc = max_tm;
                }
            }
        }
        if (best_idx >= 0) {
            res.found = true;
            res.id = db[best_idx].id;
            res.ncc_score = best_ncc;
            res.confidence = std::clamp(best_ncc * 98.0, 60.0, 98.0);
            res.method = "FallbackNCC";
        }
    }

    auto t1 = std::chrono::steady_clock::now();
    res.elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

} // namespace ttweb
