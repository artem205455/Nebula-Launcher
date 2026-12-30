// nebula-ico-check: prove that a Windows executable carries the Nebula icon,
// frame for frame, instead of merely carrying some icon.
//
// A framework's default icon is a valid RT_GROUP_ICON/RT_ICON pair, and so is a
// leftover resource from another product: counting resources proves nothing.
// This tool reads the PE resource directory, reads the group icon's own frame
// list and compares every RT_ICON's bytes with the ICO the build generated from
// the product's logo.svg. A different picture, one missing size or a group that
// points at another image is a failure with the reason printed.
//
//   nebula-ico-check --exe <Nebula.exe> --ico <nebula-app.ico>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace {

uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

struct Section {
  uint32_t virtual_address = 0;
  uint32_t virtual_size = 0;
  uint32_t raw_offset = 0;
  uint32_t raw_size = 0;
};

struct Image {
  std::vector<uint8_t> bytes;
  std::vector<Section> sections;
  uint32_t resource_rva = 0;
  uint32_t resource_size = 0;
};

bool load(const std::string& path, Image& image, std::string& error) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    error = "cannot open " + path;
    return false;
  }
  image.bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  const auto& bytes = image.bytes;
  if (bytes.size() < 0x40 || bytes[0] != 'M' || bytes[1] != 'Z') {
    error = path + " is not a PE file";
    return false;
  }
  const uint32_t pe = le32(bytes.data() + 0x3c);
  if (pe + 24 > bytes.size() || std::memcmp(bytes.data() + pe, "PE\0\0", 4) != 0) {
    error = path + " carries no PE header";
    return false;
  }
  const uint16_t section_count = le16(bytes.data() + pe + 6);
  const uint16_t optional_size = le16(bytes.data() + pe + 20);
  const size_t optional = pe + 24;
  if (optional + optional_size > bytes.size()) {
    error = path + " has a truncated optional header";
    return false;
  }
  const uint16_t magic = le16(bytes.data() + optional);
  const size_t directories = optional + (magic == 0x20b ? 112 : 96);
  if (directories + 24 > optional + optional_size) {
    error = path + " has no data directories";
    return false;
  }
  // The resource table is data directory 2.
  image.resource_rva = le32(bytes.data() + directories + 2 * 8);
  image.resource_size = le32(bytes.data() + directories + 2 * 8 + 4);
  if (image.resource_rva == 0 || image.resource_size == 0) {
    error = path + " carries no resource directory";
    return false;
  }
  const size_t section_table = optional + optional_size;
  for (uint16_t i = 0; i < section_count; ++i) {
    const size_t entry = section_table + size_t(i) * 40;
    if (entry + 40 > bytes.size()) break;
    Section section;
    section.virtual_size = le32(bytes.data() + entry + 8);
    section.virtual_address = le32(bytes.data() + entry + 12);
    section.raw_size = le32(bytes.data() + entry + 16);
    section.raw_offset = le32(bytes.data() + entry + 20);
    image.sections.push_back(section);
  }
  return true;
}

bool offset_of(const Image& image, uint32_t rva, uint32_t& offset) {
  for (const auto& section : image.sections) {
    const uint32_t size = section.virtual_size > section.raw_size ? section.virtual_size
                                                                  : section.raw_size;
    if (rva < section.virtual_address || rva >= section.virtual_address + size) continue;
    offset = section.raw_offset + (rva - section.virtual_address);
    return offset < image.bytes.size();
  }
  return false;
}

struct Entry {
  uint32_t id = 0;
  bool directory = false;
  uint32_t offset = 0;  // relative to the resource root
};

bool entries(const Image& image, uint32_t base, uint32_t relative, std::vector<Entry>& out,
             std::string& error) {
  uint32_t at = 0;
  if (!offset_of(image, base + relative, at) || at + 16 > image.bytes.size()) {
    error = "a resource directory is outside the file";
    return false;
  }
  const uint16_t named = le16(image.bytes.data() + at + 12);
  const uint16_t numbered = le16(image.bytes.data() + at + 14);
  const size_t count = size_t(named) + numbered;
  if (at + 16 + count * 8 > image.bytes.size()) {
    error = "a resource directory has a truncated entry list";
    return false;
  }
  for (size_t i = 0; i < count; ++i) {
    const uint8_t* entry = image.bytes.data() + at + 16 + i * 8;
    Entry parsed;
    parsed.id = le32(entry);
    const uint32_t child = le32(entry + 4);
    parsed.directory = (child & 0x80000000u) != 0;
    parsed.offset = child & 0x7fffffffu;
    out.push_back(parsed);
  }
  return true;
}

bool find_type(const Image& image, uint32_t type, std::vector<Entry>& out, std::string& error) {
  std::vector<Entry> root;
  if (!entries(image, image.resource_rva, 0, root, error)) return false;
  bool found = false;
  for (const auto& entry : root) {
    if (entry.id != type || !entry.directory) continue;
    found = true;
    out.clear();
    if (!entries(image, image.resource_rva, entry.offset, out, error)) return false;
  }
  if (!found) {
    error = "the executable carries no resource of type " + std::to_string(type);
    return false;
  }
  return true;
}

bool data_of(const Image& image, uint32_t directory_offset, uint32_t& rva, uint32_t& size,
             std::string& error) {
  std::vector<Entry> names;
  if (!entries(image, image.resource_rva, directory_offset, names, error)) return false;
  if (names.empty() || names.front().directory) {
    error = "a resource entry points at no data";
    return false;
  }
  uint32_t at = 0;
  if (!offset_of(image, image.resource_rva + names.front().offset, at) || at + 16 > image.bytes.size()) {
    error = "a resource data entry is outside the file";
    return false;
  }
  rva = le32(image.bytes.data() + at);
  size = le32(image.bytes.data() + at + 4);
  return true;
}

struct IcoFrame {
  int size = 0;
  std::vector<uint8_t> bytes;
};

bool read_ico(const std::string& path, std::vector<IcoFrame>& frames, std::string& error) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    error = "cannot open " + path;
    return false;
  }
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)),
                                   std::istreambuf_iterator<char>());
  if (bytes.size() < 6 || le16(bytes.data()) != 0 || le16(bytes.data() + 2) != 1) {
    error = path + " is not an ICO";
    return false;
  }
  const int count = le16(bytes.data() + 4);
  if (count <= 0 || bytes.size() < size_t(6 + count * 16)) {
    error = path + " has no frames";
    return false;
  }
  for (int i = 0; i < count; ++i) {
    const uint8_t* entry = bytes.data() + 6 + i * 16;
    IcoFrame frame;
    frame.size = entry[0] == 0 ? 256 : entry[0];
    const uint32_t size = le32(entry + 8);
    const uint32_t offset = le32(entry + 12);
    if (size == 0 || offset > bytes.size() || size > bytes.size() - offset) {
      error = path + " has a frame outside the file";
      return false;
    }
    frame.bytes.assign(bytes.begin() + offset, bytes.begin() + offset + size);
    frames.push_back(std::move(frame));
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  std::string exe;
  std::string ico;
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    if (argument == "--exe" && i + 1 < argc) exe = argv[++i];
    else if (argument == "--ico" && i + 1 < argc) ico = argv[++i];
  }
  if (exe.empty() || ico.empty()) {
    std::fprintf(stderr, "usage: nebula-ico-check --exe <Nebula.exe> --ico <app.ico>\n");
    return 2;
  }
  std::string error;
  Image image;
  std::vector<IcoFrame> frames;
  if (!load(exe, image, error) || !read_ico(ico, frames, error)) {
    std::fprintf(stderr, "nebula-ico-check: %s\n", error.c_str());
    return 1;
  }

  std::vector<Entry> groups;
  std::vector<Entry> icons;
  if (!find_type(image, 14, groups, error) || !find_type(image, 3, icons, error)) {
    std::fprintf(stderr, "nebula-ico-check: %s: %s\n", exe.c_str(), error.c_str());
    return 1;
  }
  if (groups.size() != 1 || icons.size() != frames.size()) {
    std::fprintf(stderr,
                 "nebula-ico-check: %s carries %zu group(s) and %zu image(s); the icon has %zu "
                 "frames\n",
                 exe.c_str(), groups.size(), icons.size(), frames.size());
    return 1;
  }
  // The group lists the frames in order: width, height, colour count, planes,
  // bits and the RT_ICON id each one belongs to.
  std::vector<Entry> group_names;
  if (!entries(image, image.resource_rva, groups.front().offset, group_names, error) ||
      group_names.empty() || group_names.front().directory) {
    std::fprintf(stderr, "nebula-ico-check: the group icon has no entry\n");
    return 1;
  }
  uint32_t group_rva = 0, group_size = 0;
  if (!data_of(image, groups.front().offset, group_rva, group_size, error)) {
    std::fprintf(stderr, "nebula-ico-check: %s\n", error.c_str());
    return 1;
  }
  uint32_t group_at = 0;
  if (!offset_of(image, group_rva, group_at) || group_at + group_size > image.bytes.size() ||
      group_size < 6) {
    std::fprintf(stderr, "nebula-ico-check: the group icon is outside the file\n");
    return 1;
  }
  const int declared = le16(image.bytes.data() + group_at + 4);
  if (declared != static_cast<int>(frames.size()) || group_size < 6 + size_t(declared) * 14) {
    std::fprintf(stderr, "nebula-ico-check: the group declares %d frames, the icon has %zu\n",
                 declared, frames.size());
    return 1;
  }

  // One RT_ICON resource per group entry, each matched by the id the group
  // names, and each compared with the ICO frame of the same size.
  std::map<uint32_t, Entry> images_by_id;
  for (const auto& entry : icons) images_by_id[entry.id] = entry;
  for (int i = 0; i < declared; ++i) {
    const uint8_t* item = image.bytes.data() + group_at + 6 + i * 14;
    const int width = item[0] == 0 ? 256 : item[0];
    const uint32_t id = le16(item + 12);
    auto found = images_by_id.find(id);
    if (found == images_by_id.end()) {
      std::fprintf(stderr, "nebula-ico-check: the group names image %u, which is absent\n", id);
      return 1;
    }
    uint32_t rva = 0, size = 0;
    if (!data_of(image, found->second.offset, rva, size, error)) {
      std::fprintf(stderr, "nebula-ico-check: %s\n", error.c_str());
      return 1;
    }
    uint32_t at = 0;
    if (!offset_of(image, rva, at) || at + size > image.bytes.size()) {
      std::fprintf(stderr, "nebula-ico-check: image %u is outside the file\n", id);
      return 1;
    }
    const IcoFrame* expected = nullptr;
    for (const auto& frame : frames) {
      if (frame.size == width) expected = &frame;
    }
    if (expected == nullptr || expected->bytes.size() != size ||
        std::memcmp(image.bytes.data() + at, expected->bytes.data(), size) != 0) {
      std::fprintf(stderr,
                   "nebula-ico-check: %s carries a %dpx image that is not the icon's own frame\n",
                   exe.c_str(), width);
      return 1;
    }
  }
  std::printf("nebula-ico-check: %s carries the icon: %d frame(s), byte for byte\n", exe.c_str(),
              declared);
  return 0;
}
