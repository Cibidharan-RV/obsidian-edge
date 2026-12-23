#include "DropStore.h"
#include "DisplayMonitors.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <utility>

namespace {
std::wstring decodeUtf8(const std::string& bytes) {
    if (bytes.empty() || bytes.size() > INT_MAX) return {};
    const int count = static_cast<int>(bytes.size());
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), count, nullptr, 0);
    std::wstring result(length, L'\0');
    if (length) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), count, result.data(), length);
    return result;
}

std::string encodeUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    if (text.size() > INT_MAX) return {};
    const int length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (!size) return {};
    std::string bytes(size, '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length, bytes.data(), size, nullptr, nullptr)) return {};
    return bytes;
}

bool writeAtomicUtf8(const std::filesystem::path& target, const std::string& bytes) {
    if (target.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    if (ec) return false;
    auto temp = target;
    temp += L".writing";
    std::ofstream output(temp, std::ios::binary | std::ios::trunc);
    if (!bytes.empty()) output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (!output || !MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}

void appendJsonString(std::string& out, const std::wstring& value) {
    out.push_back('"');
    const std::string utf8 = encodeUtf8(value);
    for (unsigned char c : utf8) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8]{};
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

const wchar_t* zoneToStr(WindowZone z) {
    switch (z) {
    case WindowZone::LeftHalf: return L"left";
    case WindowZone::RightHalf: return L"right";
    case WindowZone::TopHalf: return L"top";
    case WindowZone::BottomHalf: return L"bottom";
    case WindowZone::Full: return L"full";
    case WindowZone::Auto: default: return L"auto";
    }
}

WindowZone parseZoneStr(const std::wstring& s) {
    if (_wcsicmp(s.c_str(), L"left") == 0) return WindowZone::LeftHalf;
    if (_wcsicmp(s.c_str(), L"right") == 0) return WindowZone::RightHalf;
    if (_wcsicmp(s.c_str(), L"top") == 0) return WindowZone::TopHalf;
    if (_wcsicmp(s.c_str(), L"bottom") == 0) return WindowZone::BottomHalf;
    if (_wcsicmp(s.c_str(), L"full") == 0) return WindowZone::Full;
    return WindowZone::Auto;
}

const wchar_t* originToStr(ItemOrigin o) {
    switch (o) {
    case ItemOrigin::SystemCopy: return L"auto";
    case ItemOrigin::Generated: return L"generated";
    case ItemOrigin::ManualDrop: default: return L"manual";
    }
}

ItemOrigin parseOriginStr(const std::wstring& s) {
    if (_wcsicmp(s.c_str(), L"auto") == 0) return ItemOrigin::SystemCopy;
    if (_wcsicmp(s.c_str(), L"generated") == 0) return ItemOrigin::Generated;
    return ItemOrigin::ManualDrop;
}

struct JsonParser {
    const std::string& src;
    size_t pos{};

    void skipWs() {
        while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' || src[pos] == '\n'))
            ++pos;
    }

    bool consume(char ch) {
        skipWs();
        if (pos < src.size() && src[pos] == ch) {
            ++pos;
            return true;
        }
        return false;
    }

    bool parseHex4(unsigned& out) {
        if (pos + 4 > src.size()) return false;
        out = 0;
        for (int i = 0; i < 4; ++i) {
            char c = src[pos++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') out |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') out |= static_cast<unsigned>(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    bool parseBool(bool& out) {
        skipWs();
        if (src.compare(pos, 4, "true") == 0) {
            pos += 4;
            out = true;
            return true;
        }
        if (src.compare(pos, 5, "false") == 0) {
            pos += 5;
            out = false;
            return true;
        }
        return false;
    }

    bool parseString(std::wstring& out) {
        skipWs();
        if (pos >= src.size() || src[pos] != '"') return false;
        ++pos;
        std::string utf8;
        auto appendCodeUnit = [&](wchar_t wc) {
            std::wstring w(1, wc);
            utf8 += encodeUtf8(w);
        };
        while (pos < src.size()) {
            char c = src[pos++];
            if (c == '"') {
                out = decodeUtf8(utf8);
                return true;
            }
            if (c == '\\') {
                if (pos >= src.size()) return false;
                char esc = src[pos++];
                switch (esc) {
                case '"': utf8.push_back('"'); break;
                case '\\': utf8.push_back('\\'); break;
                case '/': utf8.push_back('/'); break;
                case 'b': utf8.push_back('\b'); break;
                case 'f': utf8.push_back('\f'); break;
                case 'n': utf8.push_back('\n'); break;
                case 'r': utf8.push_back('\r'); break;
                case 't': utf8.push_back('\t'); break;
                case 'u': {
                    unsigned unit{};
                    if (!parseHex4(unit)) return false;
                    appendCodeUnit(static_cast<wchar_t>(unit));
                    break;
                }
                default: return false;
                }
            } else {
                utf8.push_back(c);
            }
        }
        return false;
    }

    bool skipValue() {
        skipWs();
        if (pos >= src.size()) return false;
        char c = src[pos];
        if (c == '"') {
            std::wstring tmp;
            return parseString(tmp);
        }
        if (c == '{') {
            ++pos;
            if (consume('}')) return true;
            while (true) {
                std::wstring key;
                if (!parseString(key) || !consume(':') || !skipValue()) return false;
                if (consume(',')) continue;
                return consume('}');
            }
        }
        if (c == '[') {
            ++pos;
            if (consume(']')) return true;
            while (true) {
                if (!skipValue()) return false;
                if (consume(',')) continue;
                return consume(']');
            }
        }
        while (pos < src.size() && src[pos] != ',' && src[pos] != '}' && src[pos] != ']' &&
               src[pos] != ' ' && src[pos] != '\t' && src[pos] != '\r' && src[pos] != '\n')
            ++pos;
        return true;
    }

    bool parseTarget(WindowTarget& t) {
        if (!consume('{')) return false;
        if (consume('}')) return true;
        while (true) {
            std::wstring key;
            if (!parseString(key) || !consume(':')) return false;
            std::wstring val;
            if (key == L"title") {
                if (!parseString(val)) return false;
                t.title = std::move(val);
            } else if (key == L"process") {
                if (!parseString(val)) return false;
                t.processName = std::move(val);
            } else if (key == L"exe") {
                if (!parseString(val)) return false;
                t.exePath = std::move(val);
            } else if (key == L"class") {
                if (!parseString(val)) return false;
                t.className = std::move(val);
            } else if (key == L"monitor") {
                if (!parseString(val)) return false;
                t.monitorDevice = std::move(val);
            } else if (key == L"zone") {
                if (!parseString(val)) return false;
                t.zone = parseZoneStr(val);
            } else {
                if (!skipValue()) return false;
            }
            if (consume(',')) continue;
            return consume('}');
        }
    }

    bool parsePair(WindowPair& p) {
        if (!consume('{')) return false;
        if (consume('}')) return true;
        while (true) {
            std::wstring key;
            if (!parseString(key) || !consume(':')) return false;
            if (key == L"name") {
                if (!parseString(p.name)) return false;
            } else if (key == L"left") {
                if (!parseTarget(p.left)) return false;
            } else if (key == L"right") {
                if (!parseTarget(p.right)) return false;
            } else if (key == L"pinned") {
                if (!parseBool(p.pinned)) return false;
            } else {
                if (!skipValue()) return false;
            }
            if (consume(',')) continue;
            return consume('}');
        }
    }

    bool parsePairs(std::vector<WindowPair>& out) {
        if (!consume('[')) return false;
        if (consume(']')) return true;
        while (true) {
            WindowPair p;
            if (!parsePair(p)) return false;
            if (!p.left.exePath.empty() || !p.left.title.empty() || !p.right.exePath.empty() || !p.right.title.empty())
                out.push_back(std::move(p));
            if (consume(',')) continue;
            return consume(']');
        }
    }

    bool parseShelfEntry(ShelfEntry& s) {
        if (!consume('{')) return false;
        if (consume('}')) return true;
        while (true) {
            std::wstring key;
            if (!parseString(key) || !consume(':')) return false;
            if (key == L"path") {
                std::wstring val;
                if (!parseString(val)) return false;
                s.path = std::move(val);
            } else if (key == L"displayName") {
                if (!parseString(s.displayName)) return false;
            } else if (key == L"temporary") {
                if (!parseBool(s.temporary)) return false;
            } else if (key == L"pinned") {
                if (!parseBool(s.pinned)) return false;
            } else if (key == L"origin") {
                std::wstring val;
                if (!parseString(val)) return false;
                s.origin = parseOriginStr(val);
            } else {
                if (!skipValue()) return false;
            }
            if (consume(',')) continue;
            return consume('}');
        }
    }

    bool parsePinnedClipEntry(ClipboardEntry& c) {
        skipWs();
        if (pos < src.size() && src[pos] == '"') {
            if (!parseString(c.text)) return false;
            c.pinned = true;
            c.origin = ItemOrigin::ManualDrop;
            return true;
        }
        if (!consume('{')) return false;
        if (consume('}')) return true;
        c.pinned = true;
        while (true) {
            std::wstring key;
            if (!parseString(key) || !consume(':')) return false;
            if (key == L"text") {
                if (!parseString(c.text)) return false;
            } else if (key == L"origin") {
                std::wstring val;
                if (!parseString(val)) return false;
                c.origin = parseOriginStr(val);
            } else {
                if (!skipValue()) return false;
            }
            if (consume(',')) continue;
            return consume('}');
        }
    }

    bool parsePinnedStore(std::vector<ShelfEntry>& outShelf, std::vector<ClipboardEntry>& outClip) {
        if (!consume('{')) return false;
        if (consume('}')) return true;
        while (true) {
            std::wstring key;
            if (!parseString(key) || !consume(':')) return false;
            if (key == L"shelf") {
                if (!consume('[')) return false;
                if (!consume(']')) {
                    while (true) {
                        ShelfEntry e;
                        if (!parseShelfEntry(e)) return false;
                        e.pinned = true;
                        if (!e.path.empty()) outShelf.push_back(std::move(e));
                        if (consume(',')) continue;
                        if (!consume(']')) return false;
                        break;
                    }
                }
            } else if (key == L"clipboard") {
                if (!consume('[')) return false;
                if (!consume(']')) {
                    while (true) {
                        ClipboardEntry entry;
                        if (!parsePinnedClipEntry(entry)) return false;
                        if (!entry.text.empty()) outClip.push_back(std::move(entry));
                        if (consume(',')) continue;
                        if (!consume(']')) return false;
                        break;
                    }
                }
            } else {
                if (!skipValue()) return false;
            }
            if (consume(',')) continue;
            return consume('}');
        }
    }
};

std::wstring sanitizeFileName(std::wstring name) {
    while (!name.empty() && (name.front() == L' ' || name.front() == L'\t')) name.erase(0, 1);
    while (!name.empty() && (name.back() == L' ' || name.back() == L'\t' || name.back() == L'.')) name.pop_back();
    std::wstring clean;
    clean.reserve(name.size());
    for (wchar_t ch : name) {
        if (ch < 32 || ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' ||
            ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|')
            continue;
        clean.push_back(ch);
    }
    while (!clean.empty() && (clean.back() == L' ' || clean.back() == L'.')) clean.pop_back();
    if (clean == L"." || clean == L"..") clean.clear();
    return clean;
}

std::filesystem::path textDocsDir() {
    wchar_t temp[MAX_PATH]{};
    const DWORD len = GetTempPathW(MAX_PATH, temp);
    if (!len || len >= MAX_PATH) return {};
    return std::filesystem::path(temp) / L"EdgeShelf" / L"TextDocs";
}

std::pair<std::wstring, std::wstring> splitTextFileName(const std::wstring& requestedName) {
    std::wstring clean = sanitizeFileName(requestedName);
    if (clean.empty()) return {L"text_doc", L".txt"};
    const size_t dot = clean.find_last_of(L'.');
    if (dot == std::wstring::npos || dot == clean.size() - 1) return {clean, L".txt"};
    if (dot == 0) return {L"", clean};
    return {clean.substr(0, dot), clean.substr(dot)};
}

std::wstring buildUniqueTextCandidate(const std::wstring& requestedName,
                                      const std::filesystem::path& dir,
                                      const std::vector<ShelfEntry>& shelf) {
    const auto [stem, ext] = splitTextFileName(requestedName);
    auto isUsed = [&](const std::wstring& cand) {
        for (const auto& entry : shelf) {
            if (_wcsicmp(entry.effectiveName().c_str(), cand.c_str()) == 0) return true;
        }
        if (!dir.empty()) {
            std::error_code ec;
            if (std::filesystem::exists(dir / cand, ec)) return true;
        }
        return false;
    };
    const std::wstring first = stem + ext;
    if (!isUsed(first)) return first;
    for (int i = 2; i < 10000; ++i) {
        const std::wstring cand = stem.empty()
            ? (ext + L"_" + std::to_wstring(i))
            : (stem + L"_" + std::to_wstring(i) + ext);
        if (!isUsed(cand)) return cand;
    }
    return first;
}
}

void DropStore::setScratchpad(std::filesystem::path path) {
    scratchpad = std::move(path);
    std::ifstream input(scratchpad, std::ios::binary);
    if (input) notes = decodeUtf8(std::string(std::istreambuf_iterator<char>(input), {}));
}

bool DropStore::setNotes(std::wstring text) {
    if (text.size() > INT_MAX) return false;
    if (!scratchpad.empty()) {
        const std::string bytes = text.empty() ? std::string{} : encodeUtf8(text);
        if (!text.empty() && bytes.empty()) return false;
        if (!writeAtomicUtf8(scratchpad, bytes)) return false;
    }
    notes.swap(text);
    return true;
}

bool DropStore::appendNote(const std::wstring& text) {
    if (text.empty() || text.size() > INT_MAX) return false;
    std::wstring next = notes;
    if (!next.empty() && next.back() != L'\n') next += L"\r\n";
    next += text;
    if (next.size() > INT_MAX) return false;
    const std::string bytes = encodeUtf8(next);
    if (bytes.empty()) return false;
    if (!writeAtomicUtf8(scratchpad, bytes)) return false;
    notes.swap(next);
    return true;
}

bool DropStore::clearNotes() {
    if (!scratchpad.empty() && !writeAtomicUtf8(scratchpad, "")) return false;
    notes.clear();
    return true;
}

bool DropStore::moveNotesToClipboard() {
    if (notes.empty()) return false;
    addClipboardText(notes);
    return clearNotes();
}

std::wstring DropStore::suggestTextFileName(const std::wstring& requestedName) const {
    return buildUniqueTextCandidate(requestedName, textDocsDir(), shelf);
}

std::filesystem::path DropStore::saveTextToShelf(const std::wstring& text, const std::wstring& requestedName) {
    if (text.empty() || text.size() > INT_MAX) return {};
    const auto dir = textDocsDir();
    if (dir.empty()) return {};
    const std::wstring fileName = buildUniqueTextCandidate(requestedName, dir, shelf);
    const std::filesystem::path target = dir / fileName;
    const std::string bytes = encodeUtf8(text);
    if (bytes.empty() || !writeAtomicUtf8(target, bytes)) return {};
    auto pos = std::find_if(shelf.begin(), shelf.end(), [](const ShelfEntry& e) { return !e.pinned; });
    shelf.insert(pos, ShelfEntry{target, true, fileName, false, false, 0, ItemOrigin::Generated});
    return target;
}

void DropStore::setPinnedPath(std::filesystem::path path) {
    pinnedFile = std::move(path);
    pinnedFilesDir = pinnedFile.empty() ? std::filesystem::path{} : (pinnedFile.parent_path() / L"PinnedFiles");
    loadPinned();
}

void DropStore::loadPinned() {
    if (pinnedFile.empty()) return;
    std::ifstream input(pinnedFile, std::ios::binary);
    if (!input) return;
    std::string bytes(std::istreambuf_iterator<char>(input), {});
    if (bytes.empty()) return;
    JsonParser parser{bytes, 0};
    std::vector<ShelfEntry> loadedShelf;
    std::vector<ClipboardEntry> loadedClip;
    if (!parser.parsePinnedStore(loadedShelf, loadedClip)) return;
    std::error_code ec;
    for (auto& s : loadedShelf) {
        if (std::filesystem::exists(s.path, ec)) shelf.push_back(std::move(s));
    }
    for (auto& c : loadedClip) clipboard.push_back(std::move(c));
}

bool DropStore::savePinned() const {
    if (pinnedFile.empty()) return true;
    std::string out = "{\n  \"shelf\": [";
    bool firstShelf = true;
    for (const auto& s : shelf) {
        if (!s.pinned) continue;
        if (!firstShelf) out += ",";
        firstShelf = false;
        out += "\n    {\"path\":";
        appendJsonString(out, s.path.wstring());
        out += ",\"displayName\":";
        appendJsonString(out, s.displayName);
        out += ",\"temporary\":";
        out += (s.temporary ? "true" : "false");
        out += ",\"origin\":";
        appendJsonString(out, originToStr(s.origin));
        out += "}";
    }
    out += "\n  ],\n  \"clipboard\": [";
    bool firstClip = true;
    for (const auto& c : clipboard) {
        if (!c.pinned) continue;
        if (!firstClip) out += ",";
        firstClip = false;
        out += "\n    {\"text\":";
        appendJsonString(out, c.text);
        out += ",\"origin\":";
        appendJsonString(out, originToStr(c.origin));
        out += "}";
    }
    out += "\n  ]\n}\n";
    return writeAtomicUtf8(pinnedFile, out);
}

void DropStore::setShelfPinnedState(ShelfEntry& entry, bool pin) {
    if (entry.pinned == pin) return;
    std::error_code ec;
    if (pin) {
        if (entry.temporary && !pinnedFilesDir.empty() && std::filesystem::exists(entry.path, ec)) {
            std::filesystem::create_directories(pinnedFilesDir, ec);
            auto dest = pinnedFilesDir / entry.path.filename();
            if (entry.path != dest) {
                if (MoveFileExW(entry.path.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
                    entry.path = std::move(dest);
                }
            }
        }
        entry.pinned = true;
        entry.expireAtTick = 0;
    } else {
        entry.pinned = false;
        if (!pinnedFilesDir.empty() && entry.path.parent_path() == pinnedFilesDir) {
            entry.temporary = true;
        }
    }
}

bool DropStore::matchesOriginFilter(ItemOrigin origin, OriginFilter filter) {
    if (filter == OriginFilter::All) return true;
    if (filter == OriginFilter::Auto) return origin == ItemOrigin::SystemCopy;
    return origin != ItemOrigin::SystemCopy;
}

bool DropStore::addShelfPaths(const std::vector<std::filesystem::path>& paths, ItemOrigin origin) {
    if (paths.empty()) return false;
    std::vector<ShelfEntry> toAdd;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        // Avoid duplicating an identical unpinned entry already on shelf (remove old copy so it bubbles up)
        auto existing = std::find_if(shelf.begin(), shelf.end(), [&](const ShelfEntry& e) {
            return !e.pinned && _wcsicmp(e.path.c_str(), p.c_str()) == 0;
        });
        if (existing != shelf.end()) shelf.erase(existing);
        bool alreadyPinned = false;
        for (const auto& e : shelf) {
            if (e.pinned && _wcsicmp(e.path.c_str(), p.c_str()) == 0) { alreadyPinned = true; break; }
        }
        if (!alreadyPinned) toAdd.push_back(ShelfEntry{p, false, {}, false, false, 0, origin});
    }
    if (toAdd.empty()) return false;
    auto pos = std::find_if(shelf.begin(), shelf.end(), [](const ShelfEntry& e) { return !e.pinned; });
    shelf.insert(pos, toAdd.begin(), toAdd.end());
    return true;
}

bool DropStore::removeShelfItem(size_t index) {
    if (index >= shelf.size() || shelf[index].pinned) return false;
    if (shelf[index].temporary) DeleteFileW(shelf[index].path.c_str());
    shelf.erase(shelf.begin() + static_cast<ptrdiff_t>(index));
    return true;
}

size_t DropStore::removeSelectedShelf() {
    size_t removed = 0;
    for (auto it = shelf.begin(); it != shelf.end();) {
        if (it->selected && !it->pinned) {
            if (it->temporary) DeleteFileW(it->path.c_str());
            it = shelf.erase(it);
            ++removed;
        } else {
            if (it->selected) {
                it->selected = false;
                it->selectionOrder = 0;
            }
            ++it;
        }
    }
    return removed;
}

void DropStore::clearShelf(OriginFilter filter) {
    for (auto it = shelf.begin(); it != shelf.end();) {
        if (it->pinned || !matchesOriginFilter(it->origin, filter)) {
            ++it;
        } else {
            if (it->temporary) DeleteFileW(it->path.c_str());
            it = shelf.erase(it);
        }
    }
}

void DropStore::toggleShelfSelection(size_t index) {
    if (index >= shelf.size()) return;
    shelf[index].selected = !shelf[index].selected;
    shelf[index].selectionOrder = shelf[index].selected ? nextSelectionSeq++ : 0;
}

void DropStore::selectShelfRange(size_t a, size_t b, OriginFilter filter) {
    if (shelf.empty()) return;
    const size_t lo = std::min(a, b);
    const size_t hi = std::min(std::max(a, b), shelf.size() - 1);
    for (size_t i = lo; i <= hi; ++i) {
        if (!matchesOriginFilter(shelf[i].origin, filter)) continue;
        if (!shelf[i].selected) {
            shelf[i].selected = true;
            shelf[i].selectionOrder = nextSelectionSeq++;
        }
    }
}

void DropStore::selectAllShelf(OriginFilter filter) {
    for (auto& entry : shelf) {
        if (!matchesOriginFilter(entry.origin, filter)) continue;
        if (!entry.selected) {
            entry.selected = true;
            entry.selectionOrder = nextSelectionSeq++;
        }
    }
}

void DropStore::clearShelfSelection() {
    for (auto& entry : shelf) {
        entry.selected = false;
        entry.selectionOrder = 0;
    }
}

void DropStore::invertShelfSelection(OriginFilter filter) {
    for (auto& entry : shelf) {
        if (!matchesOriginFilter(entry.origin, filter)) continue;
        entry.selected = !entry.selected;
        entry.selectionOrder = entry.selected ? nextSelectionSeq++ : 0;
    }
}

size_t DropStore::selectedShelfCount() const {
    size_t count = 0;
    for (const auto& entry : shelf) {
        if (entry.selected) ++count;
    }
    return count;
}

bool DropStore::allSelectedShelfPinned() const {
    bool any = false;
    for (const auto& entry : shelf) {
        if (!entry.selected) continue;
        any = true;
        if (!entry.pinned) return false;
    }
    return any;
}

bool DropStore::toggleShelfPin(size_t index) {
    if (index >= shelf.size()) return false;
    setShelfPinnedState(shelf[index], !shelf[index].pinned);
    return savePinned();
}

bool DropStore::pinSelectedShelf() {
    if (selectedShelfCount() == 0) return false;
    const bool targetPin = !allSelectedShelfPinned();
    for (auto& entry : shelf) {
        if (entry.selected) setShelfPinnedState(entry, targetPin);
    }
    return savePinned();
}

bool DropStore::renameShelfItem(size_t index, std::wstring newName) {
    if (index >= shelf.size()) return false;
    auto clean = sanitizeFileName(std::move(newName));
    if (clean.empty()) return false;
    shelf[index].displayName = std::move(clean);
    if (shelf[index].pinned) savePinned();
    return true;
}

void DropStore::setPairsPath(std::filesystem::path path) {
    pairsFile = std::move(path);
    loadPairs();
}

void DropStore::loadPairs() {
    pairs.clear();
    if (pairsFile.empty()) return;
    std::ifstream input(pairsFile, std::ios::binary);
    if (!input) return;
    std::string bytes(std::istreambuf_iterator<char>(input), {});
    if (bytes.empty()) return;
    JsonParser parser{bytes, 0};
    std::vector<WindowPair> parsed;
    if (parser.parsePairs(parsed)) pairs = std::move(parsed);
}

bool DropStore::savePairs() const {
    if (pairsFile.empty()) return true;
    std::string out = "[\n";
    auto writeTarget = [&](const WindowTarget& t) {
        out += "{";
        out += "\"title\":"; appendJsonString(out, t.title);
        out += ",\"process\":"; appendJsonString(out, t.processName);
        out += ",\"exe\":"; appendJsonString(out, t.exePath);
        out += ",\"class\":"; appendJsonString(out, t.className);
        out += ",\"monitor\":"; appendJsonString(out, t.monitorDevice);
        out += ",\"zone\":"; appendJsonString(out, zoneToStr(t.zone));
        out += "}";
    };
    for (size_t i = 0; i < pairs.size(); ++i) {
        if (i) out += ",\n";
        out += "  {\"name\":";
        appendJsonString(out, pairs[i].name);
        out += ",\"pinned\":";
        out += (pairs[i].pinned ? "true" : "false");
        out += ",\"left\":";
        writeTarget(pairs[i].left);
        out += ",\"right\":";
        writeTarget(pairs[i].right);
        out += "}";
    }
    out += "\n]\n";
    return writeAtomicUtf8(pairsFile, out);
}

bool DropStore::addPair(WindowPair pair) {
    auto pos = std::find_if(pairs.begin(), pairs.end(), [](const WindowPair& p) { return !p.pinned; });
    pairs.insert(pos, std::move(pair));
    return savePairs();
}

bool DropStore::swapPair(size_t index) {
    if (index >= pairs.size()) return false;
    std::swap(pairs[index].left, pairs[index].right);
    auto label = [](const WindowTarget& t) {
        if (!t.processName.empty()) {
            auto p = std::filesystem::path(t.processName).stem().wstring();
            return p.empty() ? t.processName : p;
        }
        return t.title;
    };
    pairs[index].name = label(pairs[index].left) + L"  \u21C4  " + label(pairs[index].right);
    return savePairs();
}

bool DropStore::removePair(size_t index) {
    if (index >= pairs.size() || pairs[index].pinned) return false;
    pairs.erase(pairs.begin() + static_cast<ptrdiff_t>(index));
    return savePairs();
}

size_t DropStore::removeSelectedPairs() {
    size_t removed = 0;
    for (auto it = pairs.begin(); it != pairs.end();) {
        if (it->selected && !it->pinned) {
            it = pairs.erase(it);
            ++removed;
        } else {
            it->selected = false;
            ++it;
        }
    }
    if (removed > 0) savePairs();
    return removed;
}

void DropStore::clearPairs() {
    pairs.erase(std::remove_if(pairs.begin(), pairs.end(), [](const WindowPair& p) { return !p.pinned; }),
                pairs.end());
    savePairs();
}

void DropStore::togglePairSelection(size_t index) {
    if (index < pairs.size()) pairs[index].selected = !pairs[index].selected;
}

void DropStore::selectPairRange(size_t a, size_t b) {
    if (pairs.empty()) return;
    const size_t lo = std::min(a, b);
    const size_t hi = std::min(std::max(a, b), pairs.size() - 1);
    for (size_t i = lo; i <= hi; ++i) pairs[i].selected = true;
}

void DropStore::selectAllPairs() {
    for (auto& p : pairs) p.selected = true;
}

void DropStore::clearPairSelection() {
    for (auto& p : pairs) p.selected = false;
}

void DropStore::invertPairSelection() {
    for (auto& p : pairs) p.selected = !p.selected;
}

size_t DropStore::selectedPairCount() const {
    size_t count = 0;
    for (const auto& p : pairs) {
        if (p.selected) ++count;
    }
    return count;
}

bool DropStore::allSelectedPairsPinned() const {
    bool any = false;
    for (const auto& p : pairs) {
        if (!p.selected) continue;
        any = true;
        if (!p.pinned) return false;
    }
    return any;
}

bool DropStore::togglePairPin(size_t index) {
    if (index >= pairs.size()) return false;
    pairs[index].pinned = !pairs[index].pinned;
    return savePairs();
}

bool DropStore::pinSelectedPairs() {
    if (selectedPairCount() == 0) return false;
    const bool targetPin = !allSelectedPairsPinned();
    for (auto& p : pairs) {
        if (p.selected) p.pinned = targetPin;
    }
    return savePairs();
}

bool DropStore::cyclePairMonitor(size_t index, bool rightSide, const std::vector<MonitorChoice>& monitors) {
    if (index >= pairs.size() || monitors.empty()) return false;
    WindowTarget& target = rightSide ? pairs[index].right : pairs[index].left;
    int cur = -1;
    for (size_t i = 0; i < monitors.size(); ++i) {
        if (_wcsicmp(target.monitorDevice.c_str(), monitors[i].deviceName.c_str()) == 0) {
            cur = static_cast<int>(i);
            break;
        }
    }
    const int next = cur + 1;
    if (next >= static_cast<int>(monitors.size())) target.monitorDevice.clear(); // Auto
    else target.monitorDevice = monitors[static_cast<size_t>(next)].deviceName;
    return savePairs();
}

bool DropStore::cyclePairZone(size_t index, bool rightSide) {
    if (index >= pairs.size()) return false;
    WindowTarget& target = rightSide ? pairs[index].right : pairs[index].left;
    switch (target.zone) {
    case WindowZone::Auto: target.zone = WindowZone::LeftHalf; break;
    case WindowZone::LeftHalf: target.zone = WindowZone::RightHalf; break;
    case WindowZone::RightHalf: target.zone = WindowZone::TopHalf; break;
    case WindowZone::TopHalf: target.zone = WindowZone::BottomHalf; break;
    case WindowZone::BottomHalf: target.zone = WindowZone::Full; break;
    case WindowZone::Full: target.zone = WindowZone::Auto; break;
    }
    return savePairs();
}

void DropStore::addClipboardText(std::wstring text, ItemOrigin origin) {
    if (text.empty()) return;
    if (text.size() > 32768) text.resize(32768);
    auto it = std::find_if(clipboard.begin(), clipboard.end(), [&](const ClipboardEntry& e) {
        return e.text == text;
    });
    if (it != clipboard.end()) {
        if (it->pinned) return;
        if (it->origin == ItemOrigin::ManualDrop) origin = ItemOrigin::ManualDrop;
        clipboard.erase(it);
    }
    auto insertPos = std::find_if(clipboard.begin(), clipboard.end(), [](const ClipboardEntry& e) {
        return !e.pinned;
    });
    clipboard.insert(insertPos, ClipboardEntry{std::move(text), false, false, 0, origin});
    size_t unpinnedAuto = 0;
    for (auto cIt = clipboard.begin(); cIt != clipboard.end();) {
        if (cIt->pinned || cIt->origin != ItemOrigin::SystemCopy) {
            ++cIt;
        } else if (++unpinnedAuto > 30) {
            cIt = clipboard.erase(cIt);
        } else {
            ++cIt;
        }
    }
}

bool DropStore::updateClipboardEntry(size_t index, std::wstring text) {
    if (index >= clipboard.size()) return false;
    if (text.size() > 32768) text.resize(32768);
    if (clipboard[index].text == text) return true;
    clipboard[index].text = std::move(text);
    if (clipboard[index].pinned) savePinned();
    return true;
}

bool DropStore::removeClipboardEntry(size_t index) {
    if (index >= clipboard.size() || clipboard[index].pinned) return false;
    clipboard.erase(clipboard.begin() + static_cast<ptrdiff_t>(index));
    return true;
}

size_t DropStore::removeSelectedClipboard() {
    size_t removed = 0;
    for (auto it = clipboard.begin(); it != clipboard.end();) {
        if (it->selected && !it->pinned) {
            it = clipboard.erase(it);
            ++removed;
        } else {
            if (it->selected) {
                it->selected = false;
                it->selectionOrder = 0;
            }
            ++it;
        }
    }
    return removed;
}

void DropStore::clearClipboard(OriginFilter filter) {
    clipboard.erase(std::remove_if(clipboard.begin(), clipboard.end(),
                                   [&](const ClipboardEntry& e) {
                                       return !e.pinned && matchesOriginFilter(e.origin, filter);
                                   }),
                    clipboard.end());
}

void DropStore::toggleClipboardSelection(size_t index) {
    if (index >= clipboard.size()) return;
    clipboard[index].selected = !clipboard[index].selected;
    clipboard[index].selectionOrder = clipboard[index].selected ? nextSelectionSeq++ : 0;
}

void DropStore::selectClipboardRange(size_t a, size_t b, OriginFilter filter) {
    if (clipboard.empty()) return;
    const size_t lo = std::min(a, b);
    const size_t hi = std::min(std::max(a, b), clipboard.size() - 1);
    for (size_t i = lo; i <= hi; ++i) {
        if (!matchesOriginFilter(clipboard[i].origin, filter)) continue;
        if (!clipboard[i].selected) {
            clipboard[i].selected = true;
            clipboard[i].selectionOrder = nextSelectionSeq++;
        }
    }
}

void DropStore::selectAllClipboard(OriginFilter filter) {
    for (auto& entry : clipboard) {
        if (!matchesOriginFilter(entry.origin, filter)) continue;
        if (!entry.selected) {
            entry.selected = true;
            entry.selectionOrder = nextSelectionSeq++;
        }
    }
}

void DropStore::clearClipboardSelection() {
    for (auto& entry : clipboard) {
        entry.selected = false;
        entry.selectionOrder = 0;
    }
}

void DropStore::invertClipboardSelection(OriginFilter filter) {
    for (auto& entry : clipboard) {
        if (!matchesOriginFilter(entry.origin, filter)) continue;
        entry.selected = !entry.selected;
        entry.selectionOrder = entry.selected ? nextSelectionSeq++ : 0;
    }
}

size_t DropStore::selectedClipboardCount() const {
    size_t count = 0;
    for (const auto& entry : clipboard) {
        if (entry.selected) ++count;
    }
    return count;
}

int DropStore::clipboardSelectionRank(size_t index) const {
    if (index >= clipboard.size() || !clipboard[index].selected) return 0;
    const uint64_t targetOrder = clipboard[index].selectionOrder;
    int rank = 1;
    for (size_t i = 0; i < clipboard.size(); ++i) {
        if (i == index || !clipboard[i].selected) continue;
        if (clipboard[i].selectionOrder < targetOrder ||
            (clipboard[i].selectionOrder == targetOrder && i < index)) {
            ++rank;
        }
    }
    return rank;
}

bool DropStore::allSelectedClipboardPinned() const {
    bool any = false;
    for (const auto& entry : clipboard) {
        if (!entry.selected) continue;
        any = true;
        if (!entry.pinned) return false;
    }
    return any;
}

bool DropStore::toggleClipboardPin(size_t index) {
    if (index >= clipboard.size()) return false;
    clipboard[index].pinned = !clipboard[index].pinned;
    if (clipboard[index].pinned) clipboard[index].expireAtTick = 0;
    return savePinned();
}

bool DropStore::pinSelectedClipboard() {
    if (selectedClipboardCount() == 0) return false;
    const bool targetPin = !allSelectedClipboardPinned();
    for (auto& entry : clipboard) {
        if (entry.selected) {
            entry.pinned = targetPin;
            if (targetPin) entry.expireAtTick = 0;
        }
    }
    return savePinned();
}

std::wstring DropStore::joinedSelectedClipboard() const {
    std::vector<size_t> indices;
    indices.reserve(clipboard.size());
    for (size_t i = 0; i < clipboard.size(); ++i) {
        if (clipboard[i].selected) indices.push_back(i);
    }
    std::stable_sort(indices.begin(), indices.end(), [&](size_t a, size_t b) {
        if (clipboard[a].selectionOrder != clipboard[b].selectionOrder)
            return clipboard[a].selectionOrder < clipboard[b].selectionOrder;
        return a < b;
    });
    std::wstring joined;
    for (size_t idx : indices) {
        if (!joined.empty()) joined += L"\r\n";
        joined += clipboard[idx].text;
    }
    return joined;
}

bool DropStore::moveClipboardEntryToNotes(size_t index) {
    if (index >= clipboard.size()) return false;
    if (!appendNote(clipboard[index].text)) return false;
    if (!clipboard[index].pinned) {
        clipboard.erase(clipboard.begin() + static_cast<ptrdiff_t>(index));
    }
    return true;
}

size_t DropStore::moveSelectedClipboardToNotes() {
    const std::wstring joined = joinedSelectedClipboard();
    if (joined.empty() || !appendNote(joined)) return 0;
    size_t count = 0;
    for (auto it = clipboard.begin(); it != clipboard.end();) {
        if (it->selected) {
            ++count;
            if (!it->pinned) {
                it = clipboard.erase(it);
                continue;
            }
            it->selected = false;
            it->selectionOrder = 0;
        }
        ++it;
    }
    return count;
}

void DropStore::scheduleShelfExpire(const std::vector<std::filesystem::path>& paths, ULONGLONG expireAtTick) {
    if (expireAtTick == 0 || paths.empty()) return;
    for (auto& entry : shelf) {
        if (entry.pinned) continue;
        for (const auto& p : paths) {
            if (_wcsicmp(entry.path.c_str(), p.c_str()) == 0) {
                entry.expireAtTick = expireAtTick;
                break;
            }
        }
    }
}

void DropStore::scheduleClipboardExpire(const std::vector<std::wstring>& texts, ULONGLONG expireAtTick) {
    if (expireAtTick == 0 || texts.empty()) return;
    for (auto& entry : clipboard) {
        if (entry.pinned) continue;
        for (const auto& t : texts) {
            if (entry.text == t) {
                entry.expireAtTick = expireAtTick;
                break;
            }
        }
    }
}

bool DropStore::hasPendingExpiry() const {
    for (const auto& entry : shelf) {
        if (!entry.pinned && entry.expireAtTick != 0) return true;
    }
    for (const auto& entry : clipboard) {
        if (!entry.pinned && entry.expireAtTick != 0) return true;
    }
    return false;
}

size_t DropStore::purgeExpired(ULONGLONG nowTick, bool& shelfChanged, bool& clipChanged) {
    shelfChanged = false;
    clipChanged = false;
    size_t removed = 0;
    for (auto it = shelf.begin(); it != shelf.end();) {
        if (!it->pinned && it->expireAtTick != 0 && nowTick >= it->expireAtTick) {
            if (it->temporary) DeleteFileW(it->path.c_str());
            it = shelf.erase(it);
            shelfChanged = true;
            ++removed;
        } else {
            ++it;
        }
    }
    for (auto it = clipboard.begin(); it != clipboard.end();) {
        if (!it->pinned && it->expireAtTick != 0 && nowTick >= it->expireAtTick) {
            it = clipboard.erase(it);
            clipChanged = true;
            ++removed;
        } else {
            ++it;
        }
    }
    return removed;
}

DropStore::~DropStore() {
    for (const auto& entry : shelf) {
        if (entry.temporary && !entry.pinned) DeleteFileW(entry.path.c_str());
    }
}
