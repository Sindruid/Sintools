// What Sintools tells the shared chat engine (account.hpp's Provider): its Twitch and Kick
// sign-ins, and the Twitch channel's badges through Helix with the sign-in.
#pragma once

#include <string>

namespace ov {

std::string sintools_provider(const std::string &what, const std::string &args);

} // namespace ov
