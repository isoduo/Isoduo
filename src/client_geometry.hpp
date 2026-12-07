#pragma once

namespace isoduo::detail {
// What a native window reports about the area a frame is arranged and drawn into.
struct ClientGeometry {
    int width = 0, height = 0; // drawable pixels
    float scale = 1.f;
    bool operator==(const ClientGeometry&) const = default;
};
}
