#include "ZipArchive.h"
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <limits>
#include <unordered_set>

namespace {
const std::array<uint32_t, 256>& crcTable() {
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    return table;
}

uint32_t updateCrc32(uint32_t crc, const uint8_t* data, size_t len) {
    const auto& t = crcTable();
    crc = ~crc;
    for (size_t i = 0; i < len; ++i)
        crc = t[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

std::string wideToUtf8(const std::wstring& s) {
    if (s.empty() || s.size() > INT_MAX) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

void dosTimeNow(uint16_t& dosTime, uint16_t& dosDate) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    dosTime = static_cast<uint16_t>(((st.wHour & 0x1F) << 11) | ((st.wMinute & 0x3F) << 5) | ((st.wSecond / 2) & 0x1F));
    const int year = std::max(1980, static_cast<int>(st.wYear));
    dosDate = static_cast<uint16_t>((((year - 1980) & 0x7F) << 9) | ((st.wMonth & 0x0F) << 5) | (st.wDay & 0x1F));
}

void writeU16(std::ofstream& out, uint16_t v) {
    const uint8_t b[2]{static_cast<uint8_t>(v & 0xFF), static_cast<uint8_t>((v >> 8) & 0xFF)};
    out.write(reinterpret_cast<const char*>(b), 2);
}

void writeU32(std::ofstream& out, uint32_t v) {
    const uint8_t b[4]{
        static_cast<uint8_t>(v & 0xFF),
        static_cast<uint8_t>((v >> 8) & 0xFF),
        static_cast<uint8_t>((v >> 16) & 0xFF),
        static_cast<uint8_t>((v >> 24) & 0xFF)
    };
    out.write(reinterpret_cast<const char*>(b), 4);
}

struct CentralRecord {
    std::string utf8Name;
    uint32_t crc{};
    uint32_t size{};
    uint32_t externalAttr{};
    uint32_t localOffset{};
    uint16_t dosTime{};
    uint16_t dosDate{};
};

std::wstring normalizeArchiveSlashes(std::wstring s) {
    for (auto& c : s) {
        if (c == L'\\') c = L'/';
    }
    while (!s.empty() && s.front() == L'/') s.erase(0, 1);
    return s;
}

std::wstring uniqueArchivePath(std::wstring candidate, std::unordered_set<std::wstring>& used) {
    candidate = normalizeArchiveSlashes(std::move(candidate));
    if (candidate.empty()) candidate = L"item";
    std::wstring probe = candidate;
    if (used.insert(probe).second) return probe;

    const std::filesystem::path p(candidate);
    const std::wstring parent = p.has_parent_path() ? (p.parent_path().wstring() + L"/") : L"";
    const std::wstring stem = p.stem().wstring();
    const std::wstring ext = p.extension().wstring();
    for (int n = 2; n < 10000; ++n) {
        probe = parent + stem + L" (" + std::to_wstring(n) + L")" + ext;
        if (used.insert(probe).second) return probe;
    }
    return probe;
}

bool appendEntry(std::ofstream& out, const std::filesystem::path* fileSource, const std::wstring& archiveName,
                 bool isDirectory, uint16_t dosTime, uint16_t dosDate, std::vector<CentralRecord>& central) {
    std::wstring entryName = normalizeArchiveSlashes(archiveName);
    if (isDirectory && !entryName.empty() && entryName.back() != L'/') entryName.push_back(L'/');
    std::string utf8 = wideToUtf8(entryName);
    if (utf8.empty() || utf8.size() > 65535) return false;

    const auto offset64 = static_cast<uint64_t>(out.tellp());
    if (offset64 > UINT32_MAX) return false;
    const uint32_t localOffset = static_cast<uint32_t>(offset64);

    uint32_t crc = 0;
    uint32_t fileSize = 0;

    // Write local file header placeholder first (we'll patch CRC & size if file)
    writeU32(out, 0x04034B50u);
    writeU16(out, 20);      // version needed
    writeU16(out, 0x0800u); // UTF-8 filename flag
    writeU16(out, 0);       // method 0 = Store
    writeU16(out, dosTime);
    writeU16(out, dosDate);
    const auto crcPos = out.tellp();
    writeU32(out, 0); // crc
    writeU32(out, 0); // compressed size
    writeU32(out, 0); // uncompressed size
    writeU16(out, static_cast<uint16_t>(utf8.size()));
    writeU16(out, 0); // extra length
    out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));

    if (!isDirectory && fileSource) {
        std::ifstream in(*fileSource, std::ios::binary);
        if (!in) return false;
        std::array<char, 65536> buf{};
        uint64_t total = 0;
        while (in.good()) {
            in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
            const auto got = static_cast<size_t>(in.gcount());
            if (!got) break;
            if (total + got > UINT32_MAX) return false;
            crc = updateCrc32(crc, reinterpret_cast<const uint8_t*>(buf.data()), got);
            out.write(buf.data(), static_cast<std::streamsize>(got));
            if (!out) return false;
            total += got;
        }
        fileSize = static_cast<uint32_t>(total);
        const auto endPos = out.tellp();
        out.seekp(crcPos);
        writeU32(out, crc);
        writeU32(out, fileSize);
        writeU32(out, fileSize);
        out.seekp(endPos);
    }

    CentralRecord rec;
    rec.utf8Name = std::move(utf8);
    rec.crc = crc;
    rec.size = fileSize;
    rec.externalAttr = isDirectory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
    rec.localOffset = localOffset;
    rec.dosTime = dosTime;
    rec.dosDate = dosDate;
    central.push_back(std::move(rec));
    return static_cast<bool>(out);
}
}

std::filesystem::path makeUniqueTempZipPath(const std::vector<ZipSourceItem>& items) {
    auto dir = std::filesystem::temp_directory_path() / L"EdgeShelf";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    std::wstring base = L"ShelfBundle";
    if (items.size() == 1) {
        std::filesystem::path p(items[0].archiveName.empty() ? items[0].sourcePath.filename()
                                                             : std::filesystem::path(items[0].archiveName));
        auto stem = p.stem().wstring();
        if (stem.empty()) stem = p.filename().wstring();
        if (!stem.empty()) base = stem;
    } else if (!items.empty()) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        wchar_t buf[64]{};
        swprintf_s(buf, L"Archive_%04u%02u%02u_%02u%02u%02u",
                   st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        base = buf;
    }

    auto candidate = dir / (base + L".zip");
    if (!std::filesystem::exists(candidate, ec)) return candidate;
    for (int i = 2; i < 10000; ++i) {
        candidate = dir / (base + L" (" + std::to_wstring(i) + L").zip");
        if (!std::filesystem::exists(candidate, ec)) return candidate;
    }
    return {};
}

bool createZipArchive(const std::vector<ZipSourceItem>& items, const std::filesystem::path& outputZipPath) {
    if (items.empty() || outputZipPath.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(outputZipPath.parent_path(), ec);
    if (ec) return false;

    auto tempPath = outputZipPath;
    tempPath += L".writing";
    std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    uint16_t dosTime{}, dosDate{};
    dosTimeNow(dosTime, dosDate);
    std::vector<CentralRecord> central;
    std::unordered_set<std::wstring> usedNames;

    bool ok = true;
    for (const auto& item : items) {
        if (!std::filesystem::exists(item.sourcePath, ec)) {
            ok = false;
            break;
        }
        const std::wstring rootName = item.archiveName.empty()
            ? item.sourcePath.filename().wstring()
            : item.archiveName;

        if (std::filesystem::is_directory(item.sourcePath, ec)) {
            const std::wstring dirRoot = uniqueArchivePath(rootName, usedNames);
            if (!appendEntry(out, nullptr, dirRoot, true, dosTime, dosDate, central)) {
                ok = false;
                break;
            }
            for (std::filesystem::recursive_directory_iterator it(item.sourcePath,
                     std::filesystem::directory_options::skip_permission_denied, ec), end;
                 it != end && !ec; it.increment(ec)) {
                const auto rel = std::filesystem::relative(it->path(), item.sourcePath, ec);
                if (ec) { ok = false; break; }
                const std::wstring relName = dirRoot + L"/" + rel.wstring();
                if (it->is_directory(ec)) {
                    if (!appendEntry(out, nullptr, uniqueArchivePath(relName, usedNames), true, dosTime, dosDate, central)) {
                        ok = false;
                        break;
                    }
                } else if (it->is_regular_file(ec)) {
                    if (!appendEntry(out, &it->path(), uniqueArchivePath(relName, usedNames), false, dosTime, dosDate, central)) {
                        ok = false;
                        break;
                    }
                }
            }
            if (!ok || ec) { ok = false; break; }
        } else if (std::filesystem::is_regular_file(item.sourcePath, ec)) {
            const std::wstring fileName = uniqueArchivePath(rootName, usedNames);
            if (!appendEntry(out, &item.sourcePath, fileName, false, dosTime, dosDate, central)) {
                ok = false;
                break;
            }
        }
    }

    if (ok && central.empty()) ok = false;

    if (ok) {
        const auto cdOffset64 = static_cast<uint64_t>(out.tellp());
        if (cdOffset64 > UINT32_MAX || central.size() > UINT16_MAX) {
            ok = false;
        } else {
            const uint32_t cdOffset = static_cast<uint32_t>(cdOffset64);
            for (const auto& rec : central) {
                writeU32(out, 0x02014B50u);
                writeU16(out, 20);
                writeU16(out, 20);
                writeU16(out, 0x0800u);
                writeU16(out, 0);
                writeU16(out, rec.dosTime);
                writeU16(out, rec.dosDate);
                writeU32(out, rec.crc);
                writeU32(out, rec.size);
                writeU32(out, rec.size);
                writeU16(out, static_cast<uint16_t>(rec.utf8Name.size()));
                writeU16(out, 0);
                writeU16(out, 0);
                writeU16(out, 0);
                writeU16(out, 0);
                writeU32(out, rec.externalAttr);
                writeU32(out, rec.localOffset);
                out.write(rec.utf8Name.data(), static_cast<std::streamsize>(rec.utf8Name.size()));
            }
            const auto cdEnd64 = static_cast<uint64_t>(out.tellp());
            const uint32_t cdSize = static_cast<uint32_t>(cdEnd64 - cdOffset64);
            writeU32(out, 0x06054B50u);
            writeU16(out, 0);
            writeU16(out, 0);
            writeU16(out, static_cast<uint16_t>(central.size()));
            writeU16(out, static_cast<uint16_t>(central.size()));
            writeU32(out, cdSize);
            writeU32(out, cdOffset);
            writeU16(out, 0);
        }
    }

    out.close();
    if (!ok || !out || !MoveFileExW(tempPath.c_str(), outputZipPath.c_str(),
                                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tempPath.c_str());
        return false;
    }
    return true;
}
