#include "isoduo/diagnostics.hpp"
#include "check.hpp"
#include <cstdlib>
#include <sstream>

namespace {
class BrokenStream : public std::streambuf {
    int_type overflow(int_type) override { throw 1; }
    int_type underflow() override { throw 2; }
};
}

int main() {
    auto log = test::requireValue(isoduo::Diagnostics::create());
    BrokenStream broken;
    std::ostream output(&broken);
    std::istream input(&broken);
    output.exceptions(std::ios::badbit);
    input.exceptions(std::ios::badbit);
    if (log->save(output).status != isoduo::Status::failed ||
        isoduo::Diagnostics::load(input).status != isoduo::Status::failed) return EXIT_FAILURE;
    isoduo::RenderDiagnostic observation;
    observation.severity = isoduo::DiagnosticSeverity::error;
    observation.nativeCode = -1;
    if (!log->record(observation)) return EXIT_FAILURE;
    if (log->firstFailure() || log->recent().size() != 1 || log->recent().back().nativeCode != -1) return EXIT_FAILURE;
    for (int i = 0; i < 1000; ++i) {
        isoduo::RenderDiagnostic event;
        event.severity = isoduo::DiagnosticSeverity::error;
        event.nativeCode = i;
        if (!(i == 0 ? log->recordFailure(event) : log->record(event))) return EXIT_FAILURE;
    }
    if (!(log->firstFailure()->nativeCode == 0)) return EXIT_FAILURE;
    if (!(log->recent().size() == 64)) return EXIT_FAILURE;
    if (!(log->recent().front().nativeCode == 936)) return EXIT_FAILURE;
    auto bounded = test::requireValue(isoduo::Diagnostics::create());
    isoduo::RenderDiagnostic large; large.nativeMessage=std::string(5000,'x');
    if (!bounded->recordFailure(large)) return EXIT_FAILURE;
    if (bounded->firstFailure()->nativeMessage.size()>4096) return EXIT_FAILURE;
    for (auto backend : {u"OpenGL",u"Vulkan"}) {
        auto details = test::requireValue(isoduo::Diagnostics::create(1));
        isoduo::RenderDiagnostic sample; sample.backend=backend; sample.nativeMessage="line\nUTF-8: \xc3\xa9";
        sample.kind = isoduo::DiagnosticKind::usageError;
        sample.backendDetail="future-format"; sample.componentId="button\t1"; sample.operationId="op";
        sample.nativeCode=123; sample.sourceTime=std::chrono::system_clock::time_point(std::chrono::seconds(42));
        sample.receivedAt=std::chrono::system_clock::time_point(std::chrono::milliseconds(42456));
        sample.uiEnvironment=details.get();
        if (!details->record(sample)) return EXIT_FAILURE;
        std::stringstream detailStream; if (!details->save(detailStream)) return EXIT_FAILURE;
        auto detailLoaded=test::requireValue(isoduo::Diagnostics::load(detailStream));
        if (detailLoaded.incomplete || detailLoaded.records.size()!=1) return EXIT_FAILURE;
        auto copy=detailLoaded.records[0];
        if (copy.kind != isoduo::DiagnosticKind::usageError) return EXIT_FAILURE;
        if (copy.receivedAt != sample.receivedAt || copy.uiEnvironment != nullptr) return EXIT_FAILURE;
        if (copy.backend!=sample.backend || copy.nativeMessage!=sample.nativeMessage || copy.componentId!=sample.componentId || copy.operationId!=sample.operationId || copy.nativeCode!=sample.nativeCode || copy.sourceTime!=sample.sourceTime || copy.backendDetail!=sample.backendDetail || !copy.backendDetailUninterpreted) return EXIT_FAILURE;
        auto corrupted=detailStream.str(); corrupted[corrupted.find("future") == std::string::npos ? 18 : corrupted.find("future")]='X';
        std::istringstream bad(corrupted); if (!test::requireValue(isoduo::Diagnostics::load(bad)).incomplete) return EXIT_FAILURE;
    }
    std::stringstream stream;
    if (!log->save(stream)) return EXIT_FAILURE;
    stream.exceptions(std::ios::eofbit | std::ios::failbit | std::ios::badbit);
    auto loaded = test::requireValue(isoduo::Diagnostics::load(stream));
    if (loaded.incomplete || loaded.records.size() != 64 || !loaded.firstFailure || loaded.firstFailure->nativeCode != 0 || loaded.records.back().nativeCode != 999) return EXIT_FAILURE;
    auto bytes = stream.str(); bytes.pop_back();
    std::istringstream truncated(bytes);
    truncated.exceptions(std::ios::eofbit | std::ios::failbit | std::ios::badbit);
    auto partial = test::requireValue(isoduo::Diagnostics::load(truncated));
    if (!partial.incomplete || partial.records.size() != 63 || !partial.firstFailure ||
        partial.firstFailure->nativeCode != 0 || partial.records.back().nativeCode != 998) return EXIT_FAILURE;
    bytes = stream.str();
    bytes[bytes.size() - 2] = bytes[bytes.size() - 2] == '0' ? '1' : '0';
    std::istringstream lateCorruption(bytes);
    auto verifiedPrefix = test::requireValue(isoduo::Diagnostics::load(lateCorruption));
    if (!verifiedPrefix.incomplete || verifiedPrefix.records.size() != 63 || !verifiedPrefix.firstFailure ||
        verifiedPrefix.firstFailure->nativeCode != 0 || verifiedPrefix.records.back().nativeCode != 998)
        return EXIT_FAILURE;
}
