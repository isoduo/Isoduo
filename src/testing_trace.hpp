#pragma once
#include <isoduo/testing.hpp>

namespace isoduo::detail {
inline bool applicationTraceValue(unsigned value) noexcept {
    return value >= firstTraceAliasValue && value - firstTraceAliasValue < traceAliasCount;
}

inline bool knownTraceFixture(unsigned fixture) noexcept {
    return fixture <= static_cast<unsigned>(TraceFixtureKind::editor) || applicationTraceValue(fixture);
}

inline bool knownTraceToken(unsigned token) noexcept {
    return token <= static_cast<unsigned>(TraceToken::clock) || applicationTraceValue(token);
}

// Whether a journal entry's numbers name values of this build's trace enumerations.
inline bool knownTraceValues(unsigned event, unsigned token, unsigned status) noexcept {
    return event <= static_cast<unsigned>(TraceEventKind::frameDelivered) &&
           knownTraceToken(token) &&
           status <= static_cast<unsigned>(Status::rendererFailed);
}

inline bool knownTraceValues(TraceEventKind event, TraceToken token, Status status) noexcept {
    return knownTraceValues(static_cast<unsigned>(event), static_cast<unsigned>(token), static_cast<unsigned>(status));
}
}
