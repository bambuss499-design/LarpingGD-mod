#include "ToggleSetting.hpp"

#include <Geode/loader/Mod.hpp>

#include <iostream>

using namespace macroassist;

#define CHECK(condition) do { \
    if (!(condition)) { \
        std::cerr << "CHECK failed: " << #condition << " at " << __FILE__ << ':' << __LINE__ << '\n'; \
        return 1; \
    } \
} while (false)

namespace {

// Models Geometry Dash 2.2081's CCMenuItemToggler ordering: the registered
// parent callback runs before the active child's normalTouch/selectedTouch
// flips the visible state.
class CallbackBeforeVisualFlipToggler {
public:
    explicit CallbackBeforeVisualFlipToggler(bool toggled) : m_toggled(toggled) {}

    template <class Callback>
    void click(Callback&& callback) {
        callback();
        m_toggled = !m_toggled;
    }

    bool isToggled() const { return m_toggled; }

private:
    bool m_toggled;
};

} // namespace

int main() {
    auto* settings = geode::Mod::get();
    settings->clearTestSettings();
    settings->setSettingValue("test-toggle", false);

    CallbackBeforeVisualFlipToggler toggle(false);
    bool callbackSawState = true;
    bool requestedValue = false;
    bool saveFailed = true;

    toggle.click([&] {
        callbackSawState = toggle.isToggled();
        auto result = toggleAndSaveBoolSetting(*settings, "test-toggle");
        requestedValue = result.first;
        saveFailed = result.second.isErr();
    });

    CHECK(!callbackSawState);                 // callback sees pre-click state
    CHECK(requestedValue);                     // stored state is flipped
    CHECK(!saveFailed);
    CHECK(toggle.isToggled());                 // native child flips after callback
    CHECK(settings->getSettingValue<bool>("test-toggle"));
    CHECK(settings->getSavedBool("test-toggle"));
    CHECK(settings->saveCount() == 1);

    toggle.click([&] {
        callbackSawState = toggle.isToggled();
        auto result = toggleAndSaveBoolSetting(*settings, "test-toggle");
        requestedValue = result.first;
        saveFailed = result.second.isErr();
    });

    CHECK(callbackSawState);                   // OFF click also sees old ON state
    CHECK(!requestedValue);
    CHECK(!saveFailed);
    CHECK(!toggle.isToggled());
    CHECK(!settings->getSettingValue<bool>("test-toggle"));
    CHECK(!settings->getSavedBool("test-toggle"));
    CHECK(settings->saveCount() == 2);

    std::cout << "Toggle setting callback-order tests passed\n";
    return 0;
}
