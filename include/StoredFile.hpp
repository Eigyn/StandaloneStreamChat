#pragma once

#include <filesystem>
#include <fstream>
#include <string>

namespace StandaloneStreamChat::Storage {
    enum class ReadResult { Missing, Error, Ok };

    inline ReadResult Read(std::filesystem::path const& path, std::string& contents) {
        std::error_code ec;
        auto status = std::filesystem::symlink_status(path, ec);
        if (status.type() == std::filesystem::file_type::not_found)
            return ReadResult::Missing;
        if (ec || !std::filesystem::is_regular_file(path, ec))
            return ReadResult::Error;
        std::ifstream file(path, std::ios::binary);
        char chunk[4096];
        while (file.read(chunk, sizeof(chunk)))
            contents.append(chunk, sizeof(chunk));
        if (file.bad() || !file.eof())
            return ReadResult::Error;
        contents.append(chunk, static_cast<size_t>(file.gcount()));
        return ReadResult::Ok;
    }

    // Keep prior recovery copies if more than one file needs to be rescued.
    inline bool MoveAside(std::filesystem::path const& path) {
        auto aside = path;
        aside += ".unreadable";
        std::error_code ec;
        for (unsigned i = 1; std::filesystem::exists(aside, ec); ++i) {
            aside = path;
            aside += ".unreadable." + std::to_string(i);
        }
        if (!ec)
            std::filesystem::rename(path, aside, ec);
        return !ec;
    }
}
