#pragma once
#include "desktop_host.hpp"

namespace test {
// Any window on a shared desktop can cover a test window. A covered host schedules no frame and no renderer retry, so a
// test waiting for its next paint never finishes. host_verify covers the covered behaviour itself.
inline void ignoreDesktopStacking(isoduo::Desktop& desktop) {
    isoduo::detail::DesktopHost::fromDesktop(desktop).coveredSource([] { return false; });
}
}
