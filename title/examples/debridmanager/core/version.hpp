// The title's version: the same string as APP_VERSION in src/app.h, because the title and the service
// ship together. title/tests checks that the two stay equal; the title's build does the same.
#pragma once

namespace dm {

inline constexpr const char *kAppName = "Debrid Manager";
inline constexpr const char *kAppVersion = "2.2.7";
inline constexpr int kProtocol = 1; // DM_PROTOCOL in src/app.h

} // namespace dm
