#pragma once

#include <string>
#include <type_traits>
#include <unordered_map>

namespace geode {

class Mod {
public:
    static Mod* get() {
        static Mod mod;
        return &mod;
    }

    template <class T>
    T getSettingValue(const char* key) const {
        const std::string name(key);
        if constexpr (std::is_same_v<T, bool>) {
            auto it = m_bools.find(name);
            if (it != m_bools.end()) return it->second;
            return name == "enabled";
        } else if constexpr (std::is_same_v<T, float>) {
            auto it = m_floats.find(name);
            if (it != m_floats.end()) return it->second;
            return name == "tolerance" ? 1.0f : 0.0f;
        }
    }

    template <class T>
    void setSettingValue(const char* key, T value) {
        const std::string name(key);
        if constexpr (std::is_same_v<T, bool>) {
            m_bools[name] = value;
        } else if constexpr (std::is_same_v<T, float>) {
            m_floats[name] = value;
        }
    }

    void clearTestSettings() {
        m_bools.clear();
        m_floats.clear();
    }

private:
    std::unordered_map<std::string, bool> m_bools;
    std::unordered_map<std::string, float> m_floats;
};

} // namespace geode
