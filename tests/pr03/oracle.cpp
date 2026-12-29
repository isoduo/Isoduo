#include "primary.hpp"
#include <iostream>

int main() {
    const auto accepts = [](bool listed, const isoduo::FontResolution& resolved) {
        return test::primaryFamily(u"Ubuntu", listed, resolved);
    };
    const isoduo::FontResolution requested{u"Ubuntu", u"Ubuntu", true, {}};
    if (!accepts(true, requested) || accepts(false, requested) ||
        accepts(true, {u"Ubuntu", u"Segoe UI", true, {u"Ubuntu"}}) ||
        accepts(true, {u"Ubuntu", u"Ubuntu", false, {}})) {
        std::cerr << "PR03 must require a listed, available primary family and reject silent fallback\n";
        return 1;
    }
    if (accepts(true, {u"Another family", u"Ubuntu", true, {}})) {
        std::cerr << "PR03 accepted a result for a different request\n";
        return 1;
    }
    std::cout << "PR03 accepted only the matching primary family\n";
}
