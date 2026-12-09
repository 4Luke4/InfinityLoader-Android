// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// status.cpp - string names for il::Status.
#include "infinityloader/status.h"

namespace il {

const char* to_string(Status status) noexcept {
    // A switch with no `default:` makes the compiler (-Wswitch) tell us when a new
    // enumerator is added without a name here.
    switch (status) {
        case Status::Ok:
            return "Ok";
        case Status::NotImplemented:
            return "NotImplemented";
        case Status::InvalidArgument:
            return "InvalidArgument";
        case Status::NotFound:
            return "NotFound";
        case Status::Ambiguous:
            return "Ambiguous";
        case Status::Unsupported:
            return "Unsupported";
        case Status::SystemError:
            return "SystemError";
        case Status::Corrupt:
            return "Corrupt";
    }
    // Reachable only for values forged via static_cast; stay total anyway.
    return "UnknownStatus";
}

}  // namespace il
