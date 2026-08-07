#pragma once

#include "ScriptMgr.h"
#include "Player.h"

bool HandleNpcDialogueChat(Player* player, uint32_t type, std::string& msg);

class NpcDialogueHandler : public PlayerScript
{
public:
    NpcDialogueHandler();

    bool OnPlayerCanUseChat(Player* player, uint32_t type, uint32_t lang, std::string& msg) override;
};
