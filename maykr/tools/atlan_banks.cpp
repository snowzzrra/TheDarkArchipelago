#include "atlan_banks.h"

#include <algorithm>
#include <bit>
#include <fstream>
#include <set>
#include <utility>

namespace atlan {
namespace {
constexpr size_t header_size = 112;
constexpr size_t row_size = 144;
constexpr uint64_t stream_magic = 0x61c7f32e29c2a550;

uint32_t narrow(size_t n) {
    require(n <= UINT32_MAX, "Atlan bank exceeds its 32-bit size limit");
    return static_cast<uint32_t>(n);
}

// IDCL fingerprints use FarmHash Fingerprint64 on the index, excluding the header and padding.
uint64_t fingerprint(View index) {
    constexpr uint64_t k0 = 0xc3a5c85c97cb3127, k1 = 0xb492b66fbe98f273, k2 = 0x9ae16a3b2f90404f;
    auto mix = [](uint64_t n) { return n ^ (n >> 47); };
    auto block = [](const uint64_t* p, uint64_t u, uint64_t v) {
        u += p[0];
        v = std::rotr(v + u + p[3], 21);
        const auto sum = u + p[1] + p[2];
        return std::pair{sum + p[3], v + std::rotr(sum, 44) + u};
    };

    require(index.size() > 64, "Invalid IDCL index length");
    uint64_t x = 81 * k2 + get<uint64_t>(index, 0);
    uint64_t y = 81 * k1 + 113, z = mix(y * k2 + 113) * k2;
    uint64_t mul = k1, factor = 1;
    std::pair<uint64_t, uint64_t> v{}, w{};
    const auto end = (index.size() - 1) / 64 * 64;
    for (size_t pos = 0; pos <= end; pos += 64) {
        const bool last = pos == end;
        if (last) {
            mul += 2 * (z & 255);
            factor = 9;
            w.first += (index.size() - 1) % 64;
            v.first += w.first;
            w.first += v.first;
        }
        uint64_t p[8];
        std::memcpy(p, index.data() + (last ? index.size() - 64 : pos), sizeof(p));
        x = std::rotr(x + y + v.first + p[1], 37) * mul ^ (w.second * factor);
        y = std::rotr(y + v.second + p[6], 42) * mul + v.first * factor + p[5];
        z = std::rotr(z + w.first, 33) * mul;
        v = block(p, v.second * mul, x + w.first);
        w = block(p + 4, z + w.second, y + p[2]);
        std::swap(x, z);
    }
    auto pair = [&](uint64_t a, uint64_t b) {
        return mix((b ^ mix((a ^ b) * mul)) * mul) * mul;
    };
    return pair(pair(v.first, w.first) + mix(y) * k0 + z, pair(v.second, w.second) + x);
}
}

Bytes read_file(const fs::path& file) {
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    const auto length = input.tellg();
    require(length > 0, "Missing or empty file: " + file.string());
    Bytes bytes(static_cast<size_t>(length), '\0');
    input.seekg(0);
    require(bool(input.read(bytes.data(), length)), "Cannot read " + file.string());
    return bytes;
}

void write_file(const fs::path& file, View bytes) {
    std::ofstream output(file, std::ios::binary);
    output.write(bytes.data(), bytes.size());
    output.close();
    require(bool(output), "Cannot write " + file.string());
}

Entry* Resources::find(View type, View name) {
    for (auto& entry : entries)
        if (entry.type == type && entry.name == name) return &entry;
    return nullptr;
}

Entry& Resources::at(View type, View name) {
    auto* entry = find(type, name);
    require(entry != nullptr, "Missing " + std::string(type) + " entry: " + std::string(name));
    return *entry;
}

Resources read_resources(View bytes) {
    const size_t count = get<uint32_t>(bytes, 32);
    const size_t names = get<uint64_t>(bytes, 64);
    const size_t lookup = get<uint64_t>(bytes, 96);
    const size_t start = get<uint64_t>(bytes, 104);
    require(bytes.starts_with("IDCL") && get<uint32_t>(bytes, 4) == 13 &&
            get<uint64_t>(bytes, 80) == header_size && names == header_size + row_size * count &&
            get<uint64_t>(bytes, 36) == 0 && get<uint32_t>(bytes, 44) == count * 2 &&
            get<uint64_t>(bytes, 48) == 0 && get<uint32_t>(bytes, 60) == 0 &&
            names + get<uint32_t>(bytes, 56) == lookup && get<uint64_t>(bytes, 72) == lookup &&
            get<uint64_t>(bytes, 88) == lookup && lookup + count * 16 + 4 <= start &&
            start <= bytes.size() && slice(bytes, lookup + count * 16, 4) == "IDCL",
            "Expected Atlan's IDCL v13 layout");

    const auto total = get<uint64_t>(bytes, names);
    require(lookup >= names + 8 && total <= (lookup - names - 8) / 8, "Invalid IDCL string table");
    const auto strings = names + 8 + total * 8;
    const auto table = slice(bytes, strings, lookup - strings);
    auto name_at = [&](size_t ref) {
        const auto index = get<uint64_t>(bytes, ref);
        require(index < total, "Invalid IDCL name index");
        const auto offset = get<uint64_t>(bytes, names + 8 + index * 8);
        const auto end = table.find('\0', offset);
        require(end != View::npos, "Invalid IDCL string");
        return table.substr(offset, end - offset);
    };

    Resources bank{Bytes(bytes.substr(0, header_size))};
    std::set<std::pair<View, View>> keys;
    for (size_t i = 0; i < count; ++i) {
        const auto row = slice(bytes, header_size + row_size * i, row_size);
        require(get<uint64_t>(row, 0) == 0 && get<uint64_t>(row, 8) == 1 &&
                get<uint64_t>(row, 16) == UINT64_MAX && get<uint64_t>(row, 24) == 0 &&
                get<uint64_t>(row, 32) == i * 2 && row.find_first_not_of('\0', 132) == View::npos,
                "Unsupported IDCL references in row " + std::to_string(i));
        const auto type = name_at(lookup + 16 * i), name = name_at(lookup + 16 * i + 8);
        const auto offset = get<uint64_t>(row, 56), size = get<uint64_t>(row, 64);
        require(keys.emplace(type, name).second && offset >= start && size == get<uint64_t>(row, 72) &&
                !row[112], "Duplicate, compressed or invalid entry: " + std::string(name));
        bank.entries.push_back({Bytes(type), Bytes(name), Bytes(row), Bytes(slice(bytes, offset, size))});
    }
    return bank;
}

Bytes Resources::encode() const {
    std::map<View, uint64_t> names;
    Bytes table(8, '\0'), strings, refs;
    size_t payload = 0;
    for (const auto& entry : entries) {
        for (View name : {View(entry.type), View(entry.name)}) {
            auto [it, added] = names.emplace(name, names.size());
            if (added) {
                append<uint64_t>(table, strings.size());
                strings.append(name).push_back('\0');
            }
            append(refs, it->second);
        }
        payload += entry.data.size() + 8;
    }
    put<uint64_t>(table, 0, names.size());
    table += strings;
    table.append(-table.size() % 8, '\0');

    const auto count = entries.size();
    const auto names_at = header_size + row_size * count;
    const auto lookup = names_at + table.size();
    const auto start = lookup + refs.size() + 8;
    Bytes out = header;
    out.reserve(start + payload);
    put(out, 32, narrow(count));
    put(out, 44, narrow(count * 2));
    put(out, 56, narrow(table.size()));
    put<uint64_t>(out, 64, names_at);
    for (size_t field : {72, 88, 96}) put<uint64_t>(out, field, lookup);
    put<uint64_t>(out, 104, start);
    for (const auto& entry : entries) out += entry.row;
    out += table;
    out += refs;
    out += "IDCL";
    for (size_t i = 0; i < count; ++i) {
        const auto pos = header_size + row_size * i;
        const auto& data = entries[i].data;
        // Atlan adds eight bytes even when the preceding entry ends on a boundary.
        out.append(8 - out.size() % 8, '\0');
        put<uint64_t>(out, pos + 32, i * 2);
        put<uint64_t>(out, pos + 56, out.size());
        put<uint64_t>(out, pos + 64, data.size());
        put<uint64_t>(out, pos + 72, data.size());
        out += data;
    }
    return out;
}

Streams read_streams(View bytes) {
    const size_t count = get<uint32_t>(bytes, 24);
    const auto start = 40 + 16 * count;
    require(get<uint64_t>(bytes, 0) == stream_magic && get<uint64_t>(bytes, 8) == start &&
            get<uint64_t>(bytes, 16) == 0 && get<uint32_t>(bytes, 28) == 3 &&
            get<uint64_t>(bytes, start - 8) == (8ULL << 32), "Expected Atlan's v3 stream table");
    Streams streams;
    for (size_t i = 0; i < count; ++i) {
        const auto pos = 32 + 16 * i;
        const auto key = get<uint64_t>(bytes, pos);
        const auto offset = 16ULL * get<uint32_t>(bytes, pos + 8);
        const auto size = get<uint32_t>(bytes, pos + 12);
        require((streams.empty() || streams.rbegin()->first < key) && offset >= start && size,
                "Unsorted, duplicate or invalid stream");
        streams.emplace(key, slice(bytes, offset, size));
    }
    return streams;
}

Bytes encode_streams(const Streams& streams) {
    const auto start = 40 + streams.size() * 16;
    Bytes out(start, '\0');
    put(out, 0, stream_magic);
    put<uint64_t>(out, 8, start);
    put(out, 24, narrow(streams.size()));
    put<uint32_t>(out, 28, 3);
    put<uint32_t>(out, start - 4, 8);
    size_t pos = 32;
    for (const auto& [key, data] : streams) {
        out.append(-out.size() % 16, '\0');
        put(out, pos, key);
        put(out, pos + 8, narrow(out.size() / 16));
        put(out, pos + 12, narrow(data.size()));
        out += data;
        pos += 16;
    }
    return out;
}

uint64_t bank_hash(View bank) {
    const auto lookup = get<uint64_t>(bank, 96);
    const auto refs = get<uint32_t>(bank, 44);
    return fingerprint(slice(bank, header_size, lookup + 8ULL * refs + 4 - header_size));
}

size_t mask_slot(View meta, uint64_t hash, size_t index) {
    auto bank = read_resources(meta);
    const auto& entry = bank.at("file", "generated/buildgame/container.mask");
    const View mask = entry.data;
    const auto count = get<uint32_t>(mask, 0);
    size_t pos = 4, match = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto key = get<uint64_t>(mask, pos);
        const auto bits = slice(mask, pos + 12, get<uint32_t>(mask, pos + 8) * 8ULL);
        if (key == hash) {
            require(!match, "Ambiguous common_mod mask");
            require(index / 8 < bits.size() && (bits[index / 8] & (1 << (index % 8))),
                    "No enabled slot for the model in the Atlan mask");
            match = get<uint64_t>(entry.row, 56) + pos;
        }
        pos += 12 + bits.size();
    }
    require(pos == mask.size() && match, "Invalid or missing common_mod mask");
    return match;
}
}
