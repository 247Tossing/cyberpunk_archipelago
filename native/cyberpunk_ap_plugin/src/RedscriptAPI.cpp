#include "RedscriptAPI.hpp"

#include <cstdint>
#include <cstdio>
#include <exception>
#include <string>

#include <RED4ext/Scripting/Functions.hpp>
#include <RED4ext/Scripting/Utils.hpp>

#include "APBridge.hpp"

namespace
{
RED4ext::v1::PluginHandle g_pluginHandle{0};
const RED4ext::v1::Sdk* g_sdk{nullptr};

std::string FromCString(const RED4ext::CString& value)
{
    const char* text = value.c_str();
    const uint32_t length = value.Length();
    if (!text || length == 0)
    {
        return {};
    }
    return std::string(text, length);
}

void LogNativeException(const char* functionName, const char* what)
{
    if (g_sdk && g_sdk->logger && g_sdk->logger->Error)
    {
        char buffer[512];
        std::snprintf(buffer,
                      sizeof(buffer),
                      "CyberpunkArchipelago: exception in %s: %s",
                      functionName ? functionName : "unknown",
                      what ? what : "unknown error");
        g_sdk->logger->Error(g_pluginHandle, buffer);
    }
}

void APInitialize(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    RED4ext::CString server;
    RED4ext::CString game;
    RED4ext::CString slot;
    RED4ext::CString password;
    RED4ext::GetParameter(aFrame, &server);
    RED4ext::GetParameter(aFrame, &game);
    RED4ext::GetParameter(aFrame, &slot);
    RED4ext::GetParameter(aFrame, &password);
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().Initialize(
                FromCString(server),
                FromCString(game),
                FromCString(slot),
                FromCString(password));
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_Initialize", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_Initialize", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APConnect(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().Connect();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_Connect", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_Connect", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APProcessConnectionAttempt(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, int64_t)
{
    aFrame->code++;

    try
    {
        CyberpunkArchipelago::APBridge::Get().ProcessConnectionAttempt();
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_ProcessConnectionAttempt", ex.what());
    }
    catch (...)
    {
        LogNativeException("AP_ProcessConnectionAttempt", "unknown exception");
    }
}

void APDisconnect(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, int64_t)
{
    aFrame->code++;

    try
    {
        CyberpunkArchipelago::APBridge::Get().Shutdown();
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_Disconnect", ex.what());
    }
    catch (...)
    {
        LogNativeException("AP_Disconnect", "unknown exception");
    }
}

void APIsConnected(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().IsConnected();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_IsConnected", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_IsConnected", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetConnectionStatus(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int32_t* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetConnectionStatus();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetConnectionStatus", ex.what());
        if (aOut)
        {
            *aOut = 0;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetConnectionStatus", "unknown exception");
        if (aOut)
        {
            *aOut = 0;
        }
    }
}

void APGetLastConnectionError(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            RED4ext::CString result(CyberpunkArchipelago::APBridge::Get().GetLastConnectionError().c_str());
            *aOut = result;
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetLastConnectionError", ex.what());
        if (aOut)
        {
            RED4ext::CString empty("");
            *aOut = empty;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetLastConnectionError", "unknown exception");
        if (aOut)
        {
            RED4ext::CString empty("");
            *aOut = empty;
        }
    }
}

void APSendLocationCheck(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    int64_t locationId = -1;
    RED4ext::GetParameter(aFrame, &locationId);
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().SendLocationCheck(locationId);
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_SendLocationCheck", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_SendLocationCheck", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APSendDeathLink(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    RED4ext::CString cause;
    RED4ext::GetParameter(aFrame, &cause);
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().SendDeathLink(FromCString(cause));
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_SendDeathLink", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_SendDeathLink", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APSendBreathLink(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    RED4ext::CString cause;
    RED4ext::GetParameter(aFrame, &cause);
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().SendBreathLink(FromCString(cause));
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_SendBreathLink", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_SendBreathLink", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APSay(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    RED4ext::CString text;
    RED4ext::GetParameter(aFrame, &text);
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().SendSay(FromCString(text));
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_Say", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_Say", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APStoryComplete(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().StoryComplete();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_StoryComplete", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_StoryComplete", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APIsDeathLinkPending(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().IsDeathLinkPending();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_IsDeathLinkPending", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_IsDeathLinkPending", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APIsBreathLinkPending(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().IsBreathLinkPending();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_IsBreathLinkPending", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_IsBreathLinkPending", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APClearDeathLink(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, int64_t)
{
    aFrame->code++;

    try
    {
        CyberpunkArchipelago::APBridge::Get().ClearDeathLink();
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_ClearDeathLink", ex.what());
    }
    catch (...)
    {
        LogNativeException("AP_ClearDeathLink", "unknown exception");
    }
}

void APClearBreathLink(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, int64_t)
{
    aFrame->code++;

    try
    {
        CyberpunkArchipelago::APBridge::Get().ClearBreathLink();
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_ClearBreathLink", ex.what());
    }
    catch (...)
    {
        LogNativeException("AP_ClearBreathLink", "unknown exception");
    }
}

void APPollItemQueue(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int64_t* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        int64_t itemId = -1;
        if (aOut && CyberpunkArchipelago::APBridge::Get().PollReceivedItemId(itemId))
        {
            *aOut = itemId;
            return;
        }
        if (aOut)
        {
            *aOut = -1;
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_PollItemQueue", ex.what());
        if (aOut)
        {
            *aOut = -1;
        }
    }
    catch (...)
    {
        LogNativeException("AP_PollItemQueue", "unknown exception");
        if (aOut)
        {
            *aOut = -1;
        }
    }
}

void APPollChatMessage(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().PollChatMessage();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_PollChatMessage", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_PollChatMessage", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetPolledChatMessageJson(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            RED4ext::CString result(CyberpunkArchipelago::APBridge::Get().GetPolledChatMessageJson().c_str());
            *aOut = result;
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetPolledChatMessageJson", ex.what());
        if (aOut)
        {
            RED4ext::CString empty("");
            *aOut = empty;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetPolledChatMessageJson", "unknown exception");
        if (aOut)
        {
            RED4ext::CString empty("");
            *aOut = empty;
        }
    }
}

void APGetPolledItemNotifySender(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            RED4ext::CString result(CyberpunkArchipelago::APBridge::Get().GetPolledItemNotifySender().c_str());
            *aOut = result;
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetPolledItemNotifySender", ex.what());
        if (aOut)
        {
            RED4ext::CString empty("");
            *aOut = empty;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetPolledItemNotifySender", "unknown exception");
        if (aOut)
        {
            RED4ext::CString empty("");
            *aOut = empty;
        }
    }
}

void APGetPolledItemNotifyDisplayName(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            RED4ext::CString result(CyberpunkArchipelago::APBridge::Get().GetPolledItemNotifyDisplayName().c_str());
            *aOut = result;
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetPolledItemNotifyDisplayName", ex.what());
        if (aOut)
        {
            RED4ext::CString empty("");
            *aOut = empty;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetPolledItemNotifyDisplayName", "unknown exception");
        if (aOut)
        {
            RED4ext::CString empty("");
            *aOut = empty;
        }
    }
}

void APGetPolledItemNetworkIndex(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int32_t* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetPolledItemNetworkIndex();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetPolledItemNetworkIndex", ex.what());
        if (aOut)
        {
            *aOut = -1;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetPolledItemNetworkIndex", "unknown exception");
        if (aOut)
        {
            *aOut = -1;
        }
    }
}

void APGetPolledItemShouldNotify(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetPolledItemShouldNotify();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetPolledItemShouldNotify", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetPolledItemShouldNotify", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetRestrictByMajorDistrict(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetRestrictByMajorDistrict();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetRestrictByMajorDistrict", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetRestrictByMajorDistrict", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetRestrictBySubDistrict(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetRestrictBySubDistrict();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetRestrictBySubDistrict", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetRestrictBySubDistrict", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetDistrictTokenGatedMajorMask(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int32_t* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetDistrictTokenGatedMajorMask();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetDistrictTokenGatedMajorMask", ex.what());
        if (aOut)
        {
            *aOut = 0;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetDistrictTokenGatedMajorMask", "unknown exception");
        if (aOut)
        {
            *aOut = 0;
        }
    }
}

void APGetWeaponRestrictionType(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int32_t* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetWeaponRestrictionType();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetWeaponRestrictionType", ex.what());
        if (aOut)
        {
            *aOut = 0;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetWeaponRestrictionType", "unknown exception");
        if (aOut)
        {
            *aOut = 0;
        }
    }
}

void APGetWeaponRestrictPistol(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetWeaponRestrictPistol();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetWeaponRestrictPistol", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetWeaponRestrictPistol", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetWeaponRestrictMelee(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetWeaponRestrictMelee();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetWeaponRestrictMelee", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetWeaponRestrictMelee", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetWeaponRestrictRifle(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetWeaponRestrictRifle();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetWeaponRestrictRifle", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetWeaponRestrictRifle", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetWeaponRestrictSniper(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetWeaponRestrictSniper();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetWeaponRestrictSniper", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetWeaponRestrictSniper", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetWeaponRestrictLmg(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetWeaponRestrictLmg();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetWeaponRestrictLmg", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetWeaponRestrictLmg", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetWeaponRestrictShotgun(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetWeaponRestrictShotgun();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetWeaponRestrictShotgun", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetWeaponRestrictShotgun", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetWeaponRestrictSmg(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetWeaponRestrictSmg();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetWeaponRestrictSmg", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetWeaponRestrictSmg", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetVendorSanityEnabled(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetVendorSanityEnabled();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetVendorSanityEnabled", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetVendorSanityEnabled", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetVendorSanityStockLine(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            RED4ext::CString result(CyberpunkArchipelago::APBridge::Get().GetVendorSanityStockLine().c_str());
            *aOut = result;
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetVendorSanityStockLine", ex.what());
        if (aOut)
        {
            RED4ext::CString empty("");
            *aOut = empty;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetVendorSanityStockLine", "unknown exception");
        if (aOut)
        {
            RED4ext::CString empty("");
            *aOut = empty;
        }
    }
}

void APGetDeathLinkEnabled(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetDeathLinkEnabled();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetDeathLinkEnabled", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetDeathLinkEnabled", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetBreathLinkEnabled(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetBreathLinkEnabled();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetBreathLinkEnabled", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetBreathLinkEnabled", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APPollCheckedLocation(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int64_t* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        int64_t locationId = -1;
        if (aOut && CyberpunkArchipelago::APBridge::Get().PollCheckedLocationId(locationId))
        {
            *aOut = locationId;
            return;
        }
        if (aOut)
        {
            *aOut = -1;
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_PollCheckedLocation", ex.what());
        if (aOut)
        {
            *aOut = -1;
        }
    }
    catch (...)
    {
        LogNativeException("AP_PollCheckedLocation", "unknown exception");
        if (aOut)
        {
            *aOut = -1;
        }
    }
}

void APGetCompletionGoal(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int32_t* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetCompletionGoal();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetCompletionGoal", ex.what());
        if (aOut)
        {
            *aOut = 0;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetCompletionGoal", "unknown exception");
        if (aOut)
        {
            *aOut = 0;
        }
    }
}

void APGetIncludePhantomLibertyDlc(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, bool* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetIncludePhantomLibertyDlc();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetIncludePhantomLibertyDlc", ex.what());
        if (aOut)
        {
            *aOut = false;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetIncludePhantomLibertyDlc", "unknown exception");
        if (aOut)
        {
            *aOut = false;
        }
    }
}

void APGetSessionIdentityHash(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int32_t* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetSessionIdentityHash();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetSessionIdentityHash", ex.what());
        if (aOut)
        {
            *aOut = 0;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetSessionIdentityHash", "unknown exception");
        if (aOut)
        {
            *aOut = 0;
        }
    }
}

void APGetItemClearSequence(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int32_t* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetItemClearSequence();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetItemClearSequence", ex.what());
        if (aOut)
        {
            *aOut = 0;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetItemClearSequence", "unknown exception");
        if (aOut)
        {
            *aOut = 0;
        }
    }
}

void APGetSlotDataRevision(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, int32_t* aOut, int64_t)
{
    aFrame->code++;

    try
    {
        if (aOut)
        {
            *aOut = CyberpunkArchipelago::APBridge::Get().GetSlotDataRevision();
        }
    }
    catch (const std::exception& ex)
    {
        LogNativeException("AP_GetSlotDataRevision", ex.what());
        if (aOut)
        {
            *aOut = 0;
        }
    }
    catch (...)
    {
        LogNativeException("AP_GetSlotDataRevision", "unknown exception");
        if (aOut)
        {
            *aOut = 0;
        }
    }
}

template <typename TFunc>
void RegisterNative(RED4ext::CRTTISystem* rtti, const char* fullName, const char* shortName, TFunc fn)
{
    if (!rtti)
    {
        return;
    }

    auto func = RED4ext::CGlobalFunction::Create(fullName, shortName, fn);
    if (!func)
    {
        if (g_sdk && g_sdk->logger && g_sdk->logger->Error)
        {
            char buffer[256];
            std::snprintf(buffer,
                          sizeof(buffer),
                          "CyberpunkArchipelago: failed to create native function %s",
                          fullName ? fullName : "(null)");
            g_sdk->logger->Error(g_pluginHandle, buffer);
        }
        return;
    }

    RED4ext::CBaseFunction::Flags flags = {};
    flags.isNative = true;
    flags.isStatic = true;
    func->flags = flags;
    rtti->RegisterFunction(func);
}

void RegisterTypes()
{
    // Nothing to register up-front; functions are added in PostRegisterTypes once RTTI is ready.
}

void PostRegisterTypes()
{
    auto rtti = RED4ext::CRTTISystem::Get();

    if (!rtti)
    {
        return;
    }

    RegisterNative(rtti, "Archipelago.AP_Initialize", "AP_Initialize", &APInitialize);
    RegisterNative(rtti, "Archipelago.AP_Connect", "AP_Connect", &APConnect);
    RegisterNative(rtti, "Archipelago.AP_ProcessConnectionAttempt", "AP_ProcessConnectionAttempt", &APProcessConnectionAttempt);
    RegisterNative(rtti, "Archipelago.AP_Disconnect", "AP_Disconnect", &APDisconnect);
    RegisterNative(rtti, "Archipelago.AP_IsConnected", "AP_IsConnected", &APIsConnected);
    RegisterNative(rtti, "Archipelago.AP_GetConnectionStatus", "AP_GetConnectionStatus", &APGetConnectionStatus);
    RegisterNative(rtti, "Archipelago.AP_GetLastConnectionError", "AP_GetLastConnectionError", &APGetLastConnectionError);
    RegisterNative(rtti, "Archipelago.AP_SendLocationCheck", "AP_SendLocationCheck", &APSendLocationCheck);
    RegisterNative(rtti, "Archipelago.AP_SendDeathLink", "AP_SendDeathLink", &APSendDeathLink);
    RegisterNative(rtti, "Archipelago.AP_SendBreathLink", "AP_SendBreathLink", &APSendBreathLink);
    RegisterNative(rtti, "Archipelago.AP_Say", "AP_Say", &APSay);
    RegisterNative(rtti, "Archipelago.AP_StoryComplete", "AP_StoryComplete", &APStoryComplete);
    RegisterNative(rtti, "Archipelago.AP_IsDeathLinkPending", "AP_IsDeathLinkPending", &APIsDeathLinkPending);
    RegisterNative(rtti, "Archipelago.AP_IsBreathLinkPending", "AP_IsBreathLinkPending", &APIsBreathLinkPending);
    RegisterNative(rtti, "Archipelago.AP_ClearDeathLink", "AP_ClearDeathLink", &APClearDeathLink);
    RegisterNative(rtti, "Archipelago.AP_ClearBreathLink", "AP_ClearBreathLink", &APClearBreathLink);
    RegisterNative(rtti, "Archipelago.AP_PollItemQueue", "AP_PollItemQueue", &APPollItemQueue);
    RegisterNative(rtti, "Archipelago.AP_PollChatMessage", "AP_PollChatMessage", &APPollChatMessage);
    RegisterNative(rtti, "Archipelago.AP_GetPolledChatMessageJson", "AP_GetPolledChatMessageJson", &APGetPolledChatMessageJson);
    RegisterNative(rtti, "Archipelago.AP_GetPolledItemNotifySender", "AP_GetPolledItemNotifySender", &APGetPolledItemNotifySender);
    RegisterNative(rtti, "Archipelago.AP_GetPolledItemNotifyDisplayName", "AP_GetPolledItemNotifyDisplayName", &APGetPolledItemNotifyDisplayName);
    RegisterNative(rtti, "Archipelago.AP_GetPolledItemNetworkIndex", "AP_GetPolledItemNetworkIndex", &APGetPolledItemNetworkIndex);
    RegisterNative(rtti, "Archipelago.AP_GetPolledItemShouldNotify", "AP_GetPolledItemShouldNotify", &APGetPolledItemShouldNotify);
    RegisterNative(rtti, "Archipelago.AP_GetRestrictByMajorDistrict", "AP_GetRestrictByMajorDistrict", &APGetRestrictByMajorDistrict);
    RegisterNative(rtti, "Archipelago.AP_GetRestrictBySubDistrict", "AP_GetRestrictBySubDistrict", &APGetRestrictBySubDistrict);
    RegisterNative(rtti, "Archipelago.AP_GetDistrictTokenGatedMajorMask", "AP_GetDistrictTokenGatedMajorMask", &APGetDistrictTokenGatedMajorMask);
    RegisterNative(rtti, "Archipelago.AP_GetWeaponRestrictionType", "AP_GetWeaponRestrictionType", &APGetWeaponRestrictionType);
    RegisterNative(rtti, "Archipelago.AP_GetWeaponRestrictPistol", "AP_GetWeaponRestrictPistol", &APGetWeaponRestrictPistol);
    RegisterNative(rtti, "Archipelago.AP_GetWeaponRestrictMelee", "AP_GetWeaponRestrictMelee", &APGetWeaponRestrictMelee);
    RegisterNative(rtti, "Archipelago.AP_GetWeaponRestrictRifle", "AP_GetWeaponRestrictRifle", &APGetWeaponRestrictRifle);
    RegisterNative(rtti, "Archipelago.AP_GetWeaponRestrictSniper", "AP_GetWeaponRestrictSniper", &APGetWeaponRestrictSniper);
    RegisterNative(rtti, "Archipelago.AP_GetWeaponRestrictLmg", "AP_GetWeaponRestrictLmg", &APGetWeaponRestrictLmg);
    RegisterNative(rtti, "Archipelago.AP_GetWeaponRestrictShotgun", "AP_GetWeaponRestrictShotgun", &APGetWeaponRestrictShotgun);
    RegisterNative(rtti, "Archipelago.AP_GetWeaponRestrictSmg", "AP_GetWeaponRestrictSmg", &APGetWeaponRestrictSmg);
    RegisterNative(rtti, "Archipelago.AP_GetVendorSanityEnabled", "AP_GetVendorSanityEnabled", &APGetVendorSanityEnabled);
    RegisterNative(rtti, "Archipelago.AP_GetVendorSanityStockLine", "AP_GetVendorSanityStockLine", &APGetVendorSanityStockLine);
    RegisterNative(rtti, "Archipelago.AP_GetDeathLinkEnabled", "AP_GetDeathLinkEnabled", &APGetDeathLinkEnabled);
    RegisterNative(rtti, "Archipelago.AP_GetBreathLinkEnabled", "AP_GetBreathLinkEnabled", &APGetBreathLinkEnabled);
    RegisterNative(rtti, "Archipelago.AP_PollCheckedLocation", "AP_PollCheckedLocation", &APPollCheckedLocation);
    RegisterNative(rtti, "Archipelago.AP_GetCompletionGoal", "AP_GetCompletionGoal", &APGetCompletionGoal);
    RegisterNative(rtti, "Archipelago.AP_GetIncludePhantomLibertyDlc", "AP_GetIncludePhantomLibertyDlc", &APGetIncludePhantomLibertyDlc);
    RegisterNative(rtti, "Archipelago.AP_GetSessionIdentityHash", "AP_GetSessionIdentityHash", &APGetSessionIdentityHash);
    RegisterNative(rtti, "Archipelago.AP_GetItemClearSequence", "AP_GetItemClearSequence", &APGetItemClearSequence);
    RegisterNative(rtti, "Archipelago.AP_GetSlotDataRevision", "AP_GetSlotDataRevision", &APGetSlotDataRevision);

    if (g_sdk && g_sdk->logger)
    {
        g_sdk->logger->Info(g_pluginHandle, "CyberpunkArchipelago natives registered");
    }
}
} // namespace

namespace CyberpunkArchipelago
{
void RegisterRedscriptAPI(RED4ext::v1::PluginHandle handle, const RED4ext::v1::Sdk* sdk)
{
    g_pluginHandle = handle;
    g_sdk = sdk;

    auto rtti = RED4ext::CRTTISystem::Get();

    if (!rtti)
    {
        if (sdk && sdk->logger)
        {
            sdk->logger->Error(handle, "CyberpunkArchipelago: RTTI system unavailable on Load");
        }
        return;
    }

    rtti->AddRegisterCallback(&RegisterTypes);
    rtti->AddPostRegisterCallback(&PostRegisterTypes);

    if (sdk && sdk->logger)
    {
        sdk->logger->Info(handle, "CyberpunkArchipelago plugin loaded; awaiting RTTI registration");
    }
}
} // namespace CyberpunkArchipelago
