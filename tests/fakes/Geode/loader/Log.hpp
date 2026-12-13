#pragma once

namespace geode::log {

template <class... Args>
inline void info(const char*, Args&&...) {}

} // namespace geode::log
