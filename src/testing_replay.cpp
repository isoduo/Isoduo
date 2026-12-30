#include "testing_trace.hpp"
#include <algorithm>
#include <charconv>

namespace isoduo {
namespace {

constexpr std::size_t maxTraceBytes = 4096;

bool readNumber(std::string_view& line, unsigned& value) noexcept {
    const auto separator = line.find(' ');
    const auto field = line.substr(0, separator);
    if (field.empty() || (field.size() > 1 && field.front() == '0')) return false;
    const auto end = field.data() + field.size();
    const auto result = std::from_chars(field.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end) return false;
    line = separator == line.npos ? std::string_view{} : line.substr(separator + 1);
    return separator == line.npos || !line.empty();
}

std::string_view readLine(std::string_view& input) noexcept {
    const auto newline = input.find('\n');
    if (newline == input.npos) return {};
    auto line = input.substr(0, newline);
    input.remove_prefix(newline + 1);
    if (line.ends_with('\r')) line.remove_suffix(1);
    return line;
}

bool request(TraceEventKind event) noexcept {
    return event == TraceEventKind::setValue || event == TraceEventKind::invoke ||
           event == TraceEventKind::keyDown || event == TraceEventKind::keyUp || event == TraceEventKind::frame;
}

bool observation(TraceEventKind event) noexcept {
    return event == TraceEventKind::result || event == TraceEventKind::service || event == TraceEventKind::frameDelivered;
}

bool applicationAlias(TraceToken token) noexcept {
    return detail::applicationTraceValue(static_cast<unsigned>(token));
}

// An application decides what its aliases mean, so only Isoduo's tokens are tied to events.
bool validService(TraceToken token, Status status) noexcept {
    if (applicationAlias(token)) return true;
    return (token == TraceToken::clipboardText && status == Status::ok) ||
           (token == TraceToken::save && (status == Status::ok || status == Status::invalidValue));
}

bool validStep(const TraceReplayObservation& record) noexcept {
    const auto [event, token] = record.step;
    if ((record.first || record.second) && event != TraceEventKind::click && event != TraceEventKind::checkpoint)
        return false;
    if (request(event) && record.status != Status::ok) return false;

    const bool timeline = event == TraceEventKind::advance || event == TraceEventKind::frame ||
                          event == TraceEventKind::frameDelivered;
    if (applicationAlias(token) && !timeline) return event != TraceEventKind::service || validService(token, record.status);

    switch (event) {
    case TraceEventKind::result: return true;
    case TraceEventKind::setValue: return token == TraceToken::syntheticDraft || token == TraceToken::blank;
    case TraceEventKind::invoke: return token == TraceToken::save;
    case TraceEventKind::service: return validService(token, record.status);
    case TraceEventKind::checkpoint: return token == TraceToken::save || token == TraceToken::dialog;
    case TraceEventKind::click: return token == TraceToken::editor;
    case TraceEventKind::text: return token == TraceToken::committedText;
    case TraceEventKind::keyDown:
    case TraceEventKind::keyUp: return token == TraceToken::pasteShortcut;
    case TraceEventKind::advance:
    case TraceEventKind::frame:
    case TraceEventKind::frameDelivered: return token == TraceToken::clock;
    }
    return false;
}

bool validOrder(std::span<const TraceReplayObservation> records) noexcept {
    const TraceReplayObservation* pending = nullptr;
    for (const auto& record : records) {
        const auto event = record.step.event;
        if (event == TraceEventKind::result) {
            if (!pending || pending->step.token != record.step.token) return false;
            pending = nullptr;
        } else if (event == TraceEventKind::service) {
            if (!pending ||
                !(applicationAlias(record.step.token) || applicationAlias(pending->step.token) ||
                  (pending->step.event == TraceEventKind::invoke && record.step.token == TraceToken::save) ||
                  (pending->step.event == TraceEventKind::keyDown && record.step.token == TraceToken::clipboardText)))
                return false;
        } else if (event == TraceEventKind::frameDelivered) {
            if (!pending || pending->step.event != TraceEventKind::frame) return false;
        } else {
            if (pending) return false;
            if (request(event)) pending = &record;
        }
    }
    return !pending;
}

} // namespace

bool TraceReplayContext::observe(TraceReplayObservation actual) noexcept {
    if (result_.status != TraceReplayStatus::matched) return false;
    if (observations_.empty() || observations_.front() != actual) {
        result_.status = TraceReplayStatus::diverged;
        if (!observations_.empty()) result_.expected = observations_.front();
        // Keep diagnostics inside the same enum and clock bounds as the journal.
        if (detail::knownTraceValues(actual.step.event, actual.step.token, actual.status) &&
            actual.tick.count() >= 0 && actual.tick <= TestingTrace::maxTime)
            result_.actual = actual;
        return false;
    }
    observations_ = observations_.subspan(1);
    ++result_.sequence;
    return true;
}

std::optional<Status> TraceReplayContext::service(TraceToken token, std::chrono::milliseconds tick) noexcept {
    Status status = Status::notSupported;
    if (!observations_.empty() && observations_.front().step == TraceReplayStep{TraceEventKind::service, token})
        status = observations_.front().status;
    if (!observe({{TraceEventKind::service, token}, tick, status})) return std::nullopt;
    return status;
}

struct TraceReplayExecution {
    static TraceReplayResult run(std::span<const TraceReplayObservation> records, const TraceReplayDriver& drive,
                                 TraceReplayResult& result) {
        while (result.sequence < records.size()) {
            const auto& command = records[result.sequence];
            std::size_t next = result.sequence + 1;
            while (next < records.size() && observation(records[next].step.event)) ++next;
            if (request(command.step.event)) ++result.sequence;
            TraceReplayContext context(records.subspan(result.sequence, next - result.sequence), result);
            drive(command.step, command.tick, context);
            if (result.status != TraceReplayStatus::matched) return result;
            if (result.sequence != next)
                return {TraceReplayStatus::diverged, result.sequence, records[result.sequence]};
        }
        return result;
    }
};

TraceReplayResult replayTrace(std::string_view encoded, TraceReplayConfig config,
                              const std::function<TraceReplayDriver()>& create) noexcept {
    using namespace std::chrono;
    if (encoded.size() > maxTraceBytes) return {TraceReplayStatus::malformed};
    auto header = readLine(encoded);
    constexpr std::string_view magic = "isoduo-trace ";
    if (!header.starts_with(magic)) return {TraceReplayStatus::malformed};
    header.remove_prefix(magic.size());
    unsigned version = 0;
    unsigned fixture = 0;
    if (!readNumber(header, version)) return {TraceReplayStatus::malformed};
    if (version != 1) return {TraceReplayStatus::unsupportedVersion};
    if (!readNumber(header, fixture) || !header.empty()) return {TraceReplayStatus::malformed};
    if (!detail::knownTraceFixture(fixture)) return {TraceReplayStatus::unavailableInput};

    std::array<TraceReplayObservation, TestingTrace::capacity> records{};
    std::size_t count = 0;
    milliseconds tick{0};
    bool unavailable = false;
    while (true) {
        auto line = readLine(encoded);
        if (line == "end complete" && encoded.empty()) break;
        if (line.empty() || count == records.size()) return {TraceReplayStatus::malformed, count};
        std::array<unsigned, 7> fields{};
        for (auto& field : fields) {
            if (!readNumber(line, field)) return {TraceReplayStatus::malformed, count};
        }
        const auto [index, time, eventNumber, tokenNumber, statusNumber, first, second] = fields;
        if (!line.empty() || index != count || milliseconds(time) > TestingTrace::maxTime ||
            eventNumber > static_cast<unsigned>(TraceEventKind::frameDelivered) ||
            statusNumber > static_cast<unsigned>(Status::rendererFailed) || first > 1 || second > 1)
            return {TraceReplayStatus::malformed, count};
        const auto event = static_cast<TraceEventKind>(eventNumber);
        const auto token = static_cast<TraceToken>(tokenNumber);
        const auto status = static_cast<Status>(statusNumber);
        const auto timePoint = milliseconds(time);
        if (event == TraceEventKind::advance && status == Status::ok && timePoint >= tick) tick = timePoint;
        if (timePoint != tick) return {TraceReplayStatus::malformed, count};
        const TraceReplayObservation record{{event, token}, tick, status, first != 0, second != 0};
        if (token == TraceToken::unavailable || !detail::knownTraceToken(tokenNumber) || (event == TraceEventKind::advance && status != Status::ok))
            unavailable = true;
        else if (!validStep(record))
            return {TraceReplayStatus::malformed, count};
        records[count++] = record;
    }
    const auto observations = std::span(records).first(count);
    if (unavailable) return {TraceReplayStatus::unavailableInput};
    if (!validOrder(observations)) return {TraceReplayStatus::malformed};
    if (fixture != static_cast<unsigned>(config.fixture) || !create) return {TraceReplayStatus::incompatibleSetup};
    for (std::size_t index = 0; index < count; ++index) {
        const auto token = observations[index].step.token;
        if (applicationAlias(token) &&
            std::ranges::none_of(config.steps, [token](const TraceReplayStep& step) { return step.token == token; }))
            return {TraceReplayStatus::unavailableInput, index};
    }
    if (count != config.steps.size()) return {TraceReplayStatus::incompatibleSetup};
    for (std::size_t index = 0; index < count; ++index) {
        if (observations[index].step != config.steps[index]) return {TraceReplayStatus::incompatibleSetup, index};
    }

    TraceReplayResult result{TraceReplayStatus::incompatibleSetup};
    try {
        const auto driver = create();
        if (!driver) return result;
        result.status = TraceReplayStatus::matched;
        return TraceReplayExecution::run(observations, driver, result);
    } catch (...) {
        if (result.status == TraceReplayStatus::matched) {
            result.status = TraceReplayStatus::diverged;
            if (result.sequence < count) result.expected = records[result.sequence];
        }
        return result;
    }
}

} // namespace isoduo
