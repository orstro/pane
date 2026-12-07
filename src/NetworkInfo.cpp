#include "NetworkInfo.hpp"

#include <winsock2.h>
#include <iphlpapi.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

std::string formatIpv4(const SOCKADDR_IN* address) {
    const unsigned char* bytes = reinterpret_cast<const unsigned char*>(&address->sin_addr);
    char text[32];
    std::snprintf(text, sizeof(text), "%u.%u.%u.%u", static_cast<unsigned>(bytes[0]),
                  static_cast<unsigned>(bytes[1]), static_cast<unsigned>(bytes[2]),
                  static_cast<unsigned>(bytes[3]));
    return text;
}

}  // namespace

std::string getLocalIpAddress() {
    ULONG bufferLength = 15 * 1024;
    for (int attempt = 0; attempt < 3; ++attempt) {
        auto* addresses =
            static_cast<PIP_ADAPTER_ADDRESSES>(std::malloc(bufferLength));
        if (addresses == nullptr) {
            return "unavailable";
        }

        const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                            GAA_FLAG_SKIP_DNS_SERVER;
        const ULONG result =
            GetAdaptersAddresses(AF_INET, flags, nullptr, addresses, &bufferLength);

        if (result == ERROR_BUFFER_OVERFLOW) {
            std::free(addresses);
            continue;
        }
        if (result != NO_ERROR) {
            std::free(addresses);
            return "unavailable";
        }

        std::string fallback;
        for (PIP_ADAPTER_ADDRESSES adapter = addresses; adapter != nullptr;
             adapter = adapter->Next) {
            if (adapter->OperStatus != IfOperStatusUp) {
                continue;
            }
            for (PIP_ADAPTER_UNICAST_ADDRESS unicast = adapter->FirstUnicastAddress;
                 unicast != nullptr; unicast = unicast->Next) {
                if (unicast->Address.lpSockaddr == nullptr ||
                    unicast->Address.lpSockaddr->sa_family != AF_INET) {
                    continue;
                }
                const auto* address =
                    reinterpret_cast<const SOCKADDR_IN*>(unicast->Address.lpSockaddr);
                const std::string candidate = formatIpv4(address);
                if (candidate.rfind("127.", 0) == 0) {
                    continue;
                }
                if (candidate.rfind("169.254.", 0) == 0) {
                    if (fallback.empty()) {
                        fallback = candidate;
                    }
                    continue;
                }
                std::free(addresses);
                return candidate;
            }
        }

        if (!fallback.empty()) {
            std::free(addresses);
            return fallback;
        }
        std::free(addresses);
        break;
    }
    return "unavailable";
}
