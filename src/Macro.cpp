#include "Macro.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <matjson.hpp>
#include <optional>
#include <sstream>
#include <utility>

// Macro format specs below were taken from the open-source macro converter
// "nat-converter" (https://github.com/peonii/nat-converter), which documents
// each format's layout. Nothing here is guessed: every parser follows the
// reference implementation for that format.

namespace macroassist {
namespace {

constexpr size_t kMaxFileSize = 64u * 1024u * 1024u;
constexpr size_t kMaxEvents = 2000000;

// ---------- little-endian readers (bounds-checked, no exceptions) ----------

bool readU16(const std::vector<uint8_t>& b, size_t off, uint16_t& out) {
    if (off + 2 > b.size()) return false;
    out = static_cast<uint16_t>(b[off] | (b[off + 1] << 8));
    return true;
}

bool readU32(const std::vector<uint8_t>& b, size_t off, uint32_t& out) {
    if (off + 4 > b.size()) return false;
    out = static_cast<uint32_t>(b[off]) |
        (static_cast<uint32_t>(b[off + 1]) << 8) |
        (static_cast<uint32_t>(b[off + 2]) << 16) |
        (static_cast<uint32_t>(b[off + 3]) << 24);
    return true;
}

bool readU64(const std::vector<uint8_t>& b, size_t off, uint64_t& out) {
    if (off + 8 > b.size()) return false;
    out = 0;
    for (int i = 0; i < 8; ++i) out |= static_cast<uint64_t>(b[off + i]) << (8 * i);
    return true;
}

bool readI32(const std::vector<uint8_t>& b, size_t off, int32_t& out) {
    uint32_t u = 0;
    if (!readU32(b, off, u)) return false;
    std::memcpy(&out, &u, sizeof(out));
    return true;
}

bool readF32(const std::vector<uint8_t>& b, size_t off, float& out) {
    uint32_t u = 0;
    if (!readU32(b, off, u)) return false;
    std::memcpy(&out, &u, sizeof(out));
    return true;
}

bool readF64(const std::vector<uint8_t>& b, size_t off, double& out) {
    if (off + 8 > b.size()) return false;
    uint64_t u = 0;
    for (int i = 0; i < 8; ++i) u |= static_cast<uint64_t>(b[off + i]) << (8 * i);
    std::memcpy(&out, &u, sizeof(out));
    return true;
}

bool readBigF32(const std::vector<uint8_t>& b, size_t off, float& out) {
    if (off + 4 > b.size()) return false;
    uint32_t u = (static_cast<uint32_t>(b[off]) << 24) |
        (static_cast<uint32_t>(b[off + 1]) << 16) |
        (static_cast<uint32_t>(b[off + 2]) << 8) |
        static_cast<uint32_t>(b[off + 3]);
    std::memcpy(&out, &u, sizeof(out));
    return true;
}

bool readBigF64(const std::vector<uint8_t>& b, size_t off, double& out) {
    if (off + 8 > b.size()) return false;
    uint64_t u = 0;
    for (int i = 0; i < 8; ++i) u = (u << 8) | b[off + i];
    std::memcpy(&out, &u, sizeof(out));
    return true;
}

bool readI16(const std::vector<uint8_t>& b, size_t off, int16_t& out) {
    uint16_t u = 0;
    if (!readU16(b, off, u)) return false;
    std::memcpy(&out, &u, sizeof(out));
    return true;
}

bool startsWith(const std::vector<uint8_t>& b, const char* magic) {
    size_t n = std::strlen(magic);
    if (b.size() < n) return false;
    return std::memcmp(b.data(), magic, n) == 0;
}

bool fpsSane(double fps) {
    return fps >= 1.0 && fps <= 10000.0 && std::isfinite(fps);
}

void addEvent(
    Macro& macro,
    int frame,
    bool down,
    bool player2,
    int button = 1,
    std::optional<double> explicitTime = std::nullopt
) {
    MacroEvent event;
    event.frame = frame;
    event.down = down;
    event.player2 = player2;
    event.button = button;
    if (explicitTime.has_value()) {
        event.hasExplicitTime = true;
        event.explicitTime = *explicitTime;
    }
    macro.events.push_back(event);
}

bool finishMacro(Macro& macro) {
    if (macro.events.empty() || macro.events.size() > kMaxEvents) return false;
    if (!fpsSane(macro.fps)) return false;
    for (const auto& event : macro.events) {
        if (event.frame < 0) return false;
        if (event.hasExplicitTime && (!std::isfinite(event.explicitTime) || event.explicitTime < 0.0)) return false;
    }
    std::stable_sort(
        macro.events.begin(), macro.events.end(),
        [&macro](const MacroEvent& a, const MacroEvent& b) {
            return macro.timeOf(a) < macro.timeOf(b);
        }
    );
    return true;
}

// ---------- text helpers (no exceptions) ----------

std::string trim(const std::string& s) {
    size_t begin = 0;
    while (begin < s.size() && (s[begin] == ' ' || s[begin] == '\t' || s[begin] == '\r' || s[begin] == '\n')) ++begin;
    size_t end = s.size();
    while (end > begin && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) --end;
    return s.substr(begin, end - begin);
}

bool parseLong(const std::string& s, long& out) {
    std::string t = trim(s);
    if (t.empty()) return false;
    char* end = nullptr;
    out = std::strtol(t.c_str(), &end, 10);
    return end != t.c_str() && *end == '\0';
}

bool parseDouble(const std::string& s, double& out) {
    std::string t = trim(s);
    if (t.empty()) return false;
    char* end = nullptr;
    out = std::strtod(t.c_str(), &end);
    return end != t.c_str() && *end == '\0';
}

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) lines.push_back(line);
    return lines;
}

std::vector<std::string> splitChar(const std::string& s, char delim) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t pos = s.find(delim, start);
        if (pos == std::string::npos) {
            parts.push_back(s.substr(start));
            break;
        }
        parts.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

std::vector<std::string> splitWhitespace(const std::string& s) {
    std::vector<std::string> parts;
    std::istringstream stream(s);
    std::string part;
    while (stream >> part) parts.push_back(part);
    return parts;
}

std::string toLower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool readVarint(const std::vector<uint8_t>& bytes, size_t& offset, uint64_t& value) {
    value = 0;
    for (uint32_t i = 0; i < 9; ++i) {
        if (offset >= bytes.size()) return false;
        uint8_t byte = bytes[offset++];
        value |= static_cast<uint64_t>(byte & 0x7f) << (i * 7);
        if ((byte & 0x80) == 0) return true;
    }
    return false;
}

bool readVarString(const std::vector<uint8_t>& bytes, size_t& offset, std::string& value) {
    uint64_t length = 0;
    if (!readVarint(bytes, offset, length) || length > 65535 || length > bytes.size() - offset) return false;
    value.assign(reinterpret_cast<const char*>(bytes.data() + offset), static_cast<size_t>(length));
    offset += static_cast<size_t>(length);
    return true;
}

bool skipBytes(const std::vector<uint8_t>& bytes, size_t& offset, uint64_t length) {
    if (length > bytes.size() - offset) return false;
    offset += static_cast<size_t>(length);
    return true;
}

// ---------- JSON helpers (matjson) ----------

bool jsonGet(const matjson::Value& obj, const char* key, matjson::Value& out) {
    auto result = obj.get(key);
    if (result.isErr()) return false;
    out = result.unwrap();
    return true;
}

bool jsonNumber(const matjson::Value& value, double& out) {
    auto asDouble = value.asDouble();
    if (asDouble.isOk()) {
        out = asDouble.unwrap();
        return true;
    }
    auto asInt = value.asInt();
    if (asInt.isOk()) {
        out = static_cast<double>(asInt.unwrap());
        return true;
    }
    return false;
}

bool jsonFieldNumber(const matjson::Value& obj, const char* key, double& out) {
    matjson::Value value;
    if (!jsonGet(obj, key, value)) return false;
    return jsonNumber(value, out);
}

bool jsonFieldInt(const matjson::Value& obj, const char* key, int& out) {
    double number = 0;
    if (!jsonFieldNumber(obj, key, number)) return false;
    out = static_cast<int>(number);
    return true;
}

bool jsonFieldBool(const matjson::Value& obj, const char* key, bool& out) {
    matjson::Value value;
    if (!jsonGet(obj, key, value)) return false;
    auto asBool = value.asBool();
    if (asBool.isOk()) {
        out = asBool.unwrap();
        return true;
    }
    double number = 0;
    if (jsonNumber(value, number)) {
        out = number != 0.0;
        return true;
    }
    return false;
}

bool jsonFieldString(const matjson::Value& obj, const char* key, std::string& out) {
    matjson::Value value;
    if (!jsonGet(obj, key, value)) return false;
    auto asString = value.asString();
    if (asString.isErr()) return false;
    out = asString.unwrap();
    return true;
}

bool jsonFieldArray(const matjson::Value& obj, const char* key, std::vector<matjson::Value>& out) {
    matjson::Value value;
    if (!jsonGet(obj, key, value)) return false;
    auto asArray = value.asArray();
    if (asArray.isErr()) return false;
    out = asArray.unwrap();
    return true;
}

void jsonLevelInfo(const matjson::Value& root, Macro& macro) {
    matjson::Value level;
    if (!jsonGet(root, "level", level) || !level.isObject()) return;
    jsonFieldInt(level, "id", macro.levelId);
    jsonFieldString(level, "name", macro.levelName);
}

// GDR JSON (.gdr.json): { framerate, inputs: [{frame, down, 2p, btn}], level: {id, name} }
bool parseGdrJson(const matjson::Value& root, Macro& macro) {
    std::vector<matjson::Value> inputs;
    if (!jsonFieldArray(root, "inputs", inputs) || inputs.empty()) return false;
    // Echo's JSON also uses "inputs", but its entries carry "holding".
    matjson::Value first;
    if (!jsonGet(inputs[0], "frame", first)) return false;
    if (jsonGet(inputs[0], "holding", first)) return false;

    macro.format = "GDR JSON";
    macro.fps = 240.0;
    jsonFieldNumber(root, "framerate", macro.fps);
    jsonLevelInfo(root, macro);
    for (const auto& input : inputs) {
        int frame = 0;
        bool down = false;
        bool player2 = false;
        int button = 1;
        if (!jsonFieldInt(input, "frame", frame)) return false;
        if (!jsonFieldBool(input, "down", down)) return false;
        jsonFieldBool(input, "2p", player2);
        jsonFieldInt(input, "btn", button);
        addEvent(macro, frame, down, player2, button);
    }
    return finishMacro(macro);
}

// Mega Hack Replay JSON (.mhr.json): { events: [{frame, down, p2}], meta: {fps} }
bool parseMhrJson(const matjson::Value& root, Macro& macro) {
    std::vector<matjson::Value> events;
    if (!jsonFieldArray(root, "events", events) || events.empty()) return false;
    matjson::Value meta;
    if (!jsonGet(root, "meta", meta) || !meta.isObject()) return false;

    macro.format = "Mega Hack Replay JSON";
    macro.fps = 240.0;
    jsonFieldNumber(meta, "fps", macro.fps);
    for (const auto& event : events) {
        int frame = 0;
        bool down = false;
        bool player2 = false;
        if (!jsonFieldInt(event, "frame", frame)) return false;
        jsonFieldBool(event, "down", down);
        jsonFieldBool(event, "p2", player2);
        addEvent(macro, frame, down, player2);
    }
    return finishMacro(macro);
}

// TASBot (.json): { fps, macro: [{frame, player_1: {click}, player_2: {click}}] }
// click: 1 = down, 2 = up, 0 = nothing.
bool parseTasbotJson(const matjson::Value& root, Macro& macro) {
    std::vector<matjson::Value> clicks;
    if (!jsonFieldArray(root, "macro", clicks) || clicks.empty()) return false;

    macro.format = "TASBot";
    macro.fps = 240.0;
    jsonFieldNumber(root, "fps", macro.fps);
    for (const auto& click : clicks) {
        int frame = 0;
        if (!jsonFieldInt(click, "frame", frame)) return false;
        matjson::Value player1;
        matjson::Value player2;
        if (!jsonGet(click, "player_1", player1) || !jsonGet(click, "player_2", player2)) return false;
        int click1 = 0;
        int click2 = 0;
        jsonFieldInt(player1, "click", click1);
        jsonFieldInt(player2, "click", click2);
        if (click1 == 1) addEvent(macro, frame, true, false);
        else if (click1 == 2) addEvent(macro, frame, false, false);
        if (click2 == 1) addEvent(macro, frame, true, true);
        else if (click2 == 2) addEvent(macro, frame, false, true);
    }
    return finishMacro(macro);
}

// Echo new JSON (.json): { fps, inputs: [{frame, holding, player_2}] }
bool parseEchoNewJson(const matjson::Value& root, Macro& macro) {
    std::vector<matjson::Value> inputs;
    if (!jsonFieldArray(root, "inputs", inputs) || inputs.empty()) return false;
    matjson::Value probe;
    if (!jsonGet(inputs[0], "holding", probe)) return false;

    macro.format = "Echo JSON";
    macro.fps = 240.0;
    jsonFieldNumber(root, "fps", macro.fps);
    for (const auto& input : inputs) {
        int frame = 0;
        bool holding = false;
        bool player2 = false;
        if (!jsonFieldInt(input, "frame", frame)) return false;
        if (!jsonFieldBool(input, "holding", holding)) return false;
        jsonFieldBool(input, "player_2", player2);
        addEvent(macro, frame, holding, player2);
    }
    return finishMacro(macro);
}

// Echo old JSON (.json): { FPS, "Starting Frame", "Echo Replay": [{Frame, Hold, "Player 2"}] }
bool parseEchoOldJson(const matjson::Value& root, Macro& macro) {
    std::vector<matjson::Value> clicks;
    if (!jsonFieldArray(root, "Echo Replay", clicks) || clicks.empty()) return false;

    macro.format = "Echo (old) JSON";
    macro.fps = 240.0;
    jsonFieldNumber(root, "FPS", macro.fps);
    int startFrame = 0;
    jsonFieldInt(root, "Starting Frame", startFrame);
    for (const auto& click : clicks) {
        int frame = 0;
        bool hold = false;
        bool player2 = false;
        if (!jsonFieldInt(click, "Frame", frame)) return false;
        jsonFieldBool(click, "Hold", hold);
        jsonFieldBool(click, "Player 2", player2);
        addEvent(macro, frame + startFrame, hold, player2);
    }
    return finishMacro(macro);
}

bool parseJsonMacro(const std::vector<uint8_t>& bytes, Macro& macro) {
    std::string text(bytes.begin(), bytes.end());
    auto parsed = matjson::Value::parse(text);
    if (parsed.isErr()) return false;
    const matjson::Value& root = parsed.unwrap();
    if (!root.isObject()) return false;

    Macro candidate;
    if (parseMhrJson(root, candidate)) { macro = candidate; return true; }
    candidate = Macro{};
    if (parseTasbotJson(root, candidate)) { macro = candidate; return true; }
    candidate = Macro{};
    if (parseEchoOldJson(root, candidate)) { macro = candidate; return true; }
    candidate = Macro{};
    if (parseGdrJson(root, candidate)) { macro = candidate; return true; }
    candidate = Macro{};
    if (parseEchoNewJson(root, candidate)) { macro = candidate; return true; }
    return false;
}

// ---------- minimal MessagePack decoder (for GDR .gdr / .gdr2) ----------

struct MsgValue {
    enum class Type { Null, Bool, Int, UInt, Float, String, Array, Map };
    Type type = Type::Null;
    bool boolean = false;
    int64_t integer = 0;
    uint64_t uinteger = 0;
    double floating = 0;
    std::string str;
    std::vector<MsgValue> array;
    std::vector<std::pair<std::string, MsgValue>> map;

    const MsgValue* find(const std::string& key) const {
        if (type != Type::Map) return nullptr;
        for (const auto& entry : map) {
            if (entry.first == key) return &entry.second;
        }
        return nullptr;
    }
};

bool msgReadU8(const uint8_t*& p, const uint8_t* end, uint8_t& out) {
    if (p >= end) return false;
    out = *p++;
    return true;
}

bool msgReadBytes(const uint8_t*& p, const uint8_t* end, size_t count, const uint8_t*& out) {
    if (static_cast<size_t>(end - p) < count) return false;
    out = p;
    p += count;
    return true;
}

bool msgDecode(const uint8_t*& p, const uint8_t* end, MsgValue& out, int depth = 0) {
    if (depth > 32) return false;
    uint8_t tag = 0;
    if (!msgReadU8(p, end, tag)) return false;

    if (tag <= 0x7f) { // positive fixint
        out.type = MsgValue::Type::UInt;
        out.uinteger = tag;
        return true;
    }
    if (tag >= 0xe0) { // negative fixint
        out.type = MsgValue::Type::Int;
        out.integer = static_cast<int64_t>(tag) - 256;
        return true;
    }
    if (tag >= 0x80 && tag <= 0x8f) { // fixmap
        out.type = MsgValue::Type::Map;
        size_t count = tag & 0x0f;
        for (size_t i = 0; i < count; ++i) {
            MsgValue key;
            MsgValue value;
            if (!msgDecode(p, end, key, depth + 1)) return false;
            if (key.type != MsgValue::Type::String) return false;
            if (!msgDecode(p, end, value, depth + 1)) return false;
            out.map.emplace_back(key.str, std::move(value));
        }
        return true;
    }
    if (tag >= 0x90 && tag <= 0x9f) { // fixarray
        out.type = MsgValue::Type::Array;
        size_t count = tag & 0x0f;
        for (size_t i = 0; i < count; ++i) {
            MsgValue item;
            if (!msgDecode(p, end, item, depth + 1)) return false;
            out.array.push_back(std::move(item));
        }
        return true;
    }
    if (tag >= 0xa0 && tag <= 0xbf) { // fixstr
        out.type = MsgValue::Type::String;
        const uint8_t* data = nullptr;
        if (!msgReadBytes(p, end, tag & 0x1f, data)) return false;
        out.str.assign(reinterpret_cast<const char*>(data), tag & 0x1f);
        return true;
    }

    switch (tag) {
        case 0xc0: out.type = MsgValue::Type::Null; return true;
        case 0xc2: out.type = MsgValue::Type::Bool; out.boolean = false; return true;
        case 0xc3: out.type = MsgValue::Type::Bool; out.boolean = true; return true;
        case 0xca: { // float32
            const uint8_t* data = nullptr;
            if (!msgReadBytes(p, end, 4, data)) return false;
            uint32_t u = (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
                         (static_cast<uint32_t>(data[2]) << 8) | data[3];
            float f = 0;
            std::memcpy(&f, &u, sizeof(f));
            out.type = MsgValue::Type::Float;
            out.floating = f;
            return true;
        }
        case 0xcb: { // float64
            const uint8_t* data = nullptr;
            if (!msgReadBytes(p, end, 8, data)) return false;
            uint64_t u = 0;
            for (int i = 0; i < 8; ++i) u = (u << 8) | data[i];
            double d = 0;
            std::memcpy(&d, &u, sizeof(d));
            out.type = MsgValue::Type::Float;
            out.floating = d;
            return true;
        }
        case 0xcc: case 0xd0: { // uint8 / int8
            uint8_t v = 0;
            if (!msgReadU8(p, end, v)) return false;
            if (tag == 0xcc) { out.type = MsgValue::Type::UInt; out.uinteger = v; }
            else { out.type = MsgValue::Type::Int; out.integer = static_cast<int8_t>(v); }
            return true;
        }
        case 0xcd: case 0xd1: { // uint16 / int16
            const uint8_t* data = nullptr;
            if (!msgReadBytes(p, end, 2, data)) return false;
            uint16_t v = static_cast<uint16_t>((data[0] << 8) | data[1]);
            if (tag == 0xcd) { out.type = MsgValue::Type::UInt; out.uinteger = v; }
            else { out.type = MsgValue::Type::Int; out.integer = static_cast<int16_t>(v); }
            return true;
        }
        case 0xce: case 0xd2: { // uint32 / int32
            const uint8_t* data = nullptr;
            if (!msgReadBytes(p, end, 4, data)) return false;
            uint32_t v = (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
                         (static_cast<uint32_t>(data[2]) << 8) | data[3];
            if (tag == 0xce) { out.type = MsgValue::Type::UInt; out.uinteger = v; }
            else { out.type = MsgValue::Type::Int; out.integer = static_cast<int32_t>(v); }
            return true;
        }
        case 0xcf: case 0xd3: { // uint64 / int64
            const uint8_t* data = nullptr;
            if (!msgReadBytes(p, end, 8, data)) return false;
            uint64_t v = 0;
            for (int i = 0; i < 8; ++i) v = (v << 8) | data[i];
            if (tag == 0xcf) { out.type = MsgValue::Type::UInt; out.uinteger = v; }
            else { out.type = MsgValue::Type::Int; out.integer = static_cast<int64_t>(v); }
            return true;
        }
        case 0xd9: { // str8
            uint8_t len = 0;
            if (!msgReadU8(p, end, len)) return false;
            const uint8_t* data = nullptr;
            if (!msgReadBytes(p, end, len, data)) return false;
            out.type = MsgValue::Type::String;
            out.str.assign(reinterpret_cast<const char*>(data), len);
            return true;
        }
        case 0xda: case 0xdb: { // str16 / str32
            const uint8_t* data = nullptr;
            size_t len = 0;
            if (tag == 0xda) {
                if (!msgReadBytes(p, end, 2, data)) return false;
                len = static_cast<size_t>((data[0] << 8) | data[1]);
            } else {
                if (!msgReadBytes(p, end, 4, data)) return false;
                len = (static_cast<size_t>(data[0]) << 24) | (static_cast<size_t>(data[1]) << 16) |
                      (static_cast<size_t>(data[2]) << 8) | data[3];
            }
            if (!msgReadBytes(p, end, len, data)) return false;
            out.type = MsgValue::Type::String;
            out.str.assign(reinterpret_cast<const char*>(data), len);
            return true;
        }
        case 0xdc: case 0xdd: { // array16 / array32
            const uint8_t* data = nullptr;
            size_t count = 0;
            if (tag == 0xdc) {
                if (!msgReadBytes(p, end, 2, data)) return false;
                count = static_cast<size_t>((data[0] << 8) | data[1]);
            } else {
                if (!msgReadBytes(p, end, 4, data)) return false;
                count = (static_cast<size_t>(data[0]) << 24) | (static_cast<size_t>(data[1]) << 16) |
                        (static_cast<size_t>(data[2]) << 8) | data[3];
            }
            if (count > kMaxEvents) return false;
            out.type = MsgValue::Type::Array;
            for (size_t i = 0; i < count; ++i) {
                MsgValue item;
                if (!msgDecode(p, end, item, depth + 1)) return false;
                out.array.push_back(std::move(item));
            }
            return true;
        }
        case 0xde: case 0xdf: { // map16 / map32
            const uint8_t* data = nullptr;
            size_t count = 0;
            if (tag == 0xde) {
                if (!msgReadBytes(p, end, 2, data)) return false;
                count = static_cast<size_t>((data[0] << 8) | data[1]);
            } else {
                if (!msgReadBytes(p, end, 4, data)) return false;
                count = (static_cast<size_t>(data[0]) << 24) | (static_cast<size_t>(data[1]) << 16) |
                        (static_cast<size_t>(data[2]) << 8) | data[3];
            }
            if (count > kMaxEvents) return false;
            out.type = MsgValue::Type::Map;
            for (size_t i = 0; i < count; ++i) {
                MsgValue key;
                MsgValue value;
                if (!msgDecode(p, end, key, depth + 1)) return false;
                if (key.type != MsgValue::Type::String) return false;
                if (!msgDecode(p, end, value, depth + 1)) return false;
                out.map.emplace_back(key.str, std::move(value));
            }
            return true;
        }
        default:
            return false; // bin/ext types are not used by GDR
    }
}

bool msgAsInt(const MsgValue& value, int& out) {
    if (value.type == MsgValue::Type::Int) { out = static_cast<int>(value.integer); return true; }
    if (value.type == MsgValue::Type::UInt) { out = static_cast<int>(value.uinteger); return true; }
    if (value.type == MsgValue::Type::Float) { out = static_cast<int>(value.floating); return true; }
    return false;
}

bool msgAsDouble(const MsgValue& value, double& out) {
    if (value.type == MsgValue::Type::Float) { out = value.floating; return true; }
    int asInt = 0;
    if (msgAsInt(value, asInt)) { out = asInt; return true; }
    return false;
}

bool msgAsBool(const MsgValue& value, bool& out) {
    if (value.type == MsgValue::Type::Bool) { out = value.boolean; return true; }
    int asInt = 0;
    if (msgAsInt(value, asInt)) { out = asInt != 0; return true; }
    return false;
}

// GDReplayFormat 2 binary (.gdr2): "GDR", varint version 2, metadata, then
// delta-coded press/release inputs. Float metadata is big-endian; varints and
// flags follow the format's published gdr2 implementation.
bool parseGdr2Binary(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 3 || std::memcmp(bytes.data(), "GDR", 3) != 0) return false;
    size_t offset = 3;
    uint64_t version = 0;
    if (!readVarint(bytes, offset, version) || version != 2) return false;

    std::string inputTag;
    std::string author;
    std::string description;
    std::string botName;
    std::string levelName;
    float duration = 0;
    double fps = 0;
    uint64_t ignored = 0;
    uint64_t levelId = 0;
    if (!readVarString(bytes, offset, inputTag) ||
        !readVarString(bytes, offset, author) ||
        !readVarString(bytes, offset, description) ||
        !readBigF32(bytes, offset, duration)) return false;
    offset += 4;

    // game version, FPS, seed, coins, LDM and platformer flags
    if (!readVarint(bytes, offset, ignored) || !readBigF64(bytes, offset, fps)) return false;
    offset += 8;
    if (!readVarint(bytes, offset, ignored) || !readVarint(bytes, offset, ignored)) return false;
    if (offset + 2 > bytes.size()) return false;
    bool ldm = bytes[offset++] != 0;
    bool platformer = bytes[offset++] != 0;
    (void)duration;
    (void)ldm;

    uint64_t botVersion = 0;
    if (!readVarString(bytes, offset, botName) || !readVarint(bytes, offset, botVersion) ||
        !readVarint(bytes, offset, levelId) || !readVarString(bytes, offset, levelName)) return false;

    uint64_t extensionDataSize = 0;
    if (!readVarint(bytes, offset, extensionDataSize) || !skipBytes(bytes, offset, extensionDataSize)) return false;

    uint64_t deathCount = 0;
    if (!readVarint(bytes, offset, deathCount) || deathCount > kMaxEvents) return false;
    for (uint64_t i = 0; i < deathCount; ++i) {
        if (!readVarint(bytes, offset, ignored)) return false;
    }

    uint64_t inputCount = 0;
    uint64_t player1Count = 0;
    if (!readVarint(bytes, offset, inputCount) || !readVarint(bytes, offset, player1Count) ||
        inputCount == 0 || inputCount > kMaxEvents || player1Count > inputCount) return false;

    macro.format = "GDReplayFormat 2 (GDR2)";
    macro.fps = fps;
    macro.levelId = levelId <= static_cast<uint64_t>(INT32_MAX) ? static_cast<int>(levelId) : 0;
    macro.levelName = levelName;

    uint64_t previousFrame = 0;
    uint64_t player1Remaining = player1Count;
    for (uint64_t i = 0; i < inputCount; ++i) {
        uint64_t packed = 0;
        if (!readVarint(bytes, offset, packed)) return false;

        const uint64_t delta = platformer ? (packed >> 3) : (packed >> 1);
        if (delta > static_cast<uint64_t>(INT32_MAX) - previousFrame) return false;
        const uint64_t frame = previousFrame + delta;
        const int button = platformer ? static_cast<int>((packed >> 1) & 0x3) : 1;
        const bool down = (packed & 1) != 0;
        const bool player2 = player1Remaining == 0;

        if (!inputTag.empty()) {
            uint64_t extensionSize = 0;
            if (!readVarint(bytes, offset, extensionSize) || !skipBytes(bytes, offset, extensionSize)) return false;
        }

        if (button >= 1 && button <= 3) {
            addEvent(macro, static_cast<int>(frame), down, player2, button);
        }

        previousFrame = frame;
        if (player1Remaining > 0) {
            --player1Remaining;
            if (player1Remaining == 0) previousFrame = 0;
        }
    }

    return finishMacro(macro);
}

// GDR MessagePack (.gdr): the MessagePack encoding of the same schema as GDR JSON.
bool parseGdrMsgpack(const std::vector<uint8_t>& bytes, Macro& macro) {
    const uint8_t* p = bytes.data();
    const uint8_t* end = bytes.data() + bytes.size();
    MsgValue root;
    if (!msgDecode(p, end, root)) return false;
    if (root.type != MsgValue::Type::Map) return false;

    const MsgValue* inputs = root.find("inputs");
    if (!inputs || inputs->type != MsgValue::Type::Array || inputs->array.empty()) return false;

    macro.format = "GDR (binary)";
    macro.fps = 240.0;
    if (const MsgValue* fps = root.find("framerate")) msgAsDouble(*fps, macro.fps);
    if (const MsgValue* level = root.find("level")) {
        if (const MsgValue* id = level->find("id")) msgAsInt(*id, macro.levelId);
        if (const MsgValue* name = level->find("name")) {
            if (name->type == MsgValue::Type::String) macro.levelName = name->str;
        }
    }
    for (const auto& input : inputs->array) {
        const MsgValue* frame = input.find("frame");
        const MsgValue* down = input.find("down");
        if (!frame || !down) return false;
        int frameInt = 0;
        bool downBool = false;
        if (!msgAsInt(*frame, frameInt) || !msgAsBool(*down, downBool)) return false;
        bool player2 = false;
        int button = 1;
        if (const MsgValue* p2 = input.find("2p")) msgAsBool(*p2, player2);
        if (const MsgValue* btn = input.find("btn")) msgAsInt(*btn, button);
        addEvent(macro, frameInt, downBool, player2, button);
    }
    return finishMacro(macro);
}

// ---------- binary formats ----------

// GDMO .macro files do not have a magic prefix. The modern 2.2 layout stores
// an action count followed by 16-byte actions containing an absolute time in
// seconds; older files start with fps + action/frame-capture counts and use
// 24-byte frame-based actions. These are selected only with the .macro hint.
bool parseGdmo22(const std::vector<uint8_t>& bytes, Macro& macro) {
    uint32_t actionCount = 0;
    if (!readU32(bytes, 0, actionCount) || actionCount == 0 || actionCount > kMaxEvents) return false;
    uint64_t actionsEnd64 = 4u + static_cast<uint64_t>(actionCount) * 16u;
    if (actionsEnd64 + 4u > bytes.size()) return false;
    size_t actionsEnd = static_cast<size_t>(actionsEnd64);
    uint32_t correctionCount = 0;
    if (!readU32(bytes, actionsEnd, correctionCount) || correctionCount > kMaxEvents) return false;
    size_t correctionsStart = actionsEnd + 4;
    size_t correctionBytes = bytes.size() - correctionsStart;
    if (correctionCount == 0) {
        if (correctionBytes != 0) return false;
    } else {
        if (correctionBytes % correctionCount != 0) return false;
        size_t correctionSize = correctionBytes / correctionCount;
        if (correctionSize != 56 && correctionSize != 0x23a8) return false;
    }

    macro.format = "GDMO 2.2 (.macro)";
    macro.fps = 240.0;
    for (uint32_t i = 0; i < actionCount; ++i) {
        size_t offset = 4 + static_cast<size_t>(i) * 16;
        double time = 0;
        int32_t key = 0;
        if (!readF64(bytes, offset, time) || !readI32(bytes, offset + 8, key)) return false;
        bool down = bytes[offset + 12] != 0;
        bool isPlayer1 = bytes[offset + 13] != 0;
        if (!std::isfinite(time) || time < 0.0 || time * macro.fps > std::numeric_limits<int>::max()) return false;
        (void)key; // GDMO stores a key code; its reference replay parser treats actions as jump clicks.
        addEvent(macro, static_cast<int>(time * macro.fps), down, !isPlayer1, 1, time);
    }
    return finishMacro(macro);
}

bool parseGdmoLegacy(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 12) return false;
    float fps = 0;
    uint32_t actionCount = 0;
    uint32_t frameCaptureCount = 0;
    if (!readF32(bytes, 0, fps) || !readU32(bytes, 4, actionCount) ||
        !readU32(bytes, 8, frameCaptureCount)) return false;
    if (!fpsSane(fps) || actionCount == 0 || actionCount > kMaxEvents || frameCaptureCount > kMaxEvents) return false;
    uint64_t actionsEnd = 12u + static_cast<uint64_t>(actionCount) * 24u;
    if (actionsEnd > bytes.size()) return false;

    macro.format = "GDMO (.macro)";
    macro.fps = fps;
    for (uint32_t i = 0; i < actionCount; ++i) {
        size_t offset = 12 + static_cast<size_t>(i) * 24;
        uint32_t frame = 0;
        if (!readU32(bytes, offset + 4, frame)) return false;
        bool down = bytes[offset] != 0;
        bool player2 = bytes[offset + 1] != 0;
        addEvent(macro, static_cast<int>(frame), down, player2);
    }
    return finishMacro(macro);
}

bool parseGdmo(const std::vector<uint8_t>& bytes, Macro& macro) {
    Macro modern;
    if (parseGdmo22(bytes, modern)) {
        macro = modern;
        return true;
    }
    return parseGdmoLegacy(bytes, macro);
}

bool parseReplayEngine1(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 12) return false;
    float fps = 0;
    uint32_t frameCount = 0;
    uint32_t actionCount = 0;
    if (!readF32(bytes, 0, fps) || !readU32(bytes, 4, frameCount) ||
        !readU32(bytes, 8, actionCount)) return false;
    if (!fpsSane(fps) || frameCount > kMaxEvents || actionCount == 0 || actionCount > kMaxEvents) return false;

    uint64_t actionStart64 = 12u + static_cast<uint64_t>(frameCount) * 32u;
    if (actionStart64 > bytes.size()) return false;
    size_t actionStart = static_cast<size_t>(actionStart64);
    size_t actionBytes = bytes.size() - actionStart;
    if (actionBytes % actionCount != 0) return false;
    size_t actionSize = actionBytes / actionCount;
    if (actionSize != 8 && actionSize != 16) return false;

    macro.format = actionSize == 16 ? "ReplayEngine 1 (extended)" : "ReplayEngine 1";
    macro.fps = fps;
    for (uint32_t i = 0; i < actionCount; ++i) {
        size_t offset = actionStart + static_cast<size_t>(i) * actionSize;
        uint32_t frame = 0;
        if (!readU32(bytes, offset, frame)) return false;
        bool down = bytes[offset + 4] != 0;
        int button = 1;
        bool player2 = false;
        if (actionSize == 8) {
            player2 = bytes[offset + 5] != 0;
        } else {
            int32_t recordedButton = 0;
            if (!readI32(bytes, offset + 8, recordedButton)) return false;
            if (recordedButton >= 1 && recordedButton <= 3) button = recordedButton;
            player2 = bytes[offset + 12] != 0;
        }
        addEvent(macro, static_cast<int>(frame), down, player2, button);
    }
    return finishMacro(macro);
}

bool parseReplayEngine2(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 7 || !startsWith(bytes, "RE2")) return false;
    uint32_t count = 0;
    if (!readU32(bytes, 3, count) || count == 0 || count > kMaxEvents) return false;
    if (7u + static_cast<uint64_t>(count) * 16u != bytes.size()) return false;

    macro.format = "ReplayEngine 2";
    macro.fps = 240.0;
    for (uint32_t i = 0; i < count; ++i) {
        size_t offset = 7 + static_cast<size_t>(i) * 16;
        uint32_t frame = 0;
        int32_t button = 0;
        if (!readU32(bytes, offset, frame) || !readI32(bytes, offset + 8, button)) return false;
        if (button < 1 || button > 3) button = 1;
        addEvent(macro, static_cast<int>(frame), bytes[offset + 4] != 0, bytes[offset + 12] != 0, button);
    }
    return finishMacro(macro);
}

bool parseReplayEngine3(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 20) return false;
    float fps = 0;
    uint32_t p1Frames = 0, p2Frames = 0, p1Inputs = 0, p2Inputs = 0;
    if (!readF32(bytes, 0, fps) || !readU32(bytes, 4, p1Frames) ||
        !readU32(bytes, 8, p2Frames) || !readU32(bytes, 12, p1Inputs) ||
        !readU32(bytes, 16, p2Inputs)) return false;
    if (!fpsSane(fps) || p1Frames > kMaxEvents || p2Frames > kMaxEvents ||
        p1Inputs > kMaxEvents || p2Inputs > kMaxEvents || p1Inputs + static_cast<uint64_t>(p2Inputs) == 0) return false;

    uint64_t frameBytes = (static_cast<uint64_t>(p1Frames) + p2Frames) * 32u;
    uint64_t inputCount = static_cast<uint64_t>(p1Inputs) + p2Inputs;
    uint64_t expectedSize = 20u + frameBytes + inputCount * 16u;
    if (expectedSize != bytes.size()) return false;

    macro.format = "ReplayEngine 3";
    macro.fps = fps;
    size_t offset = static_cast<size_t>(20u + frameBytes);
    auto parseInputs = [&](uint32_t count, bool player2) {
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t frame = 0;
            int32_t button = 0;
            if (!readU32(bytes, offset, frame) || !readI32(bytes, offset + 8, button)) return false;
            bool down = bytes[offset + 4] != 0;
            if (button < 1 || button > 3) button = 1;
            addEvent(macro, static_cast<int>(frame), down, player2, button);
            offset += 16;
        }
        return true;
    };
    if (!parseInputs(p1Inputs, false) || !parseInputs(p2Inputs, true)) return false;
    return finishMacro(macro);
}

bool parseReplayEngine4(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 23 || !startsWith(bytes, "RE4")) return false;
    float fps = 0;
    uint64_t physicsCount = 0;
    if (!readF32(bytes, 3, fps) || !readU64(bytes, 7, physicsCount)) return false;
    if (!fpsSane(fps) || physicsCount > kMaxEvents) return false;

    uint64_t inputCountOffset = 15u + physicsCount * 25u;
    uint64_t inputCount = 0;
    if (inputCountOffset + 8u > bytes.size() ||
        !readU64(bytes, static_cast<size_t>(inputCountOffset), inputCount) ||
        inputCount == 0 || inputCount > kMaxEvents) return false;
    if (inputCountOffset + 8u + inputCount * 14u != bytes.size()) return false;

    macro.format = "ReplayEngine 4";
    macro.fps = fps;
    size_t offset = static_cast<size_t>(inputCountOffset + 8u);
    for (uint64_t i = 0; i < inputCount; ++i, offset += 14) {
        uint64_t frame = 0;
        int32_t button = 0;
        if (!readU64(bytes, offset, frame) || !readI32(bytes, offset + 9, button) ||
            frame > static_cast<uint64_t>(std::numeric_limits<int>::max())) return false;
        if (button < 1 || button > 3) button = 1;
        addEvent(macro, static_cast<int>(frame), bytes[offset + 8] != 0, bytes[offset + 13] != 0, button);
    }
    return finishMacro(macro);
}

// Echo binary (.echo): "META" header, f32 fps at offset 24, records from 48.
bool parseEchoBinary(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 48 || !startsWith(bytes, "META")) return false;
    uint32_t second = 0;
    if (!readU32(bytes, 4, second)) return false;
    size_t recordSize = (second == 0x00474244u) ? 34 : 6; // "DBG\0" => full records
    if ((bytes.size() - 48) % recordSize != 0) return false;
    float fps = 0;
    if (!readF32(bytes, 24, fps)) return false;

    macro.format = "Echo (binary)";
    macro.fps = fps;
    for (size_t off = 48; off + 6 <= bytes.size(); off += recordSize) {
        uint32_t frame = 0;
        if (!readU32(bytes, off, frame)) return false;
        bool down = bytes[off + 4] == 1;
        bool player2 = bytes[off + 5] == 1;
        addEvent(macro, static_cast<int>(frame), down, player2);
    }
    return finishMacro(macro);
}

// Mega Hack Replay binary (.mhr): "HACKPRO\x07" header, sized meta + events.
bool parseMhrBinary(const std::vector<uint8_t>& bytes, Macro& macro) {
    static const uint8_t kHeader[8] = {0x48, 0x41, 0x43, 0x4b, 0x50, 0x52, 0x4f, 0x07};
    if (bytes.size() < 28 || std::memcmp(bytes.data(), kHeader, 8) != 0) return false;
    int32_t metaSize = 0;
    int32_t fpsInt = 0;
    if (!readI32(bytes, 8, metaSize) || !readI32(bytes, 12, fpsInt)) return false;
    if (metaSize < 4) return false;
    // The reader consumes the 4-byte meta-size field, skips meta_size - 4
    // metadata bytes, then skips the fixed 8-byte reserved block. With the
    // common meta_size=4 file this places event_size at byte offset 24.
    size_t eventsOffset = 20 + static_cast<size_t>(metaSize);
    uint32_t eventSize = 0;
    uint32_t eventCount = 0;
    if (!readU32(bytes, eventsOffset, eventSize) || !readU32(bytes, eventsOffset + 4, eventCount)) return false;
    if (eventSize < 8 || eventCount == 0 || eventCount > kMaxEvents) return false;
    size_t eventsStart = eventsOffset + 8;
    uint64_t eventsEnd = static_cast<uint64_t>(eventsStart) +
        static_cast<uint64_t>(eventCount) * static_cast<uint64_t>(eventSize);
    if (eventsEnd > bytes.size()) return false;

    macro.format = "Mega Hack Replay (binary)";
    macro.fps = static_cast<double>(fpsInt);
    for (uint32_t i = 0; i < eventCount; ++i) {
        size_t off = eventsStart + static_cast<size_t>(i) * eventSize;
        bool down = bytes[off + 2] == 1;
        bool player2 = bytes[off + 3] == 1;
        int32_t frame = 0;
        if (!readI32(bytes, off + 4, frame)) return false;
        addEvent(macro, frame, down, player2);
    }
    return finishMacro(macro);
}

// ReplayBot (.replay): "RPLY", version 2, frame flag, f32 fps, 5-byte records.
bool parseReplayBot(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 10 || !startsWith(bytes, "RPLY")) return false;
    if (bytes[4] != 2 || bytes[5] != 1) return false;
    if ((bytes.size() - 10) % 5 != 0) return false;
    float fps = 0;
    if (!readF32(bytes, 6, fps)) return false;

    macro.format = "ReplayBot";
    macro.fps = fps;
    for (size_t off = 10; off + 5 <= bytes.size(); off += 5) {
        uint32_t frame = 0;
        if (!readU32(bytes, off, frame)) return false;
        uint8_t state = bytes[off + 4];
        addEvent(macro, static_cast<int>(frame), (state & 1) == 1, (state & 2) == 2);
    }
    return finishMacro(macro);
}

// Fembot (.freplay): "FBRP", f32 fps, 65-byte records (state, frame, 60 pad).
bool parseFembot(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 8 || !startsWith(bytes, "FBRP")) return false;
    if ((bytes.size() - 8) % 65 != 0) return false;
    float fps = 0;
    if (!readF32(bytes, 4, fps)) return false;

    macro.format = "Fembot";
    macro.fps = fps;
    for (size_t off = 8; off + 5 <= bytes.size(); off += 65) {
        uint8_t state = bytes[off];
        uint32_t frame = 0;
        if (!readU32(bytes, off + 1, frame)) return false;
        addEvent(macro, static_cast<int>(frame), (state & 1) == 1, (state & 2) == 2);
    }
    return finishMacro(macro);
}

// yBot 2 (.ybot): a 16-byte header, typed metadata, length-prefixed blobs,
// then varint actions. Action delta values count frames at the currently
// active FPS; FPS-change actions update the rate for following deltas.
bool parseYbot2(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 16 || !startsWith(bytes, "ybot")) return false;
    uint32_t version = 0, metadataSize = 0, blobCount = 0;
    if (!readU32(bytes, 4, version) || !readU32(bytes, 8, metadataSize) ||
        !readU32(bytes, 12, blobCount)) return false;
    (void)version;
    if (metadataSize < 28 || metadataSize > bytes.size() - 16 || blobCount > kMaxEvents) return false;

    float initialFps = 0;
    if (!readF32(bytes, 16 + 24, initialFps) || !fpsSane(initialFps)) return false;
    size_t offset = 16 + metadataSize;
    for (uint32_t i = 0; i < blobCount; ++i) {
        uint32_t blobSize = 0;
        if (!readU32(bytes, offset, blobSize)) return false;
        offset += 4;
        if (blobSize > bytes.size() - offset) return false;
        offset += blobSize;
    }
    if (offset >= bytes.size()) return false;

    macro.format = "yBot 2";
    macro.fps = initialFps;
    double elapsed = 0.0;
    double currentFps = initialFps;
    uint64_t currentFrame = 0;
    size_t eventCount = 0;
    while (offset < bytes.size()) {
        uint64_t encoded = 0;
        if (!readVarint(bytes, offset, encoded)) return false;
        uint64_t delta = encoded >> 4;
        uint8_t flags = static_cast<uint8_t>(encoded & 0x0f);
        if (delta > static_cast<uint64_t>(std::numeric_limits<int>::max()) - currentFrame) return false;
        currentFrame += delta;
        elapsed += static_cast<double>(delta) / currentFps;

        if (flags == 0x0f) {
            float newFps = 0;
            if (!readF32(bytes, offset, newFps) || !fpsSane(newFps)) return false;
            offset += 4;
            currentFps = newFps;
            continue;
        }

        int button = static_cast<int>(flags >> 2);
        if (button < 1 || button > 3) return false;
        bool player1 = (flags & 0x1) != 0;
        bool down = (flags & 0x2) != 0;
        addEvent(macro, static_cast<int>(currentFrame), down, !player1, button, elapsed);
        if (++eventCount > kMaxEvents) return false;
    }
    return finishMacro(macro);
}

// yBot 1 (.ybf): "ybot", f32 fps, i32 click count, then (u32 frame, u32 state).
// In state, bit 1 is hold and bit 0 is player 2.
bool parseYbot1(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 12 || !startsWith(bytes, "ybot")) return false;
    float fps = 0;
    int32_t count = 0;
    if (!readF32(bytes, 4, fps) || !readI32(bytes, 8, count)) return false;
    if (count <= 0 || static_cast<size_t>(count) > kMaxEvents) return false;
    if (12u + static_cast<uint64_t>(count) * 8u != bytes.size()) return false;

    macro.format = "yBot 1";
    macro.fps = fps;
    for (int32_t i = 0; i < count; ++i) {
        size_t offset = 12 + static_cast<size_t>(i) * 8;
        uint32_t frame = 0;
        uint32_t state = 0;
        if (!readU32(bytes, offset, frame) || !readU32(bytes, offset + 4, state)) return false;
        addEvent(macro, static_cast<int>(frame), (state & 0x2) != 0, (state & 0x1) != 0);
    }
    return finishMacro(macro);
}

// zBot (.zbf): f32 delta, f32 speedhack, 6-byte records (i32 frame, '1'/'0', '1'/'0').
// Note: the reference converter's zBot writer inverts the player-2 byte vs its
// reader; the reader (used here) is what matches real zBot files.
bool parseZbot(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 8 || (bytes.size() - 8) % 6 != 0) return false;
    float delta = 0;
    float speedhack = 0;
    if (!readF32(bytes, 0, delta) || !readF32(bytes, 4, speedhack)) return false;
    double fps = 1.0 / (static_cast<double>(delta) * static_cast<double>(speedhack));
    if (!fpsSane(fps)) return false;

    macro.format = "zBot";
    macro.fps = std::round(fps);
    for (size_t off = 8; off + 6 <= bytes.size(); off += 6) {
        int32_t frame = 0;
        if (!readI32(bytes, off, frame)) return false;
        bool down = bytes[off + 4] == 0x31;
        bool player2 = bytes[off + 5] == 0x31;
        addEvent(macro, frame, down, player2);
    }
    return finishMacro(macro);
}

// KD-Bot (.kd): f32 fps, 6-byte records (u32 frame, u8 hold, u8 p2).
bool parseKdBot(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 4 || (bytes.size() - 4) % 6 != 0) return false;
    float fps = 0;
    if (!readF32(bytes, 0, fps)) return false;

    macro.format = "KD-Bot";
    macro.fps = fps;
    for (size_t off = 4; off + 6 <= bytes.size(); off += 6) {
        uint32_t frame = 0;
        if (!readU32(bytes, off, frame)) return false;
        addEvent(macro, static_cast<int>(frame), bytes[off + 4] == 1, bytes[off + 5] == 1);
    }
    return finishMacro(macro);
}

// Rush (.rsh / .rush): i16 fps, 5-byte records (u32 frame, u8 state).
bool parseRush(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 2 || (bytes.size() - 2) % 5 != 0) return false;
    int16_t fps = 0;
    if (!readI16(bytes, 0, fps)) return false;

    macro.format = "Rush";
    macro.fps = fps;
    for (size_t off = 2; off + 5 <= bytes.size(); off += 5) {
        uint32_t frame = 0;
        if (!readU32(bytes, off, frame)) return false;
        uint8_t state = bytes[off + 4];
        addEvent(macro, static_cast<int>(frame), (state & 1) == 1, (state & 2) == 2);
    }
    return finishMacro(macro);
}

// OmegaBot 1 URL (.replay): f32 fps, u8 type (1 = frames, 2 = both), records.
bool parseUrlReplay(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 5) return false;
    float fps = 0;
    if (!readF32(bytes, 0, fps)) return false;
    uint8_t type = bytes[4];
    if (type != 1 && type != 2) return false; // type 0 stores X positions, not frames
    size_t recordSize = (type == 2) ? 9 : 5;
    if ((bytes.size() - 5) % recordSize != 0) return false;

    macro.format = "OmegaBot (URL)";
    macro.fps = fps;
    for (size_t off = 5; off + recordSize <= bytes.size(); off += recordSize) {
        uint8_t state = bytes[off];
        size_t frameOff = (type == 2) ? off + 5 : off + 1;
        uint32_t frame = 0;
        if (!readU32(bytes, frameOff, frame)) return false;
        addEvent(macro, static_cast<int>(frame), (state & 1) == 1, (state >> 1) == 1);
    }
    return finishMacro(macro);
}

// Silicate v1 (.slc): f64 fps, u32 count, u32 state per input.
bool parseSilicateV1(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 12 || (bytes.size() - 12) % 4 != 0) return false;
    double fps = 0;
    uint32_t count = 0;
    if (!readF64(bytes, 0, fps) || !readU32(bytes, 8, count)) return false;
    if (count == 0 || 12 + static_cast<size_t>(count) * 4 != bytes.size()) return false;

    macro.format = "Silicate v1";
    macro.fps = fps;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t state = 0;
        if (!readU32(bytes, 12 + static_cast<size_t>(i) * 4, state)) return false;
        uint32_t frame = state >> 4;
        bool player2 = (state & 0b1000) != 0;
        uint32_t kind = (state & 0b0110) >> 1;
        if (kind != 1) continue; // only player-input records carry clicks
        bool down = (state & 0b0001) != 0;
        addEvent(macro, static_cast<int>(frame), down, player2);
    }
    return finishMacro(macro);
}

// Silicate v2 (.slc, "SILL"): metadata and blob descriptors precede
// variable-width delta-coded inputs. A special input type can change TPS.
bool parseSilicateV2(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 35 || !startsWith(bytes, "SILL")) return false;
    double initialFps = 0;
    uint64_t metaSize = 0;
    if (!readF64(bytes, 4, initialFps) || !readU64(bytes, 12, metaSize) || !fpsSane(initialFps)) return false;
    if (metaSize > bytes.size() - 20) return false;
    size_t offset = 20 + static_cast<size_t>(metaSize);

    uint64_t inputCount = 0, blobCount = 0;
    if (!readU64(bytes, offset, inputCount)) return false;
    offset += 8;
    if (!readU64(bytes, offset, blobCount)) return false;
    offset += 8;
    if (inputCount == 0 || inputCount > kMaxEvents || blobCount == 0 ||
        blobCount > inputCount || blobCount > kMaxEvents) return false;

    struct BlobInfo { uint64_t byteSize; uint64_t start; uint64_t length; };
    std::vector<BlobInfo> blobs;
    blobs.reserve(static_cast<size_t>(blobCount));
    uint64_t describedInputs = 0;
    for (uint64_t i = 0; i < blobCount; ++i) {
        BlobInfo blob{};
        if (!readU64(bytes, offset, blob.byteSize) || !readU64(bytes, offset + 8, blob.start) ||
            !readU64(bytes, offset + 16, blob.length)) return false;
        offset += 24;
        if ((blob.byteSize != 1 && blob.byteSize != 2 && blob.byteSize != 4 && blob.byteSize != 8) ||
            blob.length == 0 || blob.start != describedInputs ||
            blob.length > inputCount - describedInputs || blob.length > kMaxEvents) return false;
        describedInputs += blob.length;
        blobs.push_back(blob);
    }
    if (describedInputs != inputCount) return false;

    macro.format = "Silicate v2";
    macro.fps = initialFps;
    double currentFps = initialFps;
    double elapsed = 0.0;
    uint64_t currentFrame = 0;
    uint64_t readInputs = 0;
    for (const BlobInfo& blob : blobs) {
        for (uint64_t i = 0; i < blob.length; ++i) {
            if (blob.byteSize > bytes.size() - offset) return false;
            uint64_t state = 0;
            for (uint64_t j = 0; j < blob.byteSize; ++j) {
                state |= static_cast<uint64_t>(bytes[offset + static_cast<size_t>(j)]) << (8 * j);
            }
            offset += static_cast<size_t>(blob.byteSize);

            uint64_t delta = state >> 5;
            if (delta > static_cast<uint64_t>(std::numeric_limits<int>::max()) - currentFrame) return false;
            currentFrame += delta;
            elapsed += static_cast<double>(delta) / currentFps;
            uint64_t button = (state & 0x1c) >> 2;
            bool down = (state & 1) != 0;
            bool player2 = (state & 2) != 0;
            if (button >= 1 && button <= 3) {
                addEvent(macro, static_cast<int>(currentFrame), down, player2, static_cast<int>(button), elapsed);
            } else if (button == 7) {
                double newFps = 0;
                if (!readF64(bytes, offset, newFps) || !fpsSane(newFps)) return false;
                offset += 8;
                currentFps = newFps;
            }
            ++readInputs;
        }
    }
    if (readInputs != inputCount || offset + 3 != bytes.size() ||
        std::memcmp(bytes.data() + offset, "EOM", 3) != 0) return false;
    return finishMacro(macro);
}

// SLC3 action atom helpers. The section stream is the format's compact,
// delta-coded representation; only player input actions are kept here.
bool parseSilicateV3Action(const std::vector<uint8_t>& bytes, size_t begin, size_t end,
                           double initialFps, Macro& macro) {
    uint64_t actionCount = 0;
    if (end > bytes.size() || begin > end || end - begin < 8 || !readU64(bytes, begin, actionCount) ||
        actionCount == 0 || actionCount > kMaxEvents) return false;

    size_t offset = begin + 8;
    uint64_t parsedActions = 0;
    uint64_t currentFrame = 0;
    double currentFps = initialFps;
    double elapsed = 0.0;

    auto addPlayerState = [&](uint64_t state) -> bool {
        uint64_t delta = state >> 4;
        if (delta > static_cast<uint64_t>(std::numeric_limits<int>::max()) - currentFrame) return false;
        currentFrame += delta;
        elapsed += static_cast<double>(delta) / currentFps;
        uint64_t button = (state >> 2) & 0x3;
        bool down = (state & 1) != 0;
        bool player2 = (state & 2) != 0;
        if (button == 0) {
            if (parsedActions + 2 > actionCount) return false;
            addEvent(macro, static_cast<int>(currentFrame), true, player2, 1, elapsed);
            addEvent(macro, static_cast<int>(currentFrame), false, player2, 1, elapsed);
            parsedActions += 2;
        } else {
            if (button > 3 || parsedActions + 1 > actionCount) return false;
            addEvent(macro, static_cast<int>(currentFrame), down, player2, static_cast<int>(button), elapsed);
            ++parsedActions;
        }
        return macro.events.size() <= kMaxEvents;
    };

    auto readState = [&](size_t width, uint64_t& state) -> bool {
        if (width == 0 || width > 8 || offset > end || width > end - offset) return false;
        state = 0;
        for (size_t i = 0; i < width; ++i) {
            state |= static_cast<uint64_t>(bytes[offset + i]) << (8 * i);
        }
        offset += width;
        return true;
    };

    while (parsedActions < actionCount) {
        uint16_t header = 0;
        if (!readU16(bytes, offset, header)) return false;
        offset += 2;
        uint16_t sectionId = header >> 14;

        if (sectionId == 0 || sectionId == 1) {
            size_t deltaWidth = static_cast<size_t>(1u << ((header >> 12) & 0x3));
            uint32_t countExp = (header >> 8) & 0xf;
            uint64_t count = 1ull << countExp;
            uint64_t repeatCount = sectionId == 1 ? (1ull << ((header >> 3) & 0x1f)) : 1;
            if (count > kMaxEvents || repeatCount > kMaxEvents || count * repeatCount > kMaxEvents) return false;

            if (sectionId == 0) {
                if (parsedActions + count > actionCount) return false;
                for (uint64_t i = 0; i < count; ++i) {
                    uint64_t state = 0;
                    if (!readState(deltaWidth, state) || !addPlayerState(state)) return false;
                }
            } else {
                struct RepeatState { uint64_t delta; uint64_t state; };
                std::vector<RepeatState> states;
                states.reserve(static_cast<size_t>(count));
                uint64_t patternFrame = 0;
                for (uint64_t i = 0; i < count; ++i) {
                    uint64_t state = 0;
                    if (!readState(deltaWidth, state)) return false;
                    uint64_t delta = state >> 4;
                    if (delta > static_cast<uint64_t>(std::numeric_limits<int>::max()) - patternFrame) return false;
                    patternFrame += delta;
                    states.push_back({delta, state});
                }
                for (uint64_t repeat = 0; repeat < repeatCount; ++repeat) {
                    for (const auto& state : states) {
                        uint64_t rebuilt = (state.state & 0xfull) | (state.delta << 4);
                        if (!addPlayerState(rebuilt)) return false;
                    }
                }
            }
        } else if (sectionId == 2) {
            size_t deltaWidth = static_cast<size_t>(1u << ((header >> 8) & 0x3));
            uint16_t specialType = (header >> 10) & 0xf;
            uint64_t delta = 0;
            if (!readState(deltaWidth, delta) || parsedActions + 1 > actionCount ||
                delta > static_cast<uint64_t>(std::numeric_limits<int>::max()) - currentFrame) return false;
            currentFrame += delta;
            elapsed += static_cast<double>(delta) / currentFps;
            ++parsedActions;
            if (specialType == 3) {
                double newFps = 0;
                if (!readF64(bytes, offset, newFps) || !fpsSane(newFps)) return false;
                offset += 8;
                currentFps = newFps;
            } else if (specialType <= 2) {
                if (offset + 8 > end) return false;
                offset += 8; // seed for restart/death special action
            } else if (specialType != 4) {
                return false;
            }
        } else {
            return false;
        }
    }
    return parsedActions == actionCount && offset == end;
}

bool parseSilicateV3(const std::vector<uint8_t>& bytes, Macro& macro) {
    if (bytes.size() < 75 || !startsWith(bytes, "SLC3RPLY")) return false;
    uint16_t metadataSize = 0;
    if (!readU16(bytes, 8, metadataSize) || metadataSize != 64) return false;
    double fps = 0;
    if (!readF64(bytes, 10, fps) || !fpsSane(fps) || bytes.back() != 0xcc) return false;

    macro.format = "Silicate v3";
    macro.fps = fps;
    size_t offset = 74;
    size_t end = bytes.size() - 1;
    bool foundActions = false;
    while (offset < end) {
        uint32_t atomId = 0;
        uint64_t sizeAndFlags = 0;
        if (!readU32(bytes, offset, atomId) || !readU64(bytes, offset + 4, sizeAndFlags)) return false;
        offset += 12;
        uint64_t bodySize = sizeAndFlags & 0x00ffffffffffffffull;
        if (bodySize > end - offset) return false;
        size_t bodyEnd = offset + static_cast<size_t>(bodySize);
        if (atomId == 1) {
            if (foundActions || !parseSilicateV3Action(bytes, offset, bodyEnd, fps, macro)) return false;
            foundActions = true;
        }
        offset = bodyEnd;
    }
    return foundActions && finishMacro(macro);
}

// ---------- text formats ----------

// xdBot (.xd): first line fps, then "frame|hold|btn|p2" per line.
bool parseXdBot(const std::string& text, Macro& macro) {
    auto lines = splitLines(text);
    if (lines.size() < 2) return false;
    double fps = 0;
    if (!parseDouble(lines[0], fps)) return false;

    macro.format = "xdBot";
    macro.fps = fps;
    for (size_t i = 1; i < lines.size(); ++i) {
        std::string line = trim(lines[i]);
        if (line.empty()) continue;
        auto parts = splitChar(line, '|');
        if (parts.size() < 4) return false;
        long frame = 0;
        if (!parseLong(parts[0], frame)) return false;
        bool down = trim(parts[1]) == "1";
        if (trim(parts[2]) != "1") continue; // non-jump buttons are skipped by the reference parser
        bool player2 = trim(parts[3]) != "1";
        addEvent(macro, static_cast<int>(frame), down, player2);
    }
    return finishMacro(macro);
}

// xBot (.xbot): "fps: N", "frames", then "state frame" per line.
bool parseXBot(const std::string& text, Macro& macro) {
    auto lines = splitLines(text);
    if (lines.size() < 3) return false;
    std::string first = trim(lines[0]);
    if (toLower(first).rfind("fps:", 0) != 0) return false;
    double fps = 0;
    if (!parseDouble(first.substr(4), fps)) return false;

    macro.format = "xBot";
    macro.fps = fps;
    for (size_t i = 2; i < lines.size(); ++i) {
        std::string line = trim(lines[i]);
        if (line.empty()) continue;
        auto parts = splitWhitespace(line);
        if (parts.size() < 2) return false;
        long state = 0;
        long frame = 0;
        if (!parseLong(parts[0], state) || !parseLong(parts[1], frame)) return false;
        bool down = (state % 2) == 1;
        bool player2 = state > 1;
        addEvent(macro, static_cast<int>(frame), down, player2);
    }
    return finishMacro(macro);
}

// Plain text (.txt): first line fps, then "frame hold p2" per line.
bool parsePlainText(const std::string& text, Macro& macro) {
    auto lines = splitLines(text);
    if (lines.size() < 2) return false;
    double fps = 0;
    if (!parseDouble(lines[0], fps)) return false;

    macro.format = "Plain text";
    macro.fps = fps;
    for (size_t i = 1; i < lines.size(); ++i) {
        std::string line = trim(lines[i]);
        if (line.empty()) continue;
        if (line.find('|') != std::string::npos) return false; // that's xdBot, handled elsewhere
        auto parts = splitWhitespace(line);
        if (parts.size() < 3) return false;
        long frame = 0;
        if (!parseLong(parts[0], frame)) return false;
        bool down = parts[1] == "1";
        bool player2 = parts[2] == "1";
        addEvent(macro, static_cast<int>(frame), down, player2);
    }
    return finishMacro(macro);
}

bool looksLikeText(const std::vector<uint8_t>& bytes) {
    size_t check = std::min<size_t>(bytes.size(), 4096);
    for (size_t i = 0; i < check; ++i) {
        if (bytes[i] == 0) return false;
    }
    return true;
}

} // namespace

bool parseMacro(
    const std::vector<uint8_t>& bytes,
    const std::string& extensionHint,
    Macro& out,
    std::string& error
) {
    if (bytes.empty()) {
        error = "File is empty.";
        return false;
    }
    if (bytes.size() > kMaxFileSize) {
        error = "File is too large.";
        return false;
    }

    std::string hint = toLower(extensionHint);
    if (!hint.empty() && hint[0] == '.') hint = hint.substr(1);

    // 1. JSON family (detected by content).
    size_t first = 0;
    while (first < bytes.size() && (bytes[first] == ' ' || bytes[first] == '\t' ||
                                    bytes[first] == '\r' || bytes[first] == '\n' ||
                                    bytes[first] == 0xef)) {
        ++first;
    }
    if (first < bytes.size() && bytes[first] == '{') {
        if (parseJsonMacro(bytes, out)) return true;
        error = "JSON macro could not be parsed (unsupported JSON layout).";
        return false;
    }

    // 2. Binary formats with magic bytes.
    if (startsWith(bytes, "GDR")) {
        if (parseGdr2Binary(bytes, out)) return true;
    } else if (startsWith(bytes, "RE2")) {
        if (parseReplayEngine2(bytes, out)) return true;
    } else if (startsWith(bytes, "RE4")) {
        if (parseReplayEngine4(bytes, out)) return true;
    } else if (startsWith(bytes, "SILL")) {
        if (parseSilicateV2(bytes, out)) return true;
    } else if (startsWith(bytes, "SLC3RPLY")) {
        if (parseSilicateV3(bytes, out)) return true;
    } else if (startsWith(bytes, "META")) {
        if (parseEchoBinary(bytes, out)) return true;
    } else if (bytes.size() >= 8 &&
               std::memcmp(bytes.data(), "\x48\x41\x43\x4b\x50\x52\x4f\x07", 8) == 0) {
        if (parseMhrBinary(bytes, out)) return true;
    } else if (startsWith(bytes, "RPLY")) {
        if (parseReplayBot(bytes, out)) return true;
    } else if (startsWith(bytes, "FBRP")) {
        if (parseFembot(bytes, out)) return true;
    } else if (startsWith(bytes, "ybot")) {
        if (hint == "ybf") {
            if (parseYbot1(bytes, out)) return true;
        } else {
            if (parseYbot2(bytes, out)) return true;
            if (parseYbot1(bytes, out)) return true;
        }
    }

    // 3. MessagePack (GDR .gdr / .gdr2).
    if (!bytes.empty() && ((bytes[0] >= 0x80 && bytes[0] <= 0x8f) ||
                           bytes[0] == 0xde || bytes[0] == 0xdf)) {
        if (parseGdrMsgpack(bytes, out)) return true;
    }

    // 4. Text formats.
    if (looksLikeText(bytes)) {
        std::string text(bytes.begin(), bytes.end());
        Macro candidate;
        if (parseXdBot(text, candidate)) { out = candidate; return true; }
        candidate = Macro{};
        if (parseXBot(text, candidate)) { out = candidate; return true; }
        candidate = Macro{};
        if (parsePlainText(text, candidate)) { out = candidate; return true; }
        error = "Text macro could not be parsed (expected xdBot, xBot or plain-text layout).";
        return false;
    }

    // 5. Binary formats without magic bytes. The extension is used as a hint
    //    because several of these share the same record sizes; every parser
    //    still validates the file strictly before accepting it.
    Macro candidate;
    auto tryParser = [&](bool (*parser)(const std::vector<uint8_t>&, Macro&)) {
        candidate = Macro{};
        if (parser(bytes, candidate)) {
            out = candidate;
            return true;
        }
        return false;
    };

    if (hint == "macro") {
        if (tryParser(parseGdmo)) return true;
    } else if (hint == "re") {
        if (tryParser(parseReplayEngine1)) return true;
    } else if (hint == "re3") {
        if (tryParser(parseReplayEngine3)) return true;
    } else if (hint == "zbf") {
        if (tryParser(parseZbot)) return true;
    } else if (hint == "kd") {
        if (tryParser(parseKdBot)) return true;
    } else if (hint == "rsh" || hint == "rush") {
        if (tryParser(parseRush)) return true;
    } else if (hint == "slc") {
        if (tryParser(parseSilicateV1)) return true;
    } else if (hint == "replay") {
        if (tryParser(parseUrlReplay)) return true;
    }

    if (tryParser(parseZbot)) return true;
    if (tryParser(parseKdBot)) return true;
    if (tryParser(parseRush)) return true;
    if (tryParser(parseUrlReplay)) return true;
    if (tryParser(parseSilicateV1)) return true;

    error = "Unsupported macro format. Supported: GDR JSON/MessagePack (.gdr/.json), "
            "GDReplayFormat 2 (.gdr2), Mega Hack Replay (.mhr/.json), TASBot (.json), "
            "Echo (.json/.echo), xdBot (.xd), xBot (.xbot), plain text (.txt), zBot "
            "(.zbf), KD-Bot (.kd), Rush (.rsh), ReplayBot/OmegaBot URL (.replay), "
            "Fembot (.freplay), Silicate v1-v3 (.slc), yBot 1/2 (.ybf/.ybot), "
            "GDMO (.macro), and ReplayEngine 1-4 (.re/.re2/.re3/.re4).";
    return false;
}

} // namespace macroassist
