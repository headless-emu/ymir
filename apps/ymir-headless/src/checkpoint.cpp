#include "session.hpp"

#include "../../ymir-sdl3/src/serdes/cereal_savestate.hpp"
#include <cereal/archives/binary.hpp>

#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace headless {

namespace fs = std::filesystem;

namespace {

    constexpr std::string_view kMagic = "YMIR-H01";
    constexpr size_t kMaxFileSize = 32 * 1024 * 1024;

    template <typename Archive, typename SessionType>
    void Metadata(Archive &ar, SessionType &session, ymir::smpc::PersistentSMPCData &smpc) {
        ar(session.frame, session.buttons, session.video, session.width, session.height);
        ar(smpc.SMEM, smpc.STE, smpc.rtc.offset, smpc.rtc.timestamp);
    }

    void CheckPath(const fs::path &path) {
        if (path.extension() != ".ymh") {
            throw std::invalid_argument("expected a .ymh checkpoint path");
        }
    }

} // namespace

void SaveCheckpoint(ymir::Saturn &saturn, const Session &session, const fs::path &path) {
    CheckPath(path);
    auto state = std::make_unique<ymir::savestate::SaveState>();
    saturn.SaveState(*state);
    ymir::smpc::PersistentSMPCData smpc{};
    saturn.SMPC.SavePersistentData(smpc);
    auto ram = saturn.mem.GetInternalBackupRAM().ReadAll();
    std::ostringstream stream(std::ios::binary);
    {
        cereal::BinaryOutputArchive ar(stream);
        Metadata(ar, session, smpc);
        ar(cereal::binary_data(ram.data(), ram.size()));
        if (!session.pixels.empty()) {
            ar(cereal::binary_data(session.pixels.data(), session.pixels.size() * sizeof(uint32)));
        }
        ar(*state);
    }
    const auto payload = std::move(stream).str();
    const auto digest = ymir::CalcHash128(payload.data(), payload.size());

    // Exclusive creation protects other checkpoints, including simultaneous sessions.
#ifdef _WIN32
    auto *file = _wfopen(path.c_str(), L"wbx");
#else
    auto *file = std::fopen(path.c_str(), "wbx");
#endif
    if (!file) {
        throw std::runtime_error("cannot create checkpoint (use a new file path)");
    }
    const bool written = std::fwrite(kMagic.data(), kMagic.size(), 1, file) &&
                         std::fwrite(digest.data(), digest.size(), 1, file) &&
                         std::fwrite(payload.data(), payload.size(), 1, file);
    if (std::fclose(file) != 0 || !written) {
        std::error_code ec;
        fs::remove(path, ec);
        throw std::runtime_error("checkpoint write failed");
    }
}

void LoadCheckpoint(ymir::Saturn &saturn, Session &session, const fs::path &path) {
    CheckPath(path);
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    ymir::XXH128Hash digest{};
    std::array<char, kMagic.size()> magic{};
    const auto size = static_cast<std::streamoff>(file.tellg());
    constexpr size_t header = magic.size() + digest.size();
    if (!file || size <= static_cast<std::streamoff>(header) || size > static_cast<std::streamoff>(kMaxFileSize)) {
        throw std::runtime_error("missing or invalid checkpoint file");
    }
    std::string payload(size - header, '\0');
    file.seekg(0).read(magic.data(), magic.size());
    file.read(reinterpret_cast<char *>(digest.data()), digest.size());
    file.read(payload.data(), payload.size());
    if (!file || std::string_view(magic.data(), magic.size()) != kMagic ||
        ymir::CalcHash128(payload.data(), payload.size()) != digest) {
        throw std::runtime_error("checkpoint format or checksum mismatch");
    }

    // Decode and check everything off to the side before changing the running machine.
    Session restored;
    ymir::smpc::PersistentSMPCData smpc{};
    std::vector<uint8> ram(ymir::sys::kInternalBackupRAMSizeAmount);
    auto state = std::make_unique<ymir::savestate::SaveState>();
    std::istringstream stream(std::move(payload), std::ios::binary);
    cereal::BinaryInputArchive ar(stream);
    Metadata(ar, restored, smpc);
    if (restored.video != session.video || restored.width > 1024 || restored.height > 1024 ||
        (restored.width == 0) != (restored.height == 0) || (!session.video && restored.width)) {
        throw std::runtime_error("incompatible checkpoint video mode or dimensions");
    }
    ar(cereal::binary_data(ram.data(), ram.size()));
    restored.pixels.resize(restored.width * restored.height);
    if (!restored.pixels.empty()) {
        ar(cereal::binary_data(restored.pixels.data(), restored.pixels.size() * sizeof(uint32)));
    }
    ar(*state);
    if (stream.peek() != std::char_traits<char>::eof() || state->cdblockLLE ||
        !state->ValidateIPLROMHash(saturn.GetIPLHash()) || !state->ValidateDiscHash(saturn.GetDiscHash()) ||
        !saturn.LoadState(*state)) {
        throw std::runtime_error("incompatible checkpoint, BIOS or disc");
    }
    auto &backup = saturn.mem.GetInternalBackupRAM();
    for (uint32 i = 0; i < ram.size(); ++i) {
        backup.WriteByte(i * 2, ram[i]); // One backup byte per Saturn bus word.
    }
    saturn.SMPC.LoadPersistentData(smpc);
    session = std::move(restored);
}

} // namespace headless
