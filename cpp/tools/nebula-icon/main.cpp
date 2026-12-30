// The Nebula icon: rasterise the product's SVG logo (or decode an older PNG)
// and write a multi-frame ICO for both Windows executables.
//
// The picture is never redrawn here. The SVG is the single source of the mark;
// the PNG path is kept so older inputs still produce an icon. This tool
// resamples the raster with an area average to the sizes Windows uses for
// Explorer, the taskbar and the large-icon view. Frames are PNGs, which
// Windows 10 and 11 read at any of these sizes. The inflate is the same
// vendored puff.c the launcher uses for ZIP entries: no new dependency.
//
//   nebula-icon --src <logo.svg> --out <app.ico>
#include "puff.h"

#include <algorithm>
#include <array>
#include <cmath>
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

// ---------------------------------------------------------------------------
// SVG input: the launcher's mark is a small, flat SVG (paths, solid paints,
// linear gradients and strokes). The rasteriser below implements exactly that
// subset so the icon is still generated from the source logo, with no external
// SVG library and no committed raster copy to fall out of step.
// ---------------------------------------------------------------------------

struct SvgPoint {
  double x = 0.0;
  double y = 0.0;
};

struct SvgColour {
  double r = 0.0, g = 0.0, b = 0.0, a = 1.0;
};

struct SvgStop {
  double offset = 0.0;
  SvgColour colour;
};

struct SvgGradient {
  std::string id;
  double x1 = 0.0, y1 = 0.0, x2 = 1.0, y2 = 0.0;
  std::vector<SvgStop> stops;
};

struct SvgPaint {
  bool none = false;
  bool gradient = false;
  std::string gradient_id;
  SvgColour colour;
};

struct SvgShape {
  std::vector<std::vector<SvgPoint>> subpaths;
  SvgPaint fill;
  SvgPaint stroke;
  double fill_opacity = 1.0;
  double stroke_opacity = 1.0;
  double opacity = 1.0;
  double stroke_width = 1.0;
  double min_x = 0.0, min_y = 0.0, max_x = 0.0, max_y = 0.0;
};

std::string trim_copy(const std::string& text) {
  size_t begin = 0, end = text.size();
  while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r' ||
                         text[begin] == '\n')) {
    ++begin;
  }
  while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' ||
                         text[end - 1] == '\r' || text[end - 1] == '\n')) {
    --end;
  }
  return text.substr(begin, end - begin);
}

std::string svg_attribute(const std::string& tag, const std::string& name) {
  const std::string needle = " " + name + "=\"";
  size_t at = tag.find(needle);
  if (at == std::string::npos) {
    if (tag.rfind(name + "=\"", 0) == 0) at = 0;
    else return {};
    const size_t value = at + name.size() + 2;
    const size_t close = tag.find('"', value);
    return close == std::string::npos ? std::string() : tag.substr(value, close - value);
  }
  const size_t value = at + needle.size();
  const size_t close = tag.find('"', value);
  return close == std::string::npos ? std::string() : tag.substr(value, close - value);
}

double parse_number(const std::string& text, double fallback) {
  try {
    size_t used = 0;
    const double value = std::stod(text, &used);
    return used == 0 ? fallback : value;
  } catch (...) {
    return fallback;
  }
}

SvgColour parse_colour(const std::string& text, SvgColour fallback) {
  std::string value = trim_copy(text);
  if (value.size() < 2 || value[0] != '#') return fallback;
  value = value.substr(1);
  if (value.size() == 3) {
    value = std::string{value[0], value[0], value[1], value[1], value[2], value[2]};
  }
  if (value.size() != 6) return fallback;
  auto component = [&value](size_t at) {
    return double(std::stoi(value.substr(at, 2), nullptr, 16)) / 255.0;
  };
  try {
    SvgColour colour;
    colour.r = component(0);
    colour.g = component(2);
    colour.b = component(4);
    colour.a = 1.0;
    return colour;
  } catch (...) {
    return fallback;
  }
}

SvgPaint parse_paint(const std::string& text, bool default_black) {
  SvgPaint paint;
  const std::string value = trim_copy(text);
  if (value == "none") {
    paint.none = true;
    return paint;
  }
  if (value.rfind("url(#", 0) == 0 && value.size() > 6) {
    paint.gradient = true;
    paint.gradient_id = value.substr(5, value.find(')', 5) - 5);
    return paint;
  }
  if (value.empty()) {
    if (!default_black) {
      paint.none = true;
      return paint;
    }
    paint.colour = SvgColour{0.0, 0.0, 0.0, 1.0};
    return paint;
  }
  paint.colour = parse_colour(value, SvgColour{0.0, 0.0, 0.0, 1.0});
  return paint;
}

SvgColour gradient_colour(const SvgGradient& gradient, double t) {
  if (gradient.stops.empty()) return SvgColour{0.0, 0.0, 0.0, 1.0};
  if (t <= gradient.stops.front().offset) return gradient.stops.front().colour;
  if (t >= gradient.stops.back().offset) return gradient.stops.back().colour;
  for (size_t i = 1; i < gradient.stops.size(); ++i) {
    const SvgStop& right = gradient.stops[i];
    if (t > right.offset) continue;
    const SvgStop& left = gradient.stops[i - 1];
    const double span = right.offset - left.offset;
    const double k = span <= 0.0 ? 0.0 : (t - left.offset) / span;
    SvgColour out;
    out.r = left.colour.r + (right.colour.r - left.colour.r) * k;
    out.g = left.colour.g + (right.colour.g - left.colour.g) * k;
    out.b = left.colour.b + (right.colour.b - left.colour.b) * k;
    out.a = left.colour.a + (right.colour.a - left.colour.a) * k;
    return out;
  }
  return gradient.stops.back().colour;
}

bool paint_colour(const SvgPaint& paint, double x, double y, const SvgShape& shape,
                  const std::vector<SvgGradient>& gradients, double opacity, SvgColour& out) {
  if (paint.none) return false;
  if (!paint.gradient) {
    out = paint.colour;
    out.a *= opacity;
    return true;
  }
  for (const SvgGradient& gradient : gradients) {
    if (gradient.id != paint.gradient_id) continue;
    const double width = std::max(1e-9, shape.max_x - shape.min_x);
    const double height = std::max(1e-9, shape.max_y - shape.min_y);
    const double u = (x - shape.min_x) / width;
    const double v = (y - shape.min_y) / height;
    const double dx = gradient.x2 - gradient.x1;
    const double dy = gradient.y2 - gradient.y1;
    const double length2 = dx * dx + dy * dy;
    double t = length2 <= 1e-12 ? 0.0 : ((u - gradient.x1) * dx + (v - gradient.y1) * dy) / length2;
    t = std::max(0.0, std::min(1.0, t));
    out = gradient_colour(gradient, t);
    out.a *= opacity;
    return true;
  }
  return false;
}

class SvgPathReader {
 public:
  explicit SvgPathReader(const std::string& data) : data_(data) {}

  bool read_number(double& value) {
    skip_separators();
    if (position_ >= data_.size()) return false;
    const char first = data_[position_];
    if (!(first == '-' || first == '+' || first == '.' || (first >= '0' && first <= '9'))) {
      return false;
    }
    const size_t start = position_;
    if (data_[position_] == '-' || data_[position_] == '+') ++position_;
    while (position_ < data_.size() &&
           ((data_[position_] >= '0' && data_[position_] <= '9') || data_[position_] == '.')) {
      ++position_;
    }
    if (position_ < data_.size() && (data_[position_] == 'e' || data_[position_] == 'E')) {
      ++position_;
      if (position_ < data_.size() && (data_[position_] == '-' || data_[position_] == '+')) {
        ++position_;
      }
      while (position_ < data_.size() && data_[position_] >= '0' && data_[position_] <= '9') {
        ++position_;
      }
    }
    try {
      value = std::stod(data_.substr(start, position_ - start));
      return true;
    } catch (...) {
      return false;
    }
  }

  bool at_end() {
    skip_separators();
    return position_ >= data_.size();
  }

  char command() {
    skip_separators();
    if (position_ >= data_.size()) return 0;
    const char c = data_[position_];
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
      ++position_;
      return c;
    }
    return 0;
  }

  bool has_number() {
    skip_separators();
    if (position_ >= data_.size()) return false;
    const char c = data_[position_];
    return c == '-' || c == '+' || c == '.' || (c >= '0' && c <= '9');
  }

 private:
  void skip_separators() {
    while (position_ < data_.size() &&
           (data_[position_] == ' ' || data_[position_] == '\t' || data_[position_] == '\r' ||
            data_[position_] == '\n' || data_[position_] == ',')) {
      ++position_;
    }
  }

  const std::string& data_;
  size_t position_ = 0;
};

SvgPoint cubic_point(const SvgPoint& p0, const SvgPoint& p1, const SvgPoint& p2,
                     const SvgPoint& p3, double t) {
  const double u = 1.0 - t;
  const double b0 = u * u * u;
  const double b1 = 3.0 * u * u * t;
  const double b2 = 3.0 * u * t * t;
  const double b3 = t * t * t;
  return SvgPoint{b0 * p0.x + b1 * p1.x + b2 * p2.x + b3 * p3.x,
                  b0 * p0.y + b1 * p1.y + b2 * p2.y + b3 * p3.y};
}

void append_cubic(std::vector<SvgPoint>& out, const SvgPoint& p0, const SvgPoint& p1,
                  const SvgPoint& p2, const SvgPoint& p3) {
  constexpr int kSegments = 16;
  for (int i = 1; i <= kSegments; ++i) {
    out.push_back(cubic_point(p0, p1, p2, p3, double(i) / kSegments));
  }
}

bool parse_path_data(const std::string& data, std::vector<std::vector<SvgPoint>>& subpaths) {
  SvgPathReader reader(data);
  std::vector<SvgPoint> current_path;
  SvgPoint current{0.0, 0.0};
  SvgPoint start{0.0, 0.0};
  SvgPoint previous_cubic_control{0.0, 0.0};
  bool had_cubic = false;
  char command = 0;

  auto flush = [&]() {
    if (!current_path.empty()) {
      subpaths.push_back(current_path);
      current_path.clear();
    }
  };
  auto number = [&](double& value) { return reader.read_number(value); };

  while (!reader.at_end()) {
    const char next = reader.command();
    if (next != 0) command = next;
    if (command == 0) break;

    if (command == 'Z' || command == 'z') {
      current = start;
      flush();
      command = 0;
      continue;
    }
    if (command == 'M' || command == 'm') {
      double x = 0.0, y = 0.0;
      if (!number(x) || !number(y)) return false;
      flush();
      if (command == 'm') {
        x += current.x;
        y += current.y;
      }
      current = SvgPoint{x, y};
      start = current;
      current_path.push_back(current);
      command = command == 'M' ? 'L' : 'l';
      had_cubic = false;
      continue;
    }
    if (command == 'L' || command == 'l') {
      double x = 0.0, y = 0.0;
      if (!number(x) || !number(y)) return false;
      if (command == 'l') {
        x += current.x;
        y += current.y;
      }
      current = SvgPoint{x, y};
      current_path.push_back(current);
      had_cubic = false;
      continue;
    }
    if (command == 'H' || command == 'h') {
      double x = 0.0;
      if (!number(x)) return false;
      current.x = command == 'h' ? current.x + x : x;
      current_path.push_back(current);
      had_cubic = false;
      continue;
    }
    if (command == 'V' || command == 'v') {
      double y = 0.0;
      if (!number(y)) return false;
      current.y = command == 'v' ? current.y + y : y;
      current_path.push_back(current);
      had_cubic = false;
      continue;
    }
    if (command == 'C' || command == 'c' || command == 'S' || command == 's') {
      SvgPoint c1{current.x, current.y};
      SvgPoint c2{0.0, 0.0};
      SvgPoint end{0.0, 0.0};
      const bool smooth = command == 'S' || command == 's';
      const bool relative = command == 'c' || command == 's';
      if (!smooth) {
        if (!number(c1.x) || !number(c1.y)) return false;
      }
      if (!number(c2.x) || !number(c2.y) || !number(end.x) || !number(end.y)) return false;
      if (relative) {
        if (!smooth) {
          c1.x += current.x;
          c1.y += current.y;
        }
        c2.x += current.x;
        c2.y += current.y;
        end.x += current.x;
        end.y += current.y;
      }
      if (smooth) {
        if (had_cubic) {
          c1.x = 2.0 * current.x - previous_cubic_control.x;
          c1.y = 2.0 * current.y - previous_cubic_control.y;
        } else {
          c1 = current;
        }
      }
      append_cubic(current_path, current, c1, c2, end);
      previous_cubic_control = c2;
      had_cubic = true;
      current = end;
      continue;
    }
    // An unsupported command: stop at the first bytes this renderer cannot read.
    return false;
  }
  flush();
  return !subpaths.empty();
}

bool point_in_polygon(const std::vector<SvgPoint>& polygon, double x, double y) {
  bool inside = false;
  for (size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
    const SvgPoint& a = polygon[i];
    const SvgPoint& b = polygon[j];
    if (((a.y > y) != (b.y > y)) &&
        x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x) {
      inside = !inside;
    }
  }
  return inside;
}

double distance_to_segment(double px, double py, const SvgPoint& a, const SvgPoint& b) {
  const double dx = b.x - a.x;
  const double dy = b.y - a.y;
  const double length2 = dx * dx + dy * dy;
  double t = length2 <= 1e-12 ? 0.0 : ((px - a.x) * dx + (py - a.y) * dy) / length2;
  t = std::max(0.0, std::min(1.0, t));
  const double cx = a.x + dx * t;
  const double cy = a.y + dy * t;
  const double ex = px - cx;
  const double ey = py - cy;
  return std::sqrt(ex * ex + ey * ey);
}

void composite(SvgColour& destination, const SvgColour& source) {
  if (source.a <= 0.0) return;
  const double out_alpha = source.a + destination.a * (1.0 - source.a);
  if (out_alpha <= 1e-12) return;
  destination.r = (source.r * source.a + destination.r * destination.a * (1.0 - source.a)) /
                  out_alpha;
  destination.g = (source.g * source.a + destination.g * destination.a * (1.0 - source.a)) /
                  out_alpha;
  destination.b = (source.b * source.a + destination.b * destination.a * (1.0 - source.a)) /
                  out_alpha;
  destination.a = out_alpha;
}

bool parse_svg(const std::string& text, double& view_x, double& view_y, double& view_width,
               double& view_height, std::vector<SvgGradient>& gradients,
               std::vector<SvgShape>& shapes) {
  const size_t svg_tag = text.find("<svg");
  if (svg_tag == std::string::npos) return false;
  const size_t svg_end = text.find('>', svg_tag);
  if (svg_end == std::string::npos) return false;
  const std::string svg_head = text.substr(svg_tag, svg_end - svg_tag);
  const std::string view_box = svg_attribute(svg_head, "viewBox");
  if (!view_box.empty()) {
    SvgPathReader box(view_box);
    if (!box.read_number(view_x) || !box.read_number(view_y) ||
        !box.read_number(view_width) || !box.read_number(view_height)) {
      return false;
    }
  } else {
    view_x = 0.0;
    view_y = 0.0;
    view_width = parse_number(svg_attribute(svg_head, "width"), 64.0);
    view_height = parse_number(svg_attribute(svg_head, "height"), 64.0);
  }
  if (view_width <= 0.0 || view_height <= 0.0) return false;

  size_t position = 0;
  while ((position = text.find("<linearGradient", position)) != std::string::npos) {
    const size_t tag_end = text.find('>', position);
    if (tag_end == std::string::npos) return false;
    const std::string head = text.substr(position, tag_end - position);
    SvgGradient gradient;
    gradient.id = svg_attribute(head, "id");
    gradient.x1 = parse_number(svg_attribute(head, "x1"), 0.0);
    gradient.y1 = parse_number(svg_attribute(head, "y1"), 0.0);
    gradient.x2 = parse_number(svg_attribute(head, "x2"), 1.0);
    gradient.y2 = parse_number(svg_attribute(head, "y2"), 0.0);
    const size_t close = text.find("</linearGradient>", tag_end);
    const size_t limit = close == std::string::npos ? text.size() : close;
    size_t stop_at = tag_end;
    while ((stop_at = text.find("<stop", stop_at)) != std::string::npos && stop_at < limit) {
      const size_t stop_end = text.find('>', stop_at);
      if (stop_end == std::string::npos || stop_end > limit) break;
      const std::string stop_tag = text.substr(stop_at, stop_end - stop_at);
      SvgStop stop;
      stop.offset = parse_number(svg_attribute(stop_tag, "offset"), 0.0);
      if (stop.offset > 1.0) stop.offset /= 100.0;
      stop.colour =
          parse_colour(svg_attribute(stop_tag, "stop-color"), SvgColour{0.0, 0.0, 0.0, 1.0});
      stop.colour.a = parse_number(svg_attribute(stop_tag, "stop-opacity"), 1.0);
      gradient.stops.push_back(stop);
      stop_at = stop_end + 1;
    }
    std::sort(gradient.stops.begin(), gradient.stops.end(),
              [](const SvgStop& a, const SvgStop& b) { return a.offset < b.offset; });
    gradients.push_back(gradient);
    position = limit;
  }

  position = 0;
  while ((position = text.find("<path", position)) != std::string::npos) {
    const size_t tag_end = text.find('>', position);
    if (tag_end == std::string::npos) return false;
    const std::string tag = text.substr(position, tag_end - position);
    position = tag_end + 1;
    SvgShape shape;
    const std::string data = svg_attribute(tag, "d");
    if (data.empty()) continue;
    if (!parse_path_data(data, shape.subpaths)) {
      return false;
    }
    shape.fill = parse_paint(svg_attribute(tag, "fill"), true);
    shape.stroke = parse_paint(svg_attribute(tag, "stroke"), false);
    shape.fill_opacity = parse_number(svg_attribute(tag, "fill-opacity"), 1.0);
    shape.stroke_opacity = parse_number(svg_attribute(tag, "stroke-opacity"), 1.0);
    shape.opacity = parse_number(svg_attribute(tag, "opacity"), 1.0);
    shape.stroke_width = parse_number(svg_attribute(tag, "stroke-width"), 1.0);
    shape.min_x = shape.min_y = 1e30;
    shape.max_x = shape.max_y = -1e30;
    for (const auto& path : shape.subpaths) {
      for (const SvgPoint& point : path) {
        shape.min_x = std::min(shape.min_x, point.x);
        shape.min_y = std::min(shape.min_y, point.y);
        shape.max_x = std::max(shape.max_x, point.x);
        shape.max_y = std::max(shape.max_y, point.y);
      }
    }
    shapes.push_back(shape);
  }
  return !shapes.empty();
}

bool decode_svg(const std::string& path, Png& image, std::string& error) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    error = "cannot open " + path;
    return false;
  }
  const std::string text((std::istreambuf_iterator<char>(input)),
                         std::istreambuf_iterator<char>());
  double view_x = 0.0, view_y = 0.0, view_width = 0.0, view_height = 0.0;
  std::vector<SvgGradient> gradients;
  std::vector<SvgShape> shapes;
  if (!parse_svg(text, view_x, view_y, view_width, view_height, gradients, shapes)) {
    error = path + " is not an SVG this tool can rasterise";
    return false;
  }
  constexpr int kCanvas = 256;
  constexpr int kSamples = 4;
  image.width = kCanvas;
  image.height = kCanvas;
  image.rgba.resize(size_t(kCanvas) * kCanvas * 4, 0);
  const double extent = std::max(view_width, view_height);
  const double scale = double(kCanvas) / extent;
  const double offset_x = (double(kCanvas) - view_width * scale) * 0.5;
  const double offset_y = (double(kCanvas) - view_height * scale) * 0.5;
  for (int py = 0; py < kCanvas; ++py) {
    for (int px = 0; px < kCanvas; ++px) {
      double sum_r = 0.0, sum_g = 0.0, sum_b = 0.0, sum_a = 0.0;
      for (int sy = 0; sy < kSamples; ++sy) {
        for (int sx = 0; sx < kSamples; ++sx) {
          const double target_x = (px + (sx + 0.5) / kSamples - offset_x) / scale + view_x;
          const double target_y = (py + (sy + 0.5) / kSamples - offset_y) / scale + view_y;
          SvgColour result{0.0, 0.0, 0.0, 0.0};
          for (const SvgShape& shape : shapes) {
            bool inside = false;
            for (const auto& polygon : shape.subpaths) {
              if (polygon.size() >= 3 && point_in_polygon(polygon, target_x, target_y)) {
                inside = true;
                break;
              }
            }
            SvgColour fill;
            if (inside && paint_colour(shape.fill, target_x, target_y, shape, gradients,
                                       shape.opacity * shape.fill_opacity, fill)) {
              composite(result, fill);
            }
            if (!shape.stroke.none && shape.stroke_width > 0.0) {
              bool on_stroke = false;
              const double half = shape.stroke_width * 0.5;
              for (const auto& polygon : shape.subpaths) {
                for (size_t i = 1; i < polygon.size() && !on_stroke; ++i) {
                  if (distance_to_segment(target_x, target_y, polygon[i - 1], polygon[i]) <= half) {
                    on_stroke = true;
                  }
                }
                if (on_stroke) break;
              }
              SvgColour stroke;
              if (on_stroke && paint_colour(shape.stroke, target_x, target_y, shape, gradients,
                                            shape.opacity * shape.stroke_opacity, stroke)) {
                composite(result, stroke);
              }
            }
          }
          sum_r += result.r * result.a;
          sum_g += result.g * result.a;
          sum_b += result.b * result.a;
          sum_a += result.a;
        }
      }
      uint8_t* pixel = image.rgba.data() + (size_t(py) * kCanvas + px) * 4;
      if (sum_a > 1e-12) {
        pixel[0] = uint8_t(std::max(0.0, std::min(255.0, sum_r / sum_a * 255.0 + 0.5)));
        pixel[1] = uint8_t(std::max(0.0, std::min(255.0, sum_g / sum_a * 255.0 + 0.5)));
        pixel[2] = uint8_t(std::max(0.0, std::min(255.0, sum_b / sum_a * 255.0 + 0.5)));
        pixel[3] = uint8_t(std::max(0.0, std::min(255.0, sum_a / (kSamples * kSamples) * 255.0 + 0.5)));
      }
    }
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
    std::fprintf(stderr, "usage: nebula-icon --src <logo.svg|logo.png> --out <app.ico>\n");
    return 2;
  }
  Png image;
  std::string error;
  const bool svg = source.size() >= 4 && source.compare(source.size() - 4, 4, ".svg") == 0;
  const bool decoded = svg ? decode_svg(source, image, error) : decode_png(source, image, error);
  if (!decoded) {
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
