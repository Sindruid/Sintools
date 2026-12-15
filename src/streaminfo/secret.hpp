#pragma once

#include <string>

namespace si {

// The sign-in is stored encrypted with DPAPI (only this Windows account on this PC can read it),
// as base64. An empty string stays empty.
std::string protect(const std::string &plain);
std::string unprotect(const std::string &b64);

} // namespace si
