// C++ side of the module ABI: a string view, a sink, a host wrapper, and the
// one export macro every module uses.
//
// Nothing in this header allocates across a boundary. A module builds its
// answer in its own std::string and hands it to a Sink, which the caller owns.
#ifndef NEBULA_ABI_HPP
#define NEBULA_ABI_HPP

#include "abi.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>

#define NEBULA_LIT(lit) NebulaStr{ (lit), static_cast<uint32_t>(sizeof(lit) - 1) }

namespace nebula {

inline std::string_view view(NebulaStr s) noexcept {
  if (s.data == nullptr || s.size == 0) return {};
  return std::string_view(s.data, s.size);
}

inline NebulaStr ref(std::string_view s) noexcept {
  NebulaStr out{};
  out.data = s.empty() ? "" : s.data();
  out.size = static_cast<uint32_t>(s.size());
  return out;
}

// The bytes of an answer, accumulated by the caller.
class Sink {
 public:
  Sink() = default;
  explicit Sink(NebulaSink fn, void* user = nullptr) : fn_(fn), user_(user) {}

  static void NEBULA_CALL callback(void* user, const char* data, uint32_t size) {
    auto* self = static_cast<Sink*>(user);
    if (self != nullptr && data != nullptr && size != 0) self->value_.append(data, size);
  }

  // The argument a module passes to its own NebulaSink-shaped helpers.
  NebulaSink function() const { return fn_ == nullptr ? &Sink::callback : fn_; }
  void* user() const { return fn_ == nullptr ? const_cast<Sink*>(this) : user_; }

  void append(std::string_view bytes) { value_.append(bytes.data(), bytes.size()); }
  const std::string& value() const { return value_; }
  std::string take() { return std::move(value_); }

 private:
  NebulaSink fn_ = nullptr;
  void* user_ = nullptr;
  std::string value_;
};

// The host a module was created with. Every call checks the pointer first: a
// module that is handed a broken host refuses to start instead of crashing.
class Host {
 public:
  Host() = default;
  explicit Host(const NebulaHost* host) : host_(host) {}

  const NebulaHost* raw() const { return host_; }
  bool valid() const {
    if (host_ == nullptr) return false;
    if (host_->struct_size < sizeof(NebulaHost)) return false;
    if (host_->abi_version != NEBULA_ABI_VERSION) return false;
    return host_->log && host_->emit && host_->subscribe && host_->unsubscribe && host_->post &&
           host_->cancel && host_->cancelled && host_->query && host_->path && host_->setting &&
           host_->available && host_->call;
  }

  std::string_view core_version() const {
    return host_ == nullptr ? std::string_view{} : view(host_->core_version);
  }

  void log(int level, std::string_view text) const {
    if (host_ != nullptr && host_->log) host_->log(host_->impl, level, ref(text));
  }
  void debug(std::string_view text) const { log(NEBULA_LOG_DEBUG, text); }
  void info(std::string_view text) const { log(NEBULA_LOG_INFO, text); }
  void warn(std::string_view text) const { log(NEBULA_LOG_WARN, text); }
  void error(std::string_view text) const { log(NEBULA_LOG_ERROR, text); }

  void emit(std::string_view name, std::string_view json) const {
    if (host_ != nullptr && host_->emit) host_->emit(host_->impl, ref(name), ref(json));
  }
  void* subscribe(std::string_view name, NebulaEventFn fn, void* user) const {
    if (host_ == nullptr || !host_->subscribe) return nullptr;
    return host_->subscribe(host_->impl, ref(name), fn, user);
  }
  void unsubscribe(void* subscription) const {
    if (host_ != nullptr && host_->unsubscribe) host_->unsubscribe(host_->impl, subscription);
  }
  void* post(std::string_view name, NebulaTaskFn fn, void* user) const {
    if (host_ == nullptr || !host_->post) return nullptr;
    return host_->post(host_->impl, ref(name), fn, user);
  }
  void cancel(void* task) const {
    if (host_ != nullptr && host_->cancel) host_->cancel(host_->impl, task);
  }
  bool cancelled(void* task) const {
    return host_ != nullptr && host_->cancelled && host_->cancelled(host_->impl, task) != 0;
  }
  void* query(std::string_view module, std::string_view iface, uint32_t version) const {
    if (host_ == nullptr || !host_->query) return nullptr;
    return host_->query(host_->impl, ref(module), ref(iface), version);
  }
  std::string path(std::string_view which) const {
    if (host_ == nullptr || !host_->path) return {};
    return std::string(view(host_->path(host_->impl, ref(which))));
  }
  bool setting(std::string_view key, std::string& out) const {
    if (host_ == nullptr || !host_->setting) return false;
    Sink sink;
    if (host_->setting(host_->impl, ref(key), &Sink::callback, &sink) != NEBULA_OK) return false;
    out = sink.take();
    return true;
  }
  bool available(std::string_view module) const {
    return host_ != nullptr && host_->available && host_->available(host_->impl, ref(module)) != 0;
  }
  // Runs one command on another loaded module. The answer is accumulated in
  // `answer`; the status is the other module's own.
  int32_t call(std::string_view module, std::string_view command, std::string_view args,
               std::string& answer) const {
    if (host_ == nullptr || !host_->call) return NEBULA_E_NOT_FOUND;
    Sink sink;
    const int32_t status = host_->call(host_->impl, ref(module), ref(command), ref(args),
                                      &Sink::callback, &sink);
    answer = sink.take();
    return status;
  }

 private:
  const NebulaHost* host_ = nullptr;
};

// A module: one command entry point, one virtual handler.
//
// dispatch() is the only frame that touches the ABI: it catches every
// exception, logs it, and turns it into NEBULA_E_INTERNAL, so an exception
// never unwinds into another module's stack.
class Module {
 public:
  explicit Module(Host host) : host_(std::move(host)) {}
  virtual ~Module() = default;

  Module(const Module&) = delete;
  Module& operator=(const Module&) = delete;

  const Host& host() const { return host_; }

  // Runs one command. `out` receives the answer, `error` the sentence the
  // caller shows when the status is not NEBULA_OK.
  virtual int32_t handle(const std::string& command, const std::string& args, std::string& out,
                         std::string& error) = 0;

  // Called once, on the creating thread, before the launcher accepts commands.
  virtual void start() {}

  int32_t dispatch(std::string_view command, std::string_view args, NebulaSink sink, void* user) noexcept {
    std::string out;
    std::string error;
    int32_t status = NEBULA_E_INTERNAL;
    try {
      status = handle(std::string(command), std::string(args), out, error);
    } catch (const std::bad_alloc&) {
      status = NEBULA_E_INTERNAL;
      error = "out of memory";
    } catch (const std::exception& e) {
      status = NEBULA_E_INTERNAL;
      error = e.what();
    } catch (...) {
      status = NEBULA_E_INTERNAL;
      error = "unknown exception";
    }
    if (status != NEBULA_OK && !error.empty()) {
      host_.error(std::string("command ") + std::string(command) + " failed: " + error);
    }
    if (sink != nullptr) {
      if (status == NEBULA_OK) {
        if (!out.empty()) sink(user, out.data(), static_cast<uint32_t>(out.size()));
      } else {
        const std::string payload = "{\"error\":\"" + json_escape(error) + "\"}";
        sink(user, payload.data(), static_cast<uint32_t>(payload.size()));
      }
    }
    return status;
  }

  static int32_t NEBULA_CALL trampoline(void* instance, NebulaStr command, NebulaStr args,
                                        NebulaSink out, void* user) {
    if (instance == nullptr) return NEBULA_E_ARGUMENT;
    return static_cast<Module*>(instance)->dispatch(view(command), view(args), out, user);
  }

  static std::string json_escape(std::string_view raw) {
    std::string out;
    out.reserve(raw.size() + 8);
    for (unsigned char c : raw) {
      switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
          if (c < 0x20) {
            static const char* kHex = "0123456789abcdef";
            out += "\\u00";
            out += kHex[(c >> 4) & 0xF];
            out += kHex[c & 0xF];
          } else {
            out += static_cast<char>(c);
          }
      }
    }
    return out;
  }

 private:
  Host host_;
};

template <class Type>
int32_t create_module(const NebulaHost* host, void** instance, NebulaSink error) {
  if (host == nullptr || instance == nullptr) return NEBULA_E_ARGUMENT;
  *instance = nullptr;
  const Host wrapped(host);
  if (!wrapped.valid()) {
    if (error != nullptr) {
      const char text[] = "the host is incomplete";
      error(nullptr, text, static_cast<uint32_t>(sizeof(text) - 1));
    }
    return NEBULA_E_ARGUMENT;
  }
  const NebulaModuleInfo* info = &Type::info();
  if (info->abi_version != NEBULA_ABI_VERSION ||
      info->struct_size != static_cast<uint32_t>(sizeof(NebulaModuleInfo))) {
    if (error != nullptr) {
      const char text[] = "the module was built against another ABI";
      error(nullptr, text, static_cast<uint32_t>(sizeof(text) - 1));
    }
    return NEBULA_E_UNSUPPORTED;
  }
  Type* module = new (std::nothrow) Type(wrapped);
  if (module == nullptr) return NEBULA_E_INTERNAL;
  try {
    module->start();
  } catch (...) {
    delete module;
    return NEBULA_E_INTERNAL;
  }
  *instance = module;
  return NEBULA_OK;
}

inline int32_t get_module(void* instance, const NebulaModule** out) {
  if (instance == nullptr || out == nullptr) return NEBULA_E_ARGUMENT;
  static NebulaModule descriptor = {
      sizeof(NebulaModule), 1u, &Module::trampoline,
  };
  *out = &descriptor;
  return NEBULA_OK;
}

}  // namespace nebula

// The five exports. A module writes one line:
//   NEBULA_EXPORTS(MyModule)
#define NEBULA_EXPORTS(Type)                                                              \
  extern "C" NEBULA_EXPORT uint32_t NEBULA_CALL nebula_module_abi(void) {                  \
    return NEBULA_ABI_VERSION;                                                             \
  }                                                                                        \
  extern "C" NEBULA_EXPORT const NebulaModuleInfo* NEBULA_CALL nebula_module_info(void) {   \
    return &Type::info();                                                                  \
  }                                                                                        \
  extern "C" NEBULA_EXPORT int32_t NEBULA_CALL nebula_module_create(const NebulaHost* host,  \
                                                                    void** instance,        \
                                                                    NebulaSink error) {     \
    return nebula::create_module<Type>(host, instance, error);                              \
  }                                                                                        \
  extern "C" NEBULA_EXPORT int32_t NEBULA_CALL nebula_module_get(void* instance,            \
                                                                  const NebulaModule** out) { \
    return nebula::get_module(instance, out);                                               \
  }                                                                                        \
  extern "C" NEBULA_EXPORT void NEBULA_CALL nebula_module_destroy(void* instance) {          \
    delete static_cast<Type*>(instance);                                                    \
  }

#endif  // NEBULA_ABI_HPP
