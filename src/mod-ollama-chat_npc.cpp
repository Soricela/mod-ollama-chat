#include "mod-ollama-chat_npc.h"
#include "mod-ollama-chat_config.h"
#include "mod-ollama-chat_querymanager.h"
#include "mod-ollama-chat_api.h"
#include "mod-ollama-chat-utilities.h"
#include "Log.h"
#include "ObjectAccessor.h"
#include "Creature.h"
#include "World.h"
#include "Player.h"
#include "Chat.h"
#include <future>
#include <algorithm>
#include <cctype>
#include <thread>
#include <chrono>

static bool HandleNpcDialogueChatImpl(Player* player, uint32_t type, std::string& msg)
{
    if (!g_Enable || !g_NpcDialogue_Enable)
        return false;

    if (type != CHAT_MSG_SAY)
        return false;

    std::string trimmed = msg;
    size_t first = trimmed.find_first_not_of(" \t\r\n");
    if (first != std::string::npos)
        trimmed = trimmed.substr(first);
    else
        trimmed.clear();

    std::string lowerTrim = trimmed;
    std::transform(lowerTrim.begin(), lowerTrim.end(), lowerTrim.begin(), [](unsigned char c){ return std::tolower(c); });
    std::string lowerPrefix = g_NpcDialogue_TriggerPrefix;
    std::transform(lowerPrefix.begin(), lowerPrefix.end(), lowerPrefix.begin(), [](unsigned char c){ return std::tolower(c); });

    bool explicitPrefix = lowerTrim.rfind(lowerPrefix, 0) == 0;
    std::string userInput;

    if (explicitPrefix)
    {
        userInput = trimmed.substr(g_NpcDialogue_TriggerPrefix.size());
        size_t su = userInput.find_first_not_of(" \t\r\n");
        if (su != std::string::npos)
            userInput = userInput.substr(su);
        else
            userInput.clear();
    }
    else if (g_NpcDialogue_TargetedSay)
    {
        userInput = trimmed;
    }
    else
    {
        return false;
    }

    if (userInput.empty()) {
        if (explicitPrefix) {
            player->SendSystemMessage("Por favor escribe un mensaje tras el prefijo de NPC.");
            return true;
        }
        return false;
    }

    ObjectGuid targetGuid = player->GetTarget();
    if (targetGuid.IsEmpty()) {
        if (explicitPrefix) {
            player->SendSystemMessage("No hay ningún NPC seleccionado.");
            return true;
        }
        return false;
    }

    Creature* creature = ObjectAccessor::GetCreatureOrPetOrVehicle(*player, targetGuid);
    if (!creature) {
        if (explicitPrefix) {
            player->SendSystemMessage("Objetivo no válido.");
            return true;
        }
        return false;
    }

    if (creature->IsPet() || creature->isDead()) {
        if (explicitPrefix) {
            player->SendSystemMessage("No puedes hablar con esa unidad.");
            return true;
        }
        return false;
    }

    if (g_NpcDialogue_BlacklistSet.find(creature->GetEntry()) != g_NpcDialogue_BlacklistSet.end()) {
        if (explicitPrefix) {
            player->SendSystemMessage("Este NPC no acepta diálogos.");
            return true;
        }
        return false;
    }

    if (g_NpcDialogue_FriendlyOnly && creature->IsHostileTo(player)) {
        if (explicitPrefix) {
            player->SendSystemMessage("El NPC está hostil.");
            return true;
        }
        return false;
    }

    if (creature->GetDistance(player) > g_NpcDialogue_MaxDistance) {
        if (explicitPrefix) {
            player->SendSystemMessage("Demasiado lejos del NPC.");
            return true;
        }
        return false;
    }

    if (explicitPrefix)
        LOG_INFO("server.loading", "[OllamaChat][NPC Dialogue] Trigger detected");
    else
        LOG_INFO("server.loading", "[OllamaChat][NPC Dialogue] Targeted SAY detected");

    LOG_INFO("server.loading", "[OllamaChat][NPC Dialogue] Valid target");

    uint64_t playerRaw = player->GetGUID().GetRawValue();
    uint32_t rem = NpcGetRemainingCooldown(playerRaw);
    if (rem > 0) {
        player->SendSystemMessage(SafeFormat("Espera %u segundos antes de volver a preguntar.", rem));
        return true;
    }

    uint64_t creatureRaw = creature->GetGUID().GetRawValue();
    if (!NpcTryReservePending(playerRaw, creatureRaw)) {
        player->SendSystemMessage("Tienes una petición pendiente.");
        return true;
    }

    std::string sanitizedInput = SanitizeUTF8(userInput);
    if (sanitizedInput.size() > g_NpcDialogue_MaxInputCharacters)
        sanitizedInput.resize(g_NpcDialogue_MaxInputCharacters);

    std::string prompt = SafeFormat("Player: {}\nNPC ({}): Respond briefly.", player->GetName(), creature->GetName());
    prompt += "\nUser: ";
    prompt += sanitizedInput;

    LOG_INFO("server.loading", "[OllamaChat][NPC Dialogue] Submitting query");

    auto fut = SubmitQuery(prompt);
    LOG_INFO("server.loading", "[OllamaChat][NPC Dialogue] Response queued");

    std::thread([playerGuid = playerRaw, creatureGuid = creatureRaw, fut = std::move(fut)]() mutable {
        std::string response;
        try {
            using namespace std::chrono_literals;
            if (g_NpcDialogue_TimeoutSeconds > 0) {
                if (fut.wait_for(std::chrono::seconds(g_NpcDialogue_TimeoutSeconds)) == std::future_status::timeout) {
                    EnqueueNpcResponseComplete(playerGuid, creatureGuid, std::string(), false, true, "La petición al servicio LLM ha expirado.");
                    return;
                }
            }
            response = fut.get();
        } catch (...) {
            EnqueueNpcResponseComplete(playerGuid, creatureGuid, std::string(), false, true, "Error al procesar la petición.");
            return;
        }

        response = SanitizeUTF8(response);
        if (response.size() > g_NpcDialogue_MaxResponseCharacters)
            response = response.substr(0, g_NpcDialogue_MaxResponseCharacters);

        EnqueueNpcResponseComplete(playerGuid, creatureGuid, std::move(response), true, false, "");
    }).detach();

    return true;
}

NpcDialogueHandler::NpcDialogueHandler() : PlayerScript("NpcDialogueHandler") {}

bool NpcDialogueHandler::OnPlayerCanUseChat(Player* /*player*/, uint32_t /*type*/, uint32_t /*lang*/, std::string& /*msg*/)
{
    // NPC dialogue is handled directly by PlayerBotChatHandler to ensure it intercepts chat before normal bot processing.
    return true;
}

bool HandleNpcDialogueChat(Player* player, uint32_t type, std::string& msg)
{
    return HandleNpcDialogueChatImpl(player, type, msg);
}
