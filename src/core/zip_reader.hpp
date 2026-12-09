// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace yomi::zip {

// Pure C++23 RFC 1951 Inflate (Deflate decompressor) + ZIP archive reader.
// Zero external dependencies (works identically on Linux GCC, MinGW-w64, and MSVC).
namespace detail {

class BitReader {
public:
    explicit BitReader(std::span<const uint8_t> data) : data_(data) {}

    uint32_t read_bits(int count) {
        while (bit_count_ < count) {
            if (pos_ >= data_.size()) {
                throw std::runtime_error("Unexpected EOF in deflate stream");
            }
            bit_buf_ |= static_cast<uint64_t>(data_[pos_++]) << bit_count_;
            bit_count_ += 8;
        }
        uint32_t val = static_cast<uint32_t>(bit_buf_ & ((1ULL << count) - 1));
        bit_buf_ >>= count;
        bit_count_ -= count;
        return val;
    }

    void align_byte() {
        int drop = bit_count_ & 7;
        bit_buf_ >>= drop;
        bit_count_ -= drop;
    }

    uint16_t read_u16_aligned() {
        align_byte();
        uint16_t lo = static_cast<uint16_t>(read_bits(8));
        uint16_t hi = static_cast<uint16_t>(read_bits(8));
        return static_cast<uint16_t>(lo | (hi << 8));
    }

private:
    std::span<const uint8_t> data_;
    size_t pos_ = 0;
    uint64_t bit_buf_ = 0;
    int bit_count_ = 0;
};

struct Huffman {
    static constexpr int MAX_BITS = 15;
    std::array<int, MAX_BITS + 1> count{};
    std::vector<int> symbols;

    void build(std::span<const int> lengths) {
        count.fill(0);
        for (int len : lengths) {
            if (len < 0 || len > MAX_BITS) throw std::runtime_error("Invalid Huffman bit length");
            if (len > 0) count[len]++;
        }
        std::array<int, MAX_BITS + 1> offsets{};
        int total = 0;
        for (int bits = 1; bits <= MAX_BITS; ++bits) {
            offsets[bits] = total;
            total += count[bits];
        }
        symbols.assign(static_cast<size_t>(total), 0);
        for (size_t sym = 0; sym < lengths.size(); ++sym) {
            int len = lengths[sym];
            if (len > 0) {
                symbols[static_cast<size_t>(offsets[len]++)] = static_cast<int>(sym);
            }
        }
    }

    int decode(BitReader& br) const {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= MAX_BITS; ++len) {
            code |= static_cast<int>(br.read_bits(1));
            int c = count[len];
            if (code - c < first) {
                return symbols[static_cast<size_t>(index + (code - first))];
            }
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        throw std::runtime_error("Invalid Huffman code in deflate stream");
    }
};

inline std::vector<uint8_t> inflate_raw(std::span<const uint8_t> src, size_t expected_size = 0) {
    static constexpr int len_base[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static constexpr int len_extra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static constexpr int dist_base[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static constexpr int dist_extra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    static constexpr int cl_order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };

    BitReader br(src);
    std::vector<uint8_t> out;
    if (expected_size > 0 && expected_size < 256ULL * 1024 * 1024) {
        out.reserve(expected_size);
    }

    uint32_t bfinal = 0;
    do {
        bfinal = br.read_bits(1);
        uint32_t btype = br.read_bits(2);
        if (btype == 0) {
            uint16_t len = br.read_u16_aligned();
            uint16_t nlen = br.read_u16_aligned();
            if (static_cast<uint16_t>(~len) != nlen) {
                throw std::runtime_error("Corrupt stored block in deflate stream");
            }
            for (uint16_t i = 0; i < len; ++i) {
                out.push_back(static_cast<uint8_t>(br.read_bits(8)));
            }
        } else if (btype == 1 || btype == 2) {
            Huffman litlen_huff, dist_huff;
            if (btype == 1) {
                std::vector<int> ll(288), dd(32, 5);
                for (int i = 0; i <= 143; ++i) ll[static_cast<size_t>(i)] = 8;
                for (int i = 144; i <= 255; ++i) ll[static_cast<size_t>(i)] = 9;
                for (int i = 256; i <= 279; ++i) ll[static_cast<size_t>(i)] = 7;
                for (int i = 280; i <= 287; ++i) ll[static_cast<size_t>(i)] = 8;
                litlen_huff.build(ll);
                dist_huff.build(dd);
            } else {
                int hlit = static_cast<int>(br.read_bits(5)) + 257;
                int hdist = static_cast<int>(br.read_bits(5)) + 1;
                int hclen = static_cast<int>(br.read_bits(4)) + 4;
                std::array<int, 19> cl_lengths{};
                for (int i = 0; i < hclen; ++i) {
                    cl_lengths[static_cast<size_t>(cl_order[i])] = static_cast<int>(br.read_bits(3));
                }
                Huffman cl_huff;
                cl_huff.build(cl_lengths);
                std::vector<int> all_lens;
                all_lens.reserve(static_cast<size_t>(hlit + hdist));
                while (static_cast<int>(all_lens.size()) < hlit + hdist) {
                    int sym = cl_huff.decode(br);
                    if (sym < 16) {
                        all_lens.push_back(sym);
                    } else if (sym == 16) {
                        if (all_lens.empty()) throw std::runtime_error("Invalid repeat in deflate");
                        int rep = static_cast<int>(br.read_bits(2)) + 3;
                        int prev = all_lens.back();
                        for (int r = 0; r < rep; ++r) all_lens.push_back(prev);
                    } else if (sym == 17) {
                        int rep = static_cast<int>(br.read_bits(3)) + 3;
                        for (int r = 0; r < rep; ++r) all_lens.push_back(0);
                    } else if (sym == 18) {
                        int rep = static_cast<int>(br.read_bits(7)) + 11;
                        for (int r = 0; r < rep; ++r) all_lens.push_back(0);
                    } else {
                        throw std::runtime_error("Invalid code-length symbol");
                    }
                }
                litlen_huff.build(std::span<const int>(all_lens.data(), static_cast<size_t>(hlit)));
                dist_huff.build(std::span<const int>(all_lens.data() + hlit, static_cast<size_t>(hdist)));
            }

            while (true) {
                int sym = litlen_huff.decode(br);
                if (sym < 256) {
                    out.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    int li = sym - 257;
                    if (li < 0 || li >= 29) throw std::runtime_error("Invalid length symbol");
                    size_t length = static_cast<size_t>(len_base[li]) + br.read_bits(len_extra[li]);
                    int di = dist_huff.decode(br);
                    if (di < 0 || di >= 30) throw std::runtime_error("Invalid distance symbol");
                    size_t dist = static_cast<size_t>(dist_base[di]) + br.read_bits(dist_extra[di]);
                    if (dist == 0 || dist > out.size()) throw std::runtime_error("Invalid back-reference distance");
                    for (size_t k = 0; k < length; ++k) {
                        out.push_back(out[out.size() - dist]);
                    }
                }
            }
        } else {
            throw std::runtime_error("Invalid deflate block type 3");
        }
    } while (!bfinal);

    return out;
}

inline uint16_t read_le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t read_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

} // namespace detail

struct Archive {
    std::map<std::string, std::vector<uint8_t>> files;
};

[[nodiscard]] inline Archive read_zip(std::span<const uint8_t> data) {
    if (data.size() < 22) throw std::runtime_error("Invalid ZIP archive (too small)");

    // Locate End of Central Directory (EOCD) signature 0x06054b50
    size_t eocd = std::string::npos;
    size_t min_pos = data.size() > 65557 ? data.size() - 65557 : 0;
    for (size_t i = data.size() - 22; ; --i) {
        if (detail::read_le32(data.data() + i) == 0x06054b50u) {
            eocd = i;
            break;
        }
        if (i == min_pos) break;
    }
    if (eocd == std::string::npos) {
        throw std::runtime_error("Invalid ZIP archive (EOCD not found)");
    }

    uint16_t entry_count = detail::read_le16(data.data() + eocd + 10);
    uint32_t cd_offset = detail::read_le32(data.data() + eocd + 16);

    Archive archive;
    size_t pos = cd_offset;
    for (uint16_t idx = 0; idx < entry_count; ++idx) {
        if (pos + 46 > data.size() || detail::read_le32(data.data() + pos) != 0x02014b50u) {
            throw std::runtime_error("Invalid ZIP central directory entry");
        }
        uint16_t method = detail::read_le16(data.data() + pos + 10);
        uint32_t comp_size = detail::read_le32(data.data() + pos + 20);
        uint32_t uncomp_size = detail::read_le32(data.data() + pos + 24);
        uint16_t name_len = detail::read_le16(data.data() + pos + 28);
        uint16_t extra_len = detail::read_le16(data.data() + pos + 30);
        uint16_t comment_len = detail::read_le16(data.data() + pos + 32);
        uint32_t local_offset = detail::read_le32(data.data() + pos + 42);

        if (pos + 46 + name_len > data.size()) throw std::runtime_error("Truncated ZIP entry name");
        std::string name(reinterpret_cast<const char*>(data.data() + pos + 46), name_len);
        pos += 46 + name_len + extra_len + comment_len;

        if (name.empty() || name.back() == '/') continue;
        if (local_offset + 30 > data.size() || detail::read_le32(data.data() + local_offset) != 0x04034b50u) {
            throw std::runtime_error("Invalid ZIP local file header");
        }
        uint16_t lh_name_len = detail::read_le16(data.data() + local_offset + 26);
        uint16_t lh_extra_len = detail::read_le16(data.data() + local_offset + 28);
        size_t payload_offset = static_cast<size_t>(local_offset) + 30 + lh_name_len + lh_extra_len;
        if (payload_offset + comp_size > data.size()) {
            throw std::runtime_error("Truncated ZIP file payload");
        }

        auto comp_span = data.subspan(payload_offset, comp_size);
        if (method == 0) {
            archive.files[name] = std::vector<uint8_t>(comp_span.begin(), comp_span.end());
        } else if (method == 8) {
            archive.files[name] = detail::inflate_raw(comp_span, uncomp_size);
        } else {
            throw std::runtime_error("Unsupported ZIP compression method: " + std::to_string(method));
        }
    }
    return archive;
}


[[nodiscard]] inline std::vector<uint8_t> read_zip_entry(std::span<const uint8_t> data, std::string_view target_name) {
    if (data.size() < 22) throw std::runtime_error("Invalid ZIP archive (too small)");
    size_t eocd = std::string::npos;
    size_t min_pos = data.size() > 65557 ? data.size() - 65557 : 0;
    for (size_t i = data.size() - 22; ; --i) {
        if (detail::read_le32(data.data() + i) == 0x06054b50u) { eocd = i; break; }
        if (i == min_pos) break;
    }
    if (eocd == std::string::npos) throw std::runtime_error("Invalid ZIP archive (EOCD not found)");
    uint16_t entry_count = detail::read_le16(data.data() + eocd + 10);
    uint32_t cd_offset = detail::read_le32(data.data() + eocd + 16);
    size_t pos = cd_offset;
    for (uint16_t idx = 0; idx < entry_count; ++idx) {
        if (pos + 46 > data.size() || detail::read_le32(data.data() + pos) != 0x02014b50u) {
            throw std::runtime_error("Invalid ZIP central directory entry");
        }
        uint16_t method = detail::read_le16(data.data() + pos + 10);
        uint32_t comp_size = detail::read_le32(data.data() + pos + 20);
        uint32_t uncomp_size = detail::read_le32(data.data() + pos + 24);
        uint16_t name_len = detail::read_le16(data.data() + pos + 28);
        uint16_t extra_len = detail::read_le16(data.data() + pos + 30);
        uint16_t comment_len = detail::read_le16(data.data() + pos + 32);
        uint32_t local_offset = detail::read_le32(data.data() + pos + 42);
        if (pos + 46 + name_len > data.size()) throw std::runtime_error("Truncated ZIP entry name");
        std::string_view name(reinterpret_cast<const char*>(data.data() + pos + 46), name_len);
        pos += 46 + name_len + extra_len + comment_len;
        if (name != target_name) continue;
        if (local_offset + 30 > data.size() || detail::read_le32(data.data() + local_offset) != 0x04034b50u) {
            throw std::runtime_error("Invalid ZIP local file header");
        }
        uint16_t lh_name_len = detail::read_le16(data.data() + local_offset + 26);
        uint16_t lh_extra_len = detail::read_le16(data.data() + local_offset + 28);
        size_t payload_offset = static_cast<size_t>(local_offset) + 30 + lh_name_len + lh_extra_len;
        if (payload_offset + comp_size > data.size()) throw std::runtime_error("Truncated ZIP file payload");
        auto comp_span = data.subspan(payload_offset, comp_size);
        if (method == 0) return std::vector<uint8_t>(comp_span.begin(), comp_span.end());
        if (method == 8) return detail::inflate_raw(comp_span, uncomp_size);
        throw std::runtime_error("Unsupported ZIP compression method: " + std::to_string(method));
    }
    throw std::runtime_error("ZIP entry not found: " + std::string(target_name));
}

} // namespace yomi::zip
