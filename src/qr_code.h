#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace kk {

// Lightweight ISO/IEC 18004 QR Code encoder (Byte mode, ECC Level L, Versions 1-6: up to 134 bytes).
// Zero external dependencies — used to render scannable enrollment QR codes natively in SDL2.
struct QrMatrix {
  int size = 0;                 // 21..41 modules per side (0 if encoding failed)
  std::vector<uint8_t> modules; // size*size, 1 = dark, 0 = light

  bool At(int x, int y) const {
    if (x < 0 || y < 0 || x >= size || y >= size) return false;
    return modules[static_cast<size_t>(y * size + x)] != 0;
  }
};

inline QrMatrix EncodeQrCode(const std::string& text) {
  QrMatrix out;
  if (text.empty()) return out;

  // Version 1-6, Error Correction Level L (single block for V1-V5, 2 blocks for V6)
  struct VerSpec {
    int version;
    int total_codewords;
    int ecc_per_block;
    int num_blocks;
    int align_pos;  // 0 if none (V1), single alignment center coordinate for V2-V6
  };
  static constexpr VerSpec kSpecs[] = {
      {1, 26, 7, 1, 0},    // 19 data bytes -> 17 payload bytes
      {2, 44, 10, 1, 18},  // 34 data bytes -> 32 payload bytes
      {3, 70, 15, 1, 22},  // 55 data bytes -> 53 payload bytes
      {4, 100, 20, 1, 26}, // 80 data bytes -> 78 payload bytes
      {5, 134, 26, 1, 30}, // 108 data bytes -> 106 payload bytes
      {6, 172, 18, 2, 34}, // 136 data bytes -> 134 payload bytes (2 blocks of 68 data + 18 ecc)
  };

  int chosen = -1;
  for (int i = 0; i < 6; ++i) {
    int data_bytes = kSpecs[i].total_codewords - kSpecs[i].ecc_per_block * kSpecs[i].num_blocks;
    int needed_bits = 4 + 8 + static_cast<int>(text.size()) * 8;
    if (needed_bits <= data_bytes * 8) {
      chosen = i;
      break;
    }
  }
  if (chosen < 0) return out;

  const VerSpec& sp = kSpecs[chosen];
  const int sz = sp.version * 4 + 17;
  const int data_codewords = sp.total_codewords - sp.ecc_per_block * sp.num_blocks;

  // 1. Build bit stream: Byte mode (0100), 8-bit length, payload, terminator, pad bytes
  std::vector<uint8_t> bits;
  bits.reserve(static_cast<size_t>(data_codewords * 8));
  auto append_bits = [&](uint32_t val, int n) {
    for (int i = n - 1; i >= 0; --i) bits.push_back(static_cast<uint8_t>((val >> i) & 1u));
  };
  append_bits(0x4u, 4);  // Byte mode
  append_bits(static_cast<uint32_t>(text.size()), 8);
  for (unsigned char c : text) append_bits(c, 8);
  int rem = data_codewords * 8 - static_cast<int>(bits.size());
  append_bits(0u, std::min(4, rem));
  while (bits.size() % 8 != 0) bits.push_back(0u);

  std::vector<uint8_t> data;
  data.reserve(static_cast<size_t>(data_codewords));
  for (size_t i = 0; i < bits.size(); i += 8) {
    uint8_t b = 0;
    for (int j = 0; j < 8; ++j) b = static_cast<uint8_t>((b << 1) | bits[i + j]);
    data.push_back(b);
  }
  static constexpr uint8_t kPad[2] = {0xEC, 0x11};
  int pi = 0;
  while (static_cast<int>(data.size()) < data_codewords) {
    data.push_back(kPad[pi & 1]);
    ++pi;
  }

  // 2. Reed-Solomon ECC over GF(256) with primitive polynomial 0x11D
  auto gf_mul = [](uint8_t x, uint8_t y) -> uint8_t {
    uint8_t z = 0;
    for (int i = 7; i >= 0; --i) {
      z = static_cast<uint8_t>((z << 1) ^ ((z >> 7) * 0x1Du));
      z ^= static_cast<uint8_t>(((y >> i) & 1u) * x);
    }
    return z;
  };
  std::vector<uint8_t> rs_gen(static_cast<size_t>(sp.ecc_per_block), 0);
  rs_gen.back() = 1;
  uint8_t root = 1;
  for (int i = 0; i < sp.ecc_per_block; ++i) {
    for (int j = 0; j < sp.ecc_per_block; ++j) {
      rs_gen[j] = gf_mul(rs_gen[j], root);
      if (j + 1 < sp.ecc_per_block) rs_gen[j] ^= rs_gen[j + 1];
    }
    root = gf_mul(root, 0x02u);
  }

  int block_data_len = data_codewords / sp.num_blocks;
  std::vector<std::vector<uint8_t>> data_blocks(static_cast<size_t>(sp.num_blocks));
  std::vector<std::vector<uint8_t>> ecc_blocks(static_cast<size_t>(sp.num_blocks));
  for (int b = 0; b < sp.num_blocks; ++b) {
    data_blocks[b].assign(data.begin() + b * block_data_len,
                          data.begin() + (b + 1) * block_data_len);
    std::vector<uint8_t> rem_poly(static_cast<size_t>(sp.ecc_per_block), 0);
    for (uint8_t byte : data_blocks[b]) {
      uint8_t factor = byte ^ rem_poly[0];
      rem_poly.erase(rem_poly.begin());
      rem_poly.push_back(0);
      for (int j = 0; j < sp.ecc_per_block; ++j) {
        rem_poly[j] ^= gf_mul(rs_gen[j], factor);
      }
    }
    ecc_blocks[b] = std::move(rem_poly);
  }

  std::vector<uint8_t> codewords;
  codewords.reserve(static_cast<size_t>(sp.total_codewords));
  for (int i = 0; i < block_data_len; ++i) {
    for (int b = 0; b < sp.num_blocks; ++b) codewords.push_back(data_blocks[b][i]);
  }
  for (int i = 0; i < sp.ecc_per_block; ++i) {
    for (int b = 0; b < sp.num_blocks; ++b) codewords.push_back(ecc_blocks[b][i]);
  }

  // 3. Place function patterns
  std::vector<uint8_t> grid(static_cast<size_t>(sz * sz), 0);
  std::vector<uint8_t> is_func(static_cast<size_t>(sz * sz), 0);
  auto set_func = [&](int x, int y, bool dark) {
    if (x < 0 || y < 0 || x >= sz || y >= sz) return;
    grid[static_cast<size_t>(y * sz + x)] = dark ? 1 : 0;
    is_func[static_cast<size_t>(y * sz + x)] = 1;
  };

  auto draw_finder = [&](int cx, int cy) {
    for (int dy = -4; dy <= 4; ++dy) {
      for (int dx = -4; dx <= 4; ++dx) {
        int dist = std::max(std::abs(dx), std::abs(dy));
        int xx = cx + dx;
        int yy = cy + dy;
        if (xx >= 0 && xx < sz && yy >= 0 && yy < sz) {
          set_func(xx, yy, dist != 2 && dist != 4);
        }
      }
    }
  };
  draw_finder(3, 3);
  draw_finder(sz - 4, 3);
  draw_finder(3, sz - 4);

  // Timing patterns
  for (int i = 0; i < sz; ++i) {
    if (!is_func[static_cast<size_t>(6 * sz + i)]) set_func(i, 6, (i % 2) == 0);
    if (!is_func[static_cast<size_t>(i * sz + 6)]) set_func(6, i, (i % 2) == 0);
  }

  // Alignment pattern (Versions 2-6 have one alignment pattern at (align_pos, align_pos))
  if (sp.align_pos > 0) {
    int c = sp.align_pos;
    for (int dy = -2; dy <= 2; ++dy) {
      for (int dx = -2; dx <= 2; ++dx) {
        set_func(c + dx, c + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
      }
    }
  }

  // Reserve format info strips & dark module
  auto draw_format = [&](std::vector<uint8_t>& m, int mask, bool mark_func) {
    // ECC Level L format bits = 01 (value 1)
    uint32_t fmt_data = (1u << 3) | static_cast<uint32_t>(mask);
    uint32_t rem_fmt = fmt_data;
    for (int i = 0; i < 10; ++i) {
      rem_fmt = (rem_fmt << 1) ^ ((rem_fmt >> 9) * 0x537u);
    }
    uint32_t fmt_bits = ((fmt_data << 10) | rem_fmt) ^ 0x5412u;

    auto put = [&](int x, int y, bool dark) {
      m[static_cast<size_t>(y * sz + x)] = dark ? 1 : 0;
      if (mark_func) is_func[static_cast<size_t>(y * sz + x)] = 1;
    };
    for (int i = 0; i <= 5; ++i) put(8, i, ((fmt_bits >> i) & 1u) != 0);
    put(8, 7, ((fmt_bits >> 6) & 1u) != 0);
    put(8, 8, ((fmt_bits >> 7) & 1u) != 0);
    put(7, 8, ((fmt_bits >> 8) & 1u) != 0);
    for (int i = 9; i < 15; ++i) put(14 - i, 8, ((fmt_bits >> i) & 1u) != 0);
    for (int i = 0; i < 8; ++i) put(sz - 1 - i, 8, ((fmt_bits >> i) & 1u) != 0);
    for (int i = 8; i < 15; ++i) put(8, sz - 15 + i, ((fmt_bits >> i) & 1u) != 0);
    put(8, sz - 8, true);  // Fixed dark module
  };
  draw_format(grid, 0, true);

  // 4. Zig-zag place codeword bits
  size_t bit_idx = 0;
  size_t total_bits = codewords.size() * 8;
  for (int right = sz - 1; right >= 1; right -= 2) {
    if (right == 6) right = 5;
    for (int vert = 0; vert < sz; ++vert) {
      for (int j = 0; j < 2; ++j) {
        int x = right - j;
        bool upward = (((right + 1) & 2) == 0);
        int y = upward ? (sz - 1 - vert) : vert;
        if (!is_func[static_cast<size_t>(y * sz + x)]) {
          bool dark = false;
          if (bit_idx < total_bits) {
            dark = (((codewords[bit_idx >> 3] >> (7 - (bit_idx & 7))) & 1u) != 0);
            ++bit_idx;
          }
          grid[static_cast<size_t>(y * sz + x)] = dark ? 1 : 0;
        }
      }
    }
  }

  // 5. Try all 8 masks, pick lowest penalty
  auto apply_mask = [&](int mask) {
    std::vector<uint8_t> m = grid;
    for (int y = 0; y < sz; ++y) {
      for (int x = 0; x < sz; ++x) {
        if (is_func[static_cast<size_t>(y * sz + x)]) continue;
        bool inv = false;
        switch (mask) {
          case 0: inv = ((x + y) % 2) == 0; break;
          case 1: inv = (y % 2) == 0; break;
          case 2: inv = (x % 3) == 0; break;
          case 3: inv = ((x + y) % 3) == 0; break;
          case 4: inv = ((x / 3 + y / 2) % 2) == 0; break;
          case 5: inv = ((x * y) % 2 + (x * y) % 3) == 0; break;
          case 6: inv = (((x * y) % 2 + (x * y) % 3) % 2) == 0; break;
          case 7: inv = (((x + y) % 2 + (x * y) % 3) % 2) == 0; break;
        }
        if (inv) m[static_cast<size_t>(y * sz + x)] ^= 1u;
      }
    }
    draw_format(m, mask, false);
    return m;
  };

  auto penalty = [&](const std::vector<uint8_t>& m) -> int {
    int score = 0;
    // Rule 1: adjacent runs >= 5
    for (int y = 0; y < sz; ++y) {
      int run = 1;
      for (int x = 1; x < sz; ++x) {
        if (m[static_cast<size_t>(y * sz + x)] == m[static_cast<size_t>(y * sz + x - 1)]) {
          ++run;
        } else {
          if (run >= 5) score += 3 + (run - 5);
          run = 1;
        }
      }
      if (run >= 5) score += 3 + (run - 5);
    }
    for (int x = 0; x < sz; ++x) {
      int run = 1;
      for (int y = 1; y < sz; ++y) {
        if (m[static_cast<size_t>(y * sz + x)] == m[static_cast<size_t>((y - 1) * sz + x)]) {
          ++run;
        } else {
          if (run >= 5) score += 3 + (run - 5);
          run = 1;
        }
      }
      if (run >= 5) score += 3 + (run - 5);
    }
    // Rule 2: 2x2 blocks
    for (int y = 0; y + 1 < sz; ++y) {
      for (int x = 0; x + 1 < sz; ++x) {
        uint8_t c = m[static_cast<size_t>(y * sz + x)];
        if (c == m[static_cast<size_t>(y * sz + x + 1)] &&
            c == m[static_cast<size_t>((y + 1) * sz + x)] &&
            c == m[static_cast<size_t>((y + 1) * sz + x + 1)]) {
          score += 3;
        }
      }
    }
    // Rule 4: dark ratio balance
    int dark = 0;
    for (uint8_t v : m) dark += v;
    int k = std::abs(dark * 20 - sz * sz * 10) / (sz * sz);
    score += k * 10;
    return score;
  };

  int best_score = 1 << 30;
  std::vector<uint8_t> best_mod;
  for (int mask = 0; mask < 8; ++mask) {
    auto m = apply_mask(mask);
    int sc = penalty(m);
    if (sc < best_score) {
      best_score = sc;
      best_mod = std::move(m);
    }
  }

  out.size = sz;
  out.modules = std::move(best_mod);
  return out;
}

}  // namespace kk
