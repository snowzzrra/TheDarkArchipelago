#pragma once

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace atlan {
namespace fs = std::filesystem;
using Bytes = std::string;
using View = std::string_view;
using Streams = std::map<uint64_t, Bytes>;

inline void require(bool ok, View error) {
    if (!ok) throw std::runtime_error(std::string(error));
}

inline View slice(View bytes, size_t pos, size_t size) {
    require(pos <= bytes.size() && size <= bytes.size() - pos, "Truncated bank or logo data");
    return bytes.substr(pos, size);
}

template<class T>
T get(View bytes, size_t pos) {
    T value;
    std::memcpy(&value, slice(bytes, pos, sizeof(T)).data(), sizeof(T));
    return value;
}

template<class T>
void put(Bytes& bytes, size_t pos, T value) {
    slice(bytes, pos, sizeof(T));
    std::memcpy(bytes.data() + pos, &value, sizeof(T));
}

template<class T>
void append(Bytes& bytes, T value) {
    bytes.append(reinterpret_cast<const char*>(&value), sizeof(T));
}

struct Entry {
    std::string type, name;
    Bytes row, data;

    uint64_t id() const { return get<uint64_t>(row, 96); }
};

struct Resources {
    Bytes header;
    std::vector<Entry> entries;

    Entry* find(View type, View name);
    Entry& at(View type, View name);
    Bytes encode() const;
};

Bytes read_file(const fs::path& file);
void write_file(const fs::path& file, View bytes);
Resources read_resources(View bytes);
Streams read_streams(View bytes);
Bytes encode_streams(const Streams& streams);
uint64_t bank_hash(View bank);
size_t mask_slot(View meta, uint64_t hash, size_t index);
}
