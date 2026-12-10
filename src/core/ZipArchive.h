#pragma once
#include <filesystem>
#include <string>
#include <vector>

struct ZipSourceItem {
    std::filesystem::path sourcePath;
    std::wstring archiveName;
};

bool createZipArchive(const std::vector<ZipSourceItem>& items, const std::filesystem::path& outputZipPath);
std::filesystem::path makeUniqueTempZipPath(const std::vector<ZipSourceItem>& items);
