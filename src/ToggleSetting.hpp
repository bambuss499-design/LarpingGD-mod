#pragma once

#include <utility>

namespace macroassist {

// CCMenuItemToggler dispatches its parent's callback before changing its own
// selected state. Derive the next value from the authoritative stored setting,
// not from the widget's transient isToggled() value.
template <class Settings>
auto toggleAndSaveBoolSetting(Settings& settings, const char* key) {
    const bool nextValue = !settings.template getSettingValue<bool>(key);
    settings.template setSettingValue<bool>(key, nextValue);
    auto saveResult = settings.saveData();
    return std::pair{nextValue, std::move(saveResult)};
}

} // namespace macroassist
