#pragma once

#include <string>

namespace ms {

// Stream keys are stored encrypted with DPAPI (only this Windows account on this PC can read them),
// as base64. An empty string stays empty.
std::string protect(const std::string &plain);
std::string unprotect(const std::string &b64);

} // namespace ms
