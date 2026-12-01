// Nebula.UI without Qt: the module is here so the manifest names one file on
// every build, and it refuses every command it cannot do instead of pretending
// to open a window that this build does not carry.
//
// The Windows build compiles ui.cpp against Qt 6 instead (`NEBULA_WITH_QT=ON`),
// and the launch job asks for that explicitly, so the product never ships this
// file: a build that has no Qt says so at the first command.
#include "abi.hpp"

namespace {

class UI final : public nebula::Module {
 public:
  using Module::Module;

  static const NebulaModuleInfo& info() {
    static const NebulaDep dependencies[] = {
        {NEBULA_LIT("Nebula.Core"), NEBULA_LIT("1.0.0")},
    };
    static const NebulaModuleInfo value = {sizeof(NebulaModuleInfo),
                                          NEBULA_ABI_VERSION,
                                          NEBULA_LIT("Nebula.UI"),
                                          NEBULA_LIT("1.0.0"),
                                          NEBULA_LIT("1.0.0"),
                                          1,
                                          dependencies,
                                          1,
                                          NEBULA_LIT("Nebula.UI")};
    return value;
  }

  int32_t handle(const std::string& command, const std::string& args, std::string& out,
                 std::string& error) override {
    if (command == "selftest") {
      // The vectors are the real module's; this build has none of them, and it
      // says which build it is rather than claiming a window.
      out = "{\"module\":\"Nebula.UI\",\"abi\":" + std::to_string(NEBULA_ABI_VERSION) +
            ",\"qt\":false,\"pages\":0}";
      return NEBULA_OK;
    }
    error = "this build has no Qt 6: Nebula.UI opens no window here, and a Qt 6 build does";
    return NEBULA_E_UNSUPPORTED;
  }
};

}  // namespace

NEBULA_EXPORTS(UI)
