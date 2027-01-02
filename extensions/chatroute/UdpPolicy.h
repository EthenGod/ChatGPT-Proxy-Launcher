// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <string>
#include <string_view>

namespace route {
inline std::string UdpToken(std::wstring_view key) {
    std::string token;
    for (auto ch : key) token.push_back(static_cast<char>(ch));
    return token;
}
// An opaque node identifier, never a file, node label, credential or command line.
inline bool ValidUdpPolicy(std::wstring_view key) {
    return key.empty() || key==L"uot1" || key==L"uot2" || (key.size()==69 &&
        (key.substr(0,5)==L"node-" || key.substr(0,5)==L"uot1-" || key.substr(0,5)==L"uot2-") &&
        key.find_first_not_of(L"0123456789abcdef",5)==key.npos);
}
}
