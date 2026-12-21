// Text checks shared by configuration and wire-message validation.
#ifndef OPENGATE_TEXT_H
#define OPENGATE_TEXT_H

#include <string_view>

namespace opengate {

// Well-formed UTF-8: no overlong forms, no surrogates, nothing above U+10FFFF.
bool is_valid_utf8(std::string_view text);

// Valid UTF-8 without control characters (U+0000-U+001F, U+007F-U+009F).
bool is_printable_utf8(std::string_view text);

// Only the ASCII characters 0x20 (space) to 0x7E.
bool is_printable_ascii(std::string_view text);

// Dotted-quad IPv4 address: four decimal numbers 0-255 without leading zeros.
bool is_ipv4_address(std::string_view text);

// DNS host name: dot-separated labels of 1-63 ASCII letters, digits or
// hyphens, no label starting or ending with a hyphen, at most 253 characters.
bool is_hostname(std::string_view text);

}  // namespace opengate

#endif  // OPENGATE_TEXT_H
