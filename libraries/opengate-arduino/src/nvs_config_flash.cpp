#include "opengate/arduino/nvs_config_flash.h"

#include <nvs.h>

namespace opengate::arduino {
namespace {

constexpr char kNamespace[] = "opengate";

const char* key_of(std::size_t slot) {
  return slot == 0 ? "config0" : "config1";
}

// An open namespace; `open` is false when it does not exist yet or on an error.
struct Nvs {
  explicit Nvs(nvs_open_mode_t mode) : open(nvs_open(kNamespace, mode, &handle) == ESP_OK) {}
  ~Nvs() {
    if (open) {
      nvs_close(handle);
    }
  }
  Nvs(const Nvs&) = delete;
  Nvs& operator=(const Nvs&) = delete;

  nvs_handle_t handle = 0;
  const bool open;
};

}  // namespace

std::optional<std::string> NvsConfigFlash::read(std::size_t slot) {
  const Nvs nvs(NVS_READONLY);
  std::size_t size = 0;
  if (!nvs.open || nvs_get_blob(nvs.handle, key_of(slot), nullptr, &size) != ESP_OK) {
    return std::nullopt;
  }
  std::string record(size, '\0');
  if (nvs_get_blob(nvs.handle, key_of(slot), record.data(), &size) != ESP_OK) {
    return std::string{};  // stored but unreadable: a damaged record
  }
  return record;
}

bool NvsConfigFlash::write(std::size_t slot, std::string_view record) {
  const Nvs nvs(NVS_READWRITE);
  return nvs.open &&
         nvs_set_blob(nvs.handle, key_of(slot), record.data(), record.size()) == ESP_OK &&
         nvs_commit(nvs.handle) == ESP_OK;
}

bool NvsConfigFlash::erase(std::size_t slot) {
  const Nvs nvs(NVS_READWRITE);
  if (!nvs.open) {
    return false;
  }
  const esp_err_t result = nvs_erase_key(nvs.handle, key_of(slot));
  return result == ESP_ERR_NVS_NOT_FOUND || (result == ESP_OK && nvs_commit(nvs.handle) == ESP_OK);
}

}  // namespace opengate::arduino
