// The Configuration tab's view of the settings (REQ-ESP32-COMMON §4.2,
// REQ-NODE-CONFIGURATION §2.2).
//
// Stored secrets never leave the node: the browser learns only that one is
// saved. When it submits the form, a secret that is absent or null means
// "unchanged", and merge_submitted_config() puts the stored value back before
// the normal validation runs.
#ifndef OPENGATE_CONFIG_FORM_H
#define OPENGATE_CONFIG_FORM_H

#include <string_view>
#include <vector>

#include "opengate/config.h"
#include "opengate/json.h"

namespace opengate {

enum class FieldKind {
  ReadOnly,
  Text,
  Password,
  Integer,
  Byte,       // integer 0-255, decimal or 0x hex in the form
  Boolean,
  BitOrder,
  Gpio,
  GpioList,
  TextList,   // one per line
  Brokers,    // rows of host and port
  WifiList,   // rows of ssid and password
};

struct ConfigField {
  const char* name;     // schema field name
  const char* group;    // heading in the form
  const char* label;
  FieldKind kind;
  bool secret;
  // JSON text of the value applied when the field is missing, or nullptr when
  // the installer must supply one.
  const char* default_json;
  const char* sample;   // help text; never applied, sent or stored by itself
  const char* help;
  // JSON text the form starts with when nothing is stored. Unlike a default it
  // counts only once the installer saves the form.
  const char* prefill_json = nullptr;
};

const char* field_kind_name(FieldKind kind);

// Every setting of an ESP32 role, in form order.
std::vector<ConfigField> esp32_config_fields(Role role);

// The field descriptions as JSON for the page.
Json config_fields_to_json(Role role);

// The stored settings without any secret. `values` holds the non-secret ones;
// a Wi-Fi row carries `password_saved` in place of its password, and
// `secrets_saved` names the other secrets that are stored.
Json config_public_view(const Json& stored, Role role);

// A submitted form made complete with the stored secrets. A Wi-Fi password is
// matched by SSID, never by position. What is still missing is left out, so
// that validation reports it. `submitted` must be an object.
Json merge_submitted_config(const Json& submitted, const Json& stored, Role role);

}  // namespace opengate

#endif  // OPENGATE_CONFIG_FORM_H
