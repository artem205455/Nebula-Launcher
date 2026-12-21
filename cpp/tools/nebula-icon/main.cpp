// The Nebula icon: decode the installer's original PNG and write a multi-frame
// ICO for both Windows executables.
//
// The picture is never redrawn here. The PNG is the product's mark (the
// launcher's 1360x1157 mark is padded with transparent pixels to a square);
// this tool only resamples it with an area average to the sizes Windows uses
// for Explorer, the taskbar and the large-icon view. Frames are PNGs, which
// Windows 10 and 11 read at any of these sizes. The inflate is the same
// vendored puff.c the launcher uses for ZIP entries: no new dependency.
//
//   nebula-icon --src <logo.png> --out <app.ico>
#include "puff.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

constexpr std::array<int, 7> kSizes = {16, 24, 32, 48, 64, 128, 256};

struct Png {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;  // straight alpha, top-down
};

uint32_t read_be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

void write_be32(uint8_t* p, uint32_t value) {
  p[0] = uint8_t(value >> 24);
  p[1] = uint8_t(value >> 16);
  p[2] = uint8_t(value >> 8);
  p[3] = uint8_t(value);
}

void append_be32(std::vector<uint8_t>& out, uint32_t value) {
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(value >> shift));
}

// The ICO directory uses little-endian DWORDs (PNG chunks use big-endian).
void write_le32(uint8_t* p, uint32_t value) {
  p[0] = uint8_t(value);
  p[1] = uint8_t(value >> 8);
  p[2] = uint8_t(value >> 16);
  p[3] = uint8_t(value >> 24);
}

// CRC-32 over a range, the one PNG chunks use.
uint32_t png_crc(const uint8_t* data, size_t size) {
  uint32_t crc = 0xffffffff;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return crc ^ 0xffffffff;
}

bool png_chunk(const std::vector<uint8_t>& bytes, size_t& offset, const char* kind,
               std::vector<uint8_t>& data) {
  if (offset + 12 > bytes.size()) return false;
  const uint32_t length = read_be32(bytes.data() + offset);
  if (length > bytes.size() - offset - 12) return false;
  if (std::memcmp(bytes.data() + offset + 4, kind, 4) != 0) return false;
  data.assign(bytes.begin() + offset + 8, bytes.begin() + offset + 8 + length);
  offset += size_t(length) + 12;
  return true;
}

bool decode_png(const std::string& path, Png& image, std::string& error) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    error = "cannot open " + path;
    return false;
  }
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)),
                                   std::istreambuf_iterator<char>());
  const uint8_t signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
  if (bytes.size() < 8 || std::memcmp(bytes.data(), signature, 8) != 0) {
    error = path + " is not a PNG";
    return false;
  }
  size_t offset = 8;
  std::vector<uint8_t> header;
  std::vector<uint8_t> idat;
  std::vector<uint8_t> chunk;
  if (!png_chunk(bytes, offset, "IHDR", header) || header.size() < 13) {
    error = path + " carries no PNG header";
    return false;
  }
  image.width = int(read_be32(header.data()));
  image.height = int(read_be32(header.data() + 4));
  const uint8_t depth = header[8];
  const uint8_t colour_type = header[9];
  const bool interlaced = header[12] != 0;
  while (offset + 12 <= bytes.size()) {
    if (png_chunk(bytes, offset, "IDAT", chunk)) {
      idat.insert(idat.end(), chunk.begin(), chunk.end());
      continue;
    }
    if (png_chunk(bytes, offset, "IEND", chunk)) break;
    // An ancillary chunk: skip it by its length, as PNG requires.
    const uint32_t length = read_be32(bytes.data() + offset);
    if (length > bytes.size() - offset - 12) break;
    offset += size_t(length) + 12;
  }
  if (image.width <= 0 || image.height <= 0) {
    error = path + " carries no PNG header";
    return false;
  }
  if (interlaced || depth != 8 || (colour_type != 6 && colour_type != 2)) {
    error = path + " is not an 8-bit non-interlaced RGB/RGBA PNG";
    return false;
  }
  if (image.width < kSizes.back() || image.height < kSizes.back()) {
    error = path + " is smaller than 256px";
    return false;
  }
  const int channels = colour_type == 6 ? 4 : 3;
  const size_t stride = size_t(image.width) * channels;
  std::vector<uint8_t> raw(size_t(image.height) * (stride + 1));
  unsigned long source_length = static_cast<unsigned long>(idat.size());
  unsigned long output_length = static_cast<unsigned long>(raw.size());
  // PNG's IDAT is a zlib stream: a two-byte header, then raw deflate, then the
  // four-byte Adler-32. puff takes the deflate bytes between them.
  if (idat.size() < 6 || puff(raw.data(), &output_length, idat.data() + 2, &source_length) != 0 ||
      output_length != raw.size()) {
    error = path + " has a damaged PNG image stream";
    return false;
  }
  image.rgba.resize(size_t(image.width) * image.height * 4);
  for (int y = 0; y < image.height; ++y) {
    uint8_t* line = raw.data() + size_t(y) * (stride + 1);
    const uint8_t filter = line[0];
    for (size_t x = 0; x < stride; ++x) {
      const size_t left = x >= size_t(channels) ? size_t(channels) : 0;
      const uint8_t a = left ? line[1 + x - left] : 0;
      const uint8_t b = y > 0 ? raw[size_t(y - 1) * (stride + 1) + 1 + x] : 0;
      const uint8_t c = (y > 0 && left) ? raw[size_t(y - 1) * (stride + 1) + 1 + x - left] : 0;
      uint8_t decoded = line[1 + x];
      if (filter == 1) decoded = uint8_t(decoded + a);
      else if (filter == 2) decoded = uint8_t(decoded + b);
      else if (filter == 3) decoded = uint8_t(decoded + uint8_t((a + b) / 2));
      else if (filter == 4) {
        const int p = a + b - c;
        const int pa = std::abs(p - a);
        const int pb = std::abs(p - b);
        const int pc = std::abs(p - c);
        decoded = uint8_t(decoded + (pa <= pb && pa <= pc ? a : (pb <= pc ? b : c)));
      } else if (filter != 0) {
        error = path + " uses an unknown PNG filter";
        return false;
      }
      line[1 + x] = decoded;
    }
    for (int x = 0; x < image.width; ++x) {
      const uint8_t* src = line + 1 + size_t(x) * channels;
      uint8_t* dst = image.rgba.data() + (size_t(y) * image.width + x) * 4;
      dst[0] = src[0];
      dst[1] = src[1];
      dst[2] = src[2];
      dst[3] = channels == 4 ? src[3] : 255;
    }
  }
  return true;
}

// Pads a non-square mark with transparent pixels to a square canvas, centred
// and without scaling: the icon keeps the mark's own proportions. The original
// PNG is never redrawn; only the transparent margin is added around it.
Png pad_to_square(const Png& image) {
  if (image.width == image.height) return image;
  Png square;
  square.width = std::max(image.width, image.height);
  square.height = square.width;
  square.rgba.assign(size_t(square.width) * square.height * 4, 0);
  const int offset_x = (square.width - image.width) / 2;
  const int offset_y = (square.height - image.height) / 2;
  for (int y = 0; y < image.height; ++y) {
    const uint8_t* src = image.rgba.data() + size_t(y) * image.width * 4;
    uint8_t* dst = square.rgba.data() +
                   (size_t(y + offset_y) * square.width + offset_x) * 4;
    std::copy(src, src + size_t(image.width) * 4, dst);
  }
  return square;
}

// Alpha-weighted area average: transparent edges survive, and no dark fringe
// is dragged into the mark's blue gradient.
std::vector<uint8_t> rescale(const Png& image, int size) {
  std::vector<uint8_t> out(size_t(size) * size * 4, 0);
  for (int y = 0; y < size; ++y) {
    const int y0 = y * image.height / size;
    int y1 = (y + 1) * image.height / size;
    if (y1 <= y0) y1 = y0 + 1;
    for (int x = 0; x < size; ++x) {
      const int x0 = x * image.width / size;
      int x1 = (x + 1) * image.width / size;
      if (x1 <= x0) x1 = x0 + 1;
      uint64_t sum_a = 0, sum_r = 0, sum_g = 0, sum_b = 0, count = 0;
      for (int sy = y0; sy < y1; ++sy) {
        for (int sx = x0; sx < x1; ++sx) {
          const uint8_t* pixel = image.rgba.data() + (size_t(sy) * image.width + sx) * 4;
          const uint64_t a = pixel[3];
          sum_a += a;
          sum_r += pixel[0] * a;
          sum_g += pixel[1] * a;
          sum_b += pixel[2] * a;
          ++count;
        }
      }
      uint8_t* dst = out.data() + (size_t(y) * size + x) * 4;
      if (count == 0 || sum_a == 0) continue;
      dst[0] = uint8_t(sum_r / sum_a);
      dst[1] = uint8_t(sum_g / sum_a);
      dst[2] = uint8_t(sum_b / sum_a);
      dst[3] = uint8_t(sum_a / count);
    }
  }
  return out;
}

uint32_t adler32(const std::vector<uint8_t>& data) {
  uint32_t a = 1, b = 0;
  for (uint8_t value : data) {
    a = (a + value) % 65521;
    b = (b + a) % 65521;
  }
  return (b << 16) | a;
}

// A PNG writer that needs no zlib: one IHDR, one IDAT made of stored deflate
// blocks, one IEND. Stored blocks are the raw scanlines with a five-byte header.
std::vector<uint8_t> encode_png(const std::vector<uint8_t>& rgba, int size) {
  std::vector<uint8_t> raw;
  raw.reserve(size_t(size) * (size_t(size) * 4 + 1));
  for (int y = 0; y < size; ++y) {
    raw.push_back(0);  // filter: none
    const uint8_t* row = rgba.data() + size_t(y) * size * 4;
    raw.insert(raw.end(), row, row + size_t(size) * 4);
  }
  std::vector<uint8_t> deflate;
  size_t at = 0;
  do {
    const size_t chunk_size = std::min<size_t>(65535, raw.size() - at);
    const bool last = at + chunk_size == raw.size();
    deflate.push_back(last ? 1 : 0);  // BFINAL, stored block
    deflate.push_back(uint8_t(chunk_size));
    deflate.push_back(uint8_t(chunk_size >> 8));
    deflate.push_back(uint8_t(~chunk_size));
    deflate.push_back(uint8_t(~chunk_size >> 8));
    deflate.insert(deflate.end(), raw.begin() + at, raw.begin() + at + chunk_size);
    at += chunk_size;
  } while (at < raw.size());

  std::vector<uint8_t> png = {137, 80, 78, 71, 13, 10, 26, 10};
  std::vector<uint8_t> ihdr = {0, 0, 0, 0, 0, 0, 0, 0, 8, 6, 0, 0, 0};
  write_be32(ihdr.data(), uint32_t(size));
  write_be32(ihdr.data() + 4, uint32_t(size));
  auto chunk = [&png](const char* kind, const std::vector<uint8_t>& data) {
    append_be32(png, uint32_t(data.size()));
    const size_t start = png.size();
    png.insert(png.end(), kind, kind + 4);
    png.insert(png.end(), data.begin(), data.end());
    append_be32(png, png_crc(png.data() + start, data.size() + 4));
  };
  chunk("IHDR", ihdr);
  std::vector<uint8_t> zipped = {0x78, 0x01};
  zipped.insert(zipped.end(), deflate.begin(), deflate.end());
  append_be32(zipped, adler32(raw));
  chunk("IDAT", zipped);
  chunk("IEND", {});
  return png;
}

bool write_file(const std::string& path, const std::vector<uint8_t>& bytes, std::string& error) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()))) {
    error = "cannot write " + path;
    return false;
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  std::string source;
  std::string destination;
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    if (argument == "--src" && i + 1 < argc) source = argv[++i];
    else if (argument == "--out" && i + 1 < argc) destination = argv[++i];
  }
  if (source.empty() || destination.empty()) {
    std::fprintf(stderr, "usage: nebula-icon --src <logo.png> --out <app.ico>\n");
    return 2;
  }
  Png image;
  std::string error;
  if (!decode_png(source, image, error)) {
    std::fprintf(stderr, "nebula-icon: %s\n", error.c_str());
    return 1;
  }
  Png square = pad_to_square(image);
  std::vector<std::vector<uint8_t>> frames;
  for (int size : kSizes) frames.push_back(encode_png(rescale(square, size), size));

  std::vector<uint8_t> ico(6 + 16 * frames.size(), 0);
  ico[2] = 1;  // type: icon
  ico[4] = uint8_t(frames.size());
  ico[5] = uint8_t(frames.size() >> 8);
  uint32_t offset = uint32_t(ico.size());
  for (size_t i = 0; i < frames.size(); ++i) {
    uint8_t* entry = ico.data() + 6 + i * 16;
    entry[0] = kSizes[i] == 256 ? 0 : uint8_t(kSizes[i]);
    entry[1] = entry[0];
    entry[4] = 1;   // colour planes
    entry[6] = 32;  // bits per pixel
    write_le32(entry + 8, uint32_t(frames[i].size()));
    write_le32(entry + 12, offset);
    offset += uint32_t(frames[i].size());
  }
  for (const auto& frame : frames) ico.insert(ico.end(), frame.begin(), frame.end());
  if (!write_file(destination, ico, error)) {
    std::fprintf(stderr, "nebula-icon: %s\n", error.c_str());
    return 1;
  }
  std::printf("nebula-icon: wrote %s from %s (7 frames, %zu bytes)\n", destination.c_str(),
              source.c_str(), ico.size());
  return 0;
}
