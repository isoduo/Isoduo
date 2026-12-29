#include "isoduo/diagnostics.hpp"
#include "check.hpp"
#include <gtest/gtest.h>
#include <sstream>

namespace {
class BrokenStream : public std::streambuf {
    int_type overflow(int_type) override { throw 1; }
    int_type underflow() override { throw 2; }
};
}

TEST(Diagnostics, boundedRoundTripAndStreamFailures) {
    auto log = test::requireValue(isoduo::Diagnostics::create());
    BrokenStream broken;
    std::ostream output(&broken);
    std::istream input(&broken);
    output.exceptions(std::ios::badbit);
    input.exceptions(std::ios::badbit);
    ASSERT_FALSE(log->save(output).status != isoduo::Status::failed ||
        isoduo::Diagnostics::load(input).status != isoduo::Status::failed);
    isoduo::RenderDiagnostic observation;
    observation.severity = isoduo::DiagnosticSeverity::error;
    observation.nativeCode = -1;
    ASSERT_FALSE(!log->record(observation));
    ASSERT_FALSE(log->firstFailure() || log->recent().size() != 1 || log->recent().back().nativeCode != -1);
    for (int i = 0; i < 1000; ++i) {
        isoduo::RenderDiagnostic event;
        event.severity = isoduo::DiagnosticSeverity::error;
        event.nativeCode = i;
        ASSERT_FALSE(!(i == 0 ? log->recordFailure(event) : log->record(event)));
    }
    ASSERT_FALSE(!(log->firstFailure()->nativeCode == 0));
    ASSERT_FALSE(!(log->recent().size() == 64));
    ASSERT_FALSE(!(log->recent().front().nativeCode == 936));
    auto bounded = test::requireValue(isoduo::Diagnostics::create());
    isoduo::RenderDiagnostic large; large.nativeMessage=std::string(5000,'x');
    ASSERT_FALSE(!bounded->recordFailure(large));
    ASSERT_FALSE(bounded->firstFailure()->nativeMessage.size()>4096);
    for (auto backend : {u"OpenGL",u"Vulkan"}) {
        auto details = test::requireValue(isoduo::Diagnostics::create(1));
        isoduo::RenderDiagnostic sample; sample.backend=backend; sample.nativeMessage="line\nUTF-8: \xc3\xa9";
        sample.kind = isoduo::DiagnosticKind::usageError;
        sample.backendDetail="future-format"; sample.componentId="button\t1"; sample.operationId="op";
        sample.nativeCode=123; sample.sourceTime=std::chrono::system_clock::time_point(std::chrono::seconds(42));
        sample.receivedAt=std::chrono::system_clock::time_point(std::chrono::milliseconds(42456));
        sample.uiEnvironment=details.get();
        ASSERT_FALSE(!details->record(sample));
        std::stringstream detailStream; ASSERT_FALSE(!details->save(detailStream));
        auto detailLoaded=test::requireValue(isoduo::Diagnostics::load(detailStream));
        ASSERT_FALSE(detailLoaded.incomplete || detailLoaded.records.size()!=1);
        auto copy=detailLoaded.records[0];
        ASSERT_FALSE(copy.kind != isoduo::DiagnosticKind::usageError);
        ASSERT_FALSE(copy.receivedAt != sample.receivedAt || copy.uiEnvironment != nullptr);
        ASSERT_FALSE(copy.backend!=sample.backend || copy.nativeMessage!=sample.nativeMessage || copy.componentId!=sample.componentId || copy.operationId!=sample.operationId || copy.nativeCode!=sample.nativeCode || copy.sourceTime!=sample.sourceTime || copy.backendDetail!=sample.backendDetail || !copy.backendDetailUninterpreted);
        auto corrupted=detailStream.str(); corrupted[corrupted.find("future") == std::string::npos ? 18 : corrupted.find("future")]='X';
        std::istringstream bad(corrupted); ASSERT_FALSE(!test::requireValue(isoduo::Diagnostics::load(bad)).incomplete);
    }
    std::stringstream stream;
    ASSERT_FALSE(!log->save(stream));
    stream.exceptions(std::ios::eofbit | std::ios::failbit | std::ios::badbit);
    auto loaded = test::requireValue(isoduo::Diagnostics::load(stream));
    ASSERT_FALSE(loaded.incomplete || loaded.records.size() != 64 || !loaded.firstFailure || loaded.firstFailure->nativeCode != 0 || loaded.records.back().nativeCode != 999);
    auto bytes = stream.str(); bytes.pop_back();
    std::istringstream truncated(bytes);
    truncated.exceptions(std::ios::eofbit | std::ios::failbit | std::ios::badbit);
    auto partial = test::requireValue(isoduo::Diagnostics::load(truncated));
    ASSERT_FALSE(!partial.incomplete || partial.records.size() != 63 || !partial.firstFailure ||
        partial.firstFailure->nativeCode != 0 || partial.records.back().nativeCode != 998);
    bytes = stream.str();
    bytes[bytes.size() - 2] = bytes[bytes.size() - 2] == '0' ? '1' : '0';
    std::istringstream lateCorruption(bytes);
    auto verifiedPrefix = test::requireValue(isoduo::Diagnostics::load(lateCorruption));
    ASSERT_FALSE(!verifiedPrefix.incomplete || verifiedPrefix.records.size() != 63 || !verifiedPrefix.firstFailure ||
        verifiedPrefix.firstFailure->nativeCode != 0 || verifiedPrefix.records.back().nativeCode != 998);
}
