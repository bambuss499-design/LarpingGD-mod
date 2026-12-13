#pragma once

#include <vector>

class PlayerObject;

class GJBaseGameLayer {
public:
    struct Input {
        bool down;
        int button;
        bool player1;
    };

    PlayerObject* m_player1 = nullptr;
    PlayerObject* m_player2 = nullptr;
    std::vector<Input> inputs;

    void handleButton(bool down, int button, bool isPlayer1) {
        inputs.push_back({down, button, isPlayer1});
    }
};
