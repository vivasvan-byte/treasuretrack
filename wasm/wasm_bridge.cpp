#include "matcher_engine.hpp"

#include <emscripten/emscripten.h>
#include <cstdio>
#include <string>
#include <vector>

namespace {
std::vector<ttweb::IndexEntry> g_db;
std::string g_last_json;
} // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE
int tt_init_database(const uint8_t* bin_ptr, int bin_len) {
    if (!bin_ptr || bin_len <= 0) return -1;
    if (!ttweb::MatcherEngine::DeserializeIndex(bin_ptr, static_cast<size_t>(bin_len), g_db)) {
        return -2;
    }
    return static_cast<int>(g_db.size());
}

EMSCRIPTEN_KEEPALIVE
int tt_database_count() {
    return static_cast<int>(g_db.size());
}

EMSCRIPTEN_KEEPALIVE
const char* tt_match_rgba(const uint8_t* rgba_ptr, int width, int height) {
    ttweb::MatchResult mr = ttweb::MatcherEngine::MatchQueryRgba(rgba_ptr, width, height, g_db);
    char buf[384]{};
    std::snprintf(
        buf,
        sizeof(buf),
        "{\"found\":%s,\"id\":\"%s\",\"confidence\":%.2f,\"inliers\":%d,\"goodMatches\":%d,\"ssim\":%.4f,\"ncc\":%.4f,\"ms\":%.2f,\"method\":\"%s\"}",
        mr.found ? "true" : "false",
        mr.id.c_str(),
        mr.confidence,
        mr.inliers,
        mr.good_matches,
        mr.aligned_ssim,
        mr.ncc_score,
        mr.elapsed_ms,
        mr.method.c_str());
    g_last_json = buf;
    return g_last_json.c_str();
}

} // extern "C"
