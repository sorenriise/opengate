// The web interface's own files, compiled into the firmware. Nothing is loaded
// from anywhere else (REQ-ESP32-COMMON §4.2).
#ifndef OPENGATE_WEB_PAGE_H
#define OPENGATE_WEB_PAGE_H

#include <string_view>

namespace opengate {

std::string_view web_page_html();
std::string_view web_page_css();
std::string_view web_page_js();

}  // namespace opengate

#endif  // OPENGATE_WEB_PAGE_H
