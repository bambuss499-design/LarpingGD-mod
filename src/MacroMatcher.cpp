#include "Macro.hpp"

#include <algorithm>
#include <cmath>

namespace macroassist {

double estimateMacroOffsetForPercent(const Macro& macro, double percent) {
    if (macro.events.empty() || !std::isfinite(percent)) return 0.0;

    double duration = 0.0;
    for (const auto& event : macro.events) {
        const double eventTime = macro.timeOf(event);
        if (std::isfinite(eventTime)) duration = std::max(duration, eventTime);
    }
    const double clampedPercent = std::clamp(percent, 0.0, 100.0);
    return duration * clampedPercent / 100.0;
}

// ---------- matcher ----------

void MacroMatcher::setMacro(const Macro* macro) {
    m_macro = macro;
    m_consumed.assign(macro ? macro->events.size() : 0, 0);
}

void MacroMatcher::resetAttempt() {
    std::fill(m_consumed.begin(), m_consumed.end(), 0);
}

void MacroMatcher::onTimeRewind(double now) {
    if (!m_macro) return;
    for (size_t i = 0; i < m_macro->events.size(); ++i) {
        if (m_macro->timeOf(m_macro->events[i]) > now) m_consumed[i] = 0;
    }
}

int MacroMatcher::findPress(
    double userTime, int button, bool player2, double tolerance,
    double earliestMacroTime
) const {
    if (!m_macro) return -1;
    int best = -1;
    double bestDiff = tolerance;
    for (size_t i = 0; i < m_macro->events.size(); ++i) {
        const MacroEvent& event = m_macro->events[i];
        double eventTime = m_macro->timeOf(event);
        if (eventTime > userTime + tolerance) break; // events are sorted by time
        if (eventTime + 1e-9 < earliestMacroTime) continue;
        if (m_consumed[i] || !event.down) continue;
        if (event.button != button || event.player2 != player2) continue;
        double diff = std::abs(eventTime - userTime);
        if (diff <= bestDiff) {
            bestDiff = diff;
            best = static_cast<int>(i);
        }
    }
    return best;
}

int MacroMatcher::findReleaseAfter(int pressIndex) const {
    if (!m_macro || pressIndex < 0 || pressIndex >= static_cast<int>(m_macro->events.size())) return -1;
    const MacroEvent& press = m_macro->events[pressIndex];
    for (size_t i = static_cast<size_t>(pressIndex) + 1; i < m_macro->events.size(); ++i) {
        const MacroEvent& event = m_macro->events[i];
        if (event.down) continue;
        if (event.button == press.button && event.player2 == press.player2) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void MacroMatcher::consume(int eventIndex) {
    if (eventIndex >= 0 && eventIndex < static_cast<int>(m_consumed.size())) {
        m_consumed[eventIndex] = 1;
    }
}

bool MacroMatcher::isConsumed(int eventIndex) const {
    if (eventIndex < 0 || eventIndex >= static_cast<int>(m_consumed.size())) return false;
    return m_consumed[eventIndex] != 0;
}


} // namespace macroassist
