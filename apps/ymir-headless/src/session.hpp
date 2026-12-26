#pragma once

#include <ymir/ymir.hpp>

#include <filesystem>
#include <istream>
#include <string>
#include <vector>

namespace headless {

struct Session {
    uint64 frame = 0;
    ymir::peripheral::Button buttons = ymir::peripheral::Button::Default;
    bool video = true;
    uint32 width = 0;
    uint32 height = 0;
    std::vector<uint32> pixels;
};

void SaveCheckpoint(ymir::Saturn &saturn, const Session &session, const std::filesystem::path &path);
void LoadCheckpoint(ymir::Saturn &saturn, Session &session, const std::filesystem::path &path);
std::string Debug(ymir::Saturn &saturn, std::istream &input);

} // namespace headless
