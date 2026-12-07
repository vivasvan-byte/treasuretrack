#include "matcher_engine.hpp"

#include <nlohmann/json.hpp>
#include <opencv2/imgcodecs.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 4) {
        std::cerr << "Usage: index_builder <manifest.json> <png_clues_dir> <out_features.bin>\n";
        return 2;
    }
    std::filesystem::path manifest_path(argv[1]);
    std::filesystem::path clues_dir(argv[2]);
    std::filesystem::path out_path(argv[3]);

    std::ifstream mf(manifest_path, std::ios::binary);
    if (!mf) {
        std::cerr << "Failed to open manifest: " << manifest_path << "\n";
        return 1;
    }
    nlohmann::json manifest = nlohmann::json::parse(mf);

    std::vector<ttweb::IndexEntry> entries;
    for (const auto& item : manifest.at("entries")) {
        std::string id = item.at("id").get<std::string>();
        std::filesystem::path png_path = clues_dir / (id + ".png");
        cv::Mat bgr = cv::imread(png_path.string(), cv::IMREAD_COLOR);
        if (bgr.empty()) {
            std::cerr << "Failed to read clue PNG: " << png_path << "\n";
            return 1;
        }
        ttweb::IndexEntry e;
        if (ttweb::MatcherEngine::ExtractEntry(id, bgr, e)) {
            entries.push_back(std::move(e));
        }
    }

    std::vector<uint8_t> bin;
    ttweb::MatcherEngine::SerializeIndex(entries, bin);
    std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bin.data()), static_cast<std::streamsize>(bin.size()));
    std::cout << "Built features.bin: " << entries.size() << " entries, " << bin.size() << " bytes\n";
    return 0;
}
