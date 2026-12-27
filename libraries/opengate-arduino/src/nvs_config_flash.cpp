#include "opengate/arduino/nvs_config_flash.h"

#include <nvs.h>
#include <nvs_flash.h>

#include <utility>

namespace opengate::arduino {
namespace {

constexpr char kNamespace[] = "opengate";

const char* key_of(std::size_t slot) {
  return slot == 0 ? "config0" : "config1";
}

// The namespace, open if `error` is ESP_OK.
struct Nvs {
  explicit Nvs(nvs_open_mode_t mode) : error(nvs_open(kNamespace, mode, &handle)) {
    // The Arduino core prepares the storage before setup(). If that failed, it
    // is tried again here. This call never erases anything.
    if (error == ESP_ERR_NVS_NOT_INITIALIZED && nvs_flash_init() == ESP_OK) {
      error = nvs_open(kNamespace, mode, &handle);
    }
  }
  ~Nvs() {
    if (error == ESP_OK) {
      nvs_close(handle);
    }
  }
  Nvs(const Nvs&) = delete;
  Nvs& operator=(const Nvs&) = delete;

  nvs_handle_t handle = 0;
  esp_err_t error;
};

// Only this code says that there is no namespace or no such key.
ConfigFlash::ReadResult not_read(esp_err_t error) {
  return {error == ESP_ERR_NVS_NOT_FOUND ? ConfigFlash::ReadStatus::Empty
                                         : ConfigFlash::ReadStatus::Failed,
          {}};
}

}  // namespace

ConfigFlash::ReadResult NvsConfigFlash::read(std::size_t slot) {
  const Nvs nvs(NVS_READONLY);
  if (nvs.error != ESP_OK) {
    return not_read(nvs.error);
  }
  std::size_t size = 0;
  if (const esp_err_t error = nvs_get_blob(nvs.handle, key_of(slot), nullptr, &size);
      error != ESP_OK) {
    return not_read(error);
  }
  std::string record(size, '\0');
  const esp_err_t error = nvs_get_blob(nvs.handle, key_of(slot), record.data(), &size);
  if (error == ESP_ERR_NVS_NOT_FOUND) {
    record.clear();  // it has a size, but a part of it is gone: a damaged record
  } else if (error != ESP_OK) {
    return {ReadStatus::Failed, {}};
  }
  return {ReadStatus::Stored, std::move(record)};
}

bool NvsConfigFlash::write(std::size_t slot, std::string_view record) {
  const Nvs nvs(NVS_READWRITE);
  return nvs.error == ESP_OK &&
         nvs_set_blob(nvs.handle, key_of(slot), record.data(), record.size()) == ESP_OK &&
         nvs_commit(nvs.handle) == ESP_OK;
}

bool NvsConfigFlash::erase(std::size_t slot) {
  const Nvs nvs(NVS_READWRITE);
  if (nvs.error != ESP_OK) {
    return false;
  }
  const esp_err_t result = nvs_erase_key(nvs.handle, key_of(slot));
  return result == ESP_ERR_NVS_NOT_FOUND || (result == ESP_OK && nvs_commit(nvs.handle) == ESP_OK);
}

}  // namespace opengate::arduino
