#pragma once
#include "system.hpp"
#include <winsvc.h>

namespace ubl::win {
// Keep control delivery separate from the service state observed by the SCM.
inline void wait_legacy_stop(auto query, auto stop, auto before_deadline, auto pause) {
    bool requested = false;
    for (;;) {
        const auto state = query();
        if (state == SERVICE_STOPPED) return;
        if (!before_deadline()) throw std::runtime_error("旧服务停止超时");
        if (!requested && state != SERVICE_START_PENDING && state != SERVICE_STOP_PENDING) {
            const auto err = stop();
            // The worker can exit and break the control pipe before SCM
            // publishes STOPPED. Query again without sending another stop.
            switch (err) {
            case ERROR_SUCCESS:
            case ERROR_BROKEN_PIPE:
            case ERROR_SERVICE_NOT_ACTIVE:
            case ERROR_SERVICE_REQUEST_TIMEOUT:
                requested = true;
                break;
            case ERROR_SERVICE_CANNOT_ACCEPT_CTRL:
                break; // A transition prevented delivery. Check the next state.
            default:
                fail("无法停止旧服务", err);
            }
        }
        pause();
    }
}
}
