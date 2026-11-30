// nebula-manifest: writes manifest.json for the module set that was just built.
//
// The manifest is not hand written, because a hand written digest is a digest
// that stops matching the moment a module is rebuilt. This tool reads the
// template the repository carries (name, version, dependencies, required), hashes
// the built files, and refuses to write a manifest that the bootstrapper would
// then refuse:
//
//   * a module whose file is missing or empty,
//   * a module that depends on something the manifest does not carry,
//   * two modules with the same name,
//   * a module that needs a newer core than this build,
//   * a digest that does not re-read as itself.
#include "hash.hpp"
#include "text.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct ModuleSpec {
  std::string name;
  std::string file;
  std::string version;
  std::string core_min;
  std::string iface;
  bool required = false;
  std::vector<std::pair<std::string, std::string>> dependencies;
};

bool read_file(const std::string& path, std::string& out) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) return false;
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  out = buffer.str();
  return true;
}

std::string quote(const std::string& text) { return nebula::json_quote(text); }

}  // namespace

int main(int argc, char** argv) {
  std::string source;
  std::string directory;
  std::string output;
  for (int i = 1; i < argc; ++i) {
    const std::string flag = argv[i];
    const bool has_value = i + 1 < argc;
    if (flag == "--src" && has_value) source = argv[++i];
    else if (flag == "--dir" && has_value) directory = argv[++i];
    else if (flag == "--out" && has_value) output = argv[++i];
    else {
      std::cerr << "usage: nebula-manifest --src manifest.src.json --dir <module folder> "
                   "--out manifest.json\n";
      return 2;
    }
  }
  if (source.empty() || directory.empty() || output.empty()) {
    std::cerr << "nebula-manifest: --src, --dir and --out are required\n";
    return 2;
  }

  std::string body;
  if (!read_file(source, body)) {
    std::cerr << "nebula-manifest: cannot read " << source << "\n";
    return 1;
  }
  std::string error;
  const auto document = nebula::parse_json(body, &error);
  if (!document || !document->is_object()) {
    std::cerr << "nebula-manifest: " << source << " is not a JSON object: " << error << "\n";
    return 1;
  }
  const auto* modules = document->get("modules");
  if (modules == nullptr || !modules->is_array() || modules->array.empty()) {
    std::cerr << "nebula-manifest: " << source << " names no modules\n";
    return 1;
  }

  std::vector<ModuleSpec> specs;
  for (const auto& value : modules->array) {
    ModuleSpec spec;
    spec.name = value.string_or("name");
    spec.file = value.string_or("file");
    spec.version = value.string_or("version");
    spec.core_min = value.string_or("coreMin", NEBULA_CORE_VERSION);
    spec.iface = value.string_or("iface", spec.name);
    spec.required = value.bool_or("required", false);
    if (spec.name.empty() || spec.file.empty()) {
      std::cerr << "nebula-manifest: a module has no name or no file\n";
      return 1;
    }
    if (spec.file.find('/') != std::string::npos || spec.file.find('\\') != std::string::npos) {
      std::cerr << "nebula-manifest: " << spec.file << " is not a plain file name\n";
      return 1;
    }
    const auto* dependencies = value.get("dependencies");
    if (dependencies != nullptr && dependencies->is_array()) {
      for (const auto& dependency : dependencies->array) {
        spec.dependencies.emplace_back(dependency.string_or("name"),
                                       dependency.string_or("minVersion", "1.0.0"));
      }
    }
    specs.push_back(std::move(spec));
  }

  std::map<std::string, const ModuleSpec*> by_name;
  for (const ModuleSpec& spec : specs) {
    if (by_name.find(spec.name) != by_name.end()) {
      std::cerr << "nebula-manifest: " << spec.name << " appears twice\n";
      return 1;
    }
    by_name[spec.name] = &spec;
    if (!nebula::version_at_least(NEBULA_CORE_VERSION, spec.core_min)) {
      std::cerr << "nebula-manifest: " << spec.name << " needs core " << spec.core_min
                << ", this build is " << NEBULA_CORE_VERSION << "\n";
      return 1;
    }
    for (const auto& dependency : spec.dependencies) {
      if (by_name.find(dependency.first) == by_name.end()) {
        // Dependencies are checked after every name is known, below; collect
        // nothing here, the pass below is the authoritative one.
      }
    }
  }
  for (const ModuleSpec& spec : specs) {
    for (const auto& dependency : spec.dependencies) {
      if (by_name.find(dependency.first) == by_name.end()) {
        std::cerr << "nebula-manifest: " << spec.name << " needs " << dependency.first
                  << ", which the manifest does not carry\n";
        return 1;
      }
    }
  }

  std::string json = "{\n  \"schema\": 1,\n  \"product\": \"Nebula\",\n  \"coreVersion\": ";
  json += quote(NEBULA_CORE_VERSION) + ",\n  \"modules\": [\n";
  bool first = true;
  for (const ModuleSpec& spec : specs) {
    const std::filesystem::path path = std::filesystem::path(directory) / spec.file;
    std::error_code filesystem_error;
    const auto size = std::filesystem::file_size(path, filesystem_error);
    if (filesystem_error) {
      std::cerr << "nebula-manifest: " << path.string() << " was not built\n";
      return 1;
    }
    if (size == 0) {
      std::cerr << "nebula-manifest: " << path.string() << " is empty\n";
      return 1;
    }
    const std::string digest = nebula::sha256_hex_file(path.string());
    if (!nebula::is_hex_digest(digest)) {
      std::cerr << "nebula-manifest: " << path.string() << " cannot be hashed\n";
      return 1;
    }
    // The digest is read back from the file a second time, through a different
    // call, because a manifest is the one document that must not be wrong.
    if (!nebula::constant_time_equal(digest, nebula::sha256_hex_file(path.string()))) {
      std::cerr << "nebula-manifest: " << path.string() << " changed while it was hashed\n";
      return 1;
    }

    if (!first) json += ",\n";
    first = false;
    json += "    {\n      \"name\": " + quote(spec.name) + ",\n";
    json += "      \"file\": " + quote(spec.file) + ",\n";
    json += "      \"version\": " + quote(spec.version) + ",\n";
    json += "      \"sha256\": " + quote(digest) + ",\n";
    json += "      \"bytes\": " + std::to_string(size) + ",\n";
    json += "      \"required\": ";
    json += spec.required ? "true" : "false";
    json += ",\n      \"coreMin\": " + quote(spec.core_min) + ",\n";
    json += "      \"iface\": " + quote(spec.iface) + ",\n      \"dependencies\": [";
    bool first_dependency = true;
    for (const auto& dependency : spec.dependencies) {
      if (!first_dependency) json += ", ";
      first_dependency = false;
      json += "{\"name\": " + quote(dependency.first) + ", \"minVersion\": " +
              quote(dependency.second) + "}";
    }
    json += "]\n    }";
    std::cout << spec.file << ": " << digest << " (" << size << " bytes)\n";
  }
  json += "\n  ]\n}\n";

  std::ofstream stream(output, std::ios::binary | std::ios::trunc);
  if (!stream) {
    std::cerr << "nebula-manifest: cannot write " << output << "\n";
    return 1;
  }
  stream << json;
  stream.close();
  if (!stream) {
    std::cerr << "nebula-manifest: " << output << " was not written\n";
    return 1;
  }
  std::cout << "nebula-manifest: wrote " << output << " for " << specs.size() << " modules\n";
  return 0;
}
