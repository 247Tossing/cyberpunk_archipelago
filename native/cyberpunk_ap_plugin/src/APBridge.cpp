#include "APBridge.hpp"

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <utility>

#include <json/json.h>

namespace
{
// Must comfortably exceed APCpp's wss:// -> ws:// fallback window (a few retries on wss:// before
// falling back to plaintext), so a transient SSL/websocket hiccup doesn't get shut down here before
// the fallback has a chance to succeed.
constexpr auto kConnectAttemptTimeout = std::chrono::seconds(30);
constexpr char kConnectTimeoutMessage[] = "Connection timed out. Verify host, port, and slot.";
constexpr size_t kMaxReceivedItemsQueueSize = 65536;
constexpr size_t kMaxCheckedLocationsQueueSize = 65536;
// Same cooldown as the Skyward Sword client. Keeps linked players from draining each other in a loop.
constexpr auto kBreathLinkCooldown = std::chrono::seconds(3);

std::string NormalizeSlotDataRawString(std::string rawValue)
{
    while (!rawValue.empty() && (rawValue.back() == '\n' || rawValue.back() == '\r'))
    {
        rawValue.pop_back();
    }

    if (rawValue.empty())
    {
        return rawValue;
    }

    Json::CharReaderBuilder builder;
    builder["collectComments"] = false;
    builder["allowComments"] = false;
    builder["failIfExtra"] = true;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    Json::Value parsed;
    std::string errs;
    if (reader && reader->parse(rawValue.data(), rawValue.data() + rawValue.size(), &parsed, &errs))
    {
        if (parsed.isString())
        {
            return parsed.asString();
        }
    }

    return rawValue;
}
} // namespace

namespace CyberpunkArchipelago
{
APBridge& APBridge::Get()
{
    static APBridge s_instance;
    return s_instance;
}

bool APBridge::Initialize(const std::string& serverAddress,
                          const std::string& gameName,
                          const std::string& slotName,
                          const std::string& password)
{
    if (serverAddress.empty() || gameName.empty() || slotName.empty())
    {
        return false;
    }

    std::lock_guard<std::mutex> shutdownLock(m_shutdownMutex);
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return false;
    }
    if (m_initialized && AP_IsInit())
    {
        return true;
    }

    ResetSessionDataLocked();

    AP_Init(serverAddress.c_str(), gameName.c_str(), slotName.c_str(), password.c_str());
    AP_EnableQueueItemRecvMsgs(false);
    AP_EnableLegacyMessageQueue(false);
    AP_SetItemClearCallback(&APBridge::OnItemClear);
    AP_SetItemRecvCallback(&APBridge::OnItemReceived);
    AP_SetLocationCheckedCallback(&APBridge::OnLocationChecked);
    AP_SetDeathLinkSupported(true);
    AP_SetDeathLinkRecvCallback(&APBridge::OnDeathLinkReceived);
    AP_RegisterSlotDataIntCallback("death_link", &APBridge::OnSlotDataDeathLink);
    AP_SetBreathLinkSupported(true);
    AP_SetBreathLinkRecvCallback(&APBridge::OnBreathLinkReceived);
    AP_RegisterSlotDataIntCallback("breath_link", &APBridge::OnSlotDataBreathLink);
    AP_RegisterSlotDataIntCallback("restrict_by_major_district", &APBridge::OnSlotDataRestrictByMajorDistrict);
    AP_RegisterSlotDataIntCallback("restrict_by_sub_district", &APBridge::OnSlotDataRestrictBySubDistrict);
    AP_RegisterSlotDataIntCallback("district_token_gated_major_mask", &APBridge::OnSlotDataDistrictTokenGatedMajorMask);
    AP_RegisterSlotDataIntCallback("weapon_restriction_type", &APBridge::OnSlotDataWeaponRestrictionType);
    AP_RegisterSlotDataIntCallback("weapon_restrict_pistol", &APBridge::OnSlotDataWeaponRestrictPistol);
    AP_RegisterSlotDataIntCallback("weapon_restrict_melee", &APBridge::OnSlotDataWeaponRestrictMelee);
    AP_RegisterSlotDataIntCallback("weapon_restrict_rifle", &APBridge::OnSlotDataWeaponRestrictRifle);
    AP_RegisterSlotDataIntCallback("weapon_restrict_sniper", &APBridge::OnSlotDataWeaponRestrictSniper);
    AP_RegisterSlotDataIntCallback("weapon_restrict_lmg", &APBridge::OnSlotDataWeaponRestrictLmg);
    AP_RegisterSlotDataIntCallback("weapon_restrict_shotgun", &APBridge::OnSlotDataWeaponRestrictShotgun);
    AP_RegisterSlotDataIntCallback("weapon_restrict_smg", &APBridge::OnSlotDataWeaponRestrictSmg);
    AP_RegisterSlotDataIntCallback("vendor_sanity", &APBridge::OnSlotDataVendorSanity);
    AP_RegisterSlotDataRawCallback("vendor_sanity_stock", &APBridge::OnSlotDataVendorSanityStock);
    AP_RegisterSlotDataIntCallback("completion_goal", &APBridge::OnSlotDataCompletionGoal);
    AP_RegisterSlotDataIntCallback("include_phantom_liberty_dlc", &APBridge::OnSlotDataIncludePhantomLibertyDlc);
    AP_RegisterSlotDataIntCallback("world_version", &APBridge::OnSlotDataWorldVersion);

    // AP_Init() is void and has no synchronous failure path; AP_IsInit() only
    // returns true after AP_Start() is called, so we track init state ourselves.
    m_initialized = true;
    m_started = false;
    m_connectAttemptActive = false;
    m_localConnectionError.clear();
    return true;
}

bool APBridge::Connect()
{
    std::lock_guard<std::mutex> shutdownLock(m_shutdownMutex);
    std::lock_guard<std::mutex> lock(m_mutex);
    // AP_IsInit() is only true AFTER AP_Start() has been called, so we must not
    // gate AP_Start() on AP_IsInit(). Guard only on our own m_initialized flag.
    if (!m_initialized || m_shuttingDown.load(std::memory_order_acquire))
    {
        return false;
    }

    if (!m_started)
    {
        AP_Start();
        m_started = true;
    }

    m_connectAttemptActive = true;
    m_connectAttemptStart = std::chrono::steady_clock::now();
    m_localConnectionError.clear();

    return true;
}

void APBridge::ProcessConnectionAttempt()
{
    std::string finalError;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_connectAttemptActive)
        {
            return;
        }

        const auto status = AP_GetConnectionStatus();
        if (status == AP_ConnectionStatus::Authenticated || status == AP_ConnectionStatus::ConnectionRefused)
        {
            m_connectAttemptActive = false;
            return;
        }

        const auto elapsed = std::chrono::steady_clock::now() - m_connectAttemptStart;
        if (elapsed < kConnectAttemptTimeout)
        {
            return;
        }

        const std::string lastNativeErr = AP_GetLastConnectionErrorString();
        if (!lastNativeErr.empty() && lastNativeErr.find("Success") == std::string::npos)
        {
            finalError = std::string(kConnectTimeoutMessage) + " (" + lastNativeErr + ")";
        }
        else
        {
            finalError = kConnectTimeoutMessage;
        }
    }

    ShutdownInternal(false, finalError);
}

void APBridge::Shutdown()
{
    ShutdownInternal(true);
}

void APBridge::ResetSlotDataLocked()
{
    m_deathLinkEnabled = false;
    m_breathLinkEnabled = false;
    m_restrictByMajorDistrict = false;
    m_restrictBySubDistrict = false;
    m_districtTokenGatedMajorMask = 0;
    m_weaponRestrictionType = 0;
    m_weaponRestrictPistol = false;
    m_weaponRestrictMelee = false;
    m_weaponRestrictRifle = false;
    m_weaponRestrictSniper = false;
    m_weaponRestrictLmg = false;
    m_weaponRestrictShotgun = false;
    m_weaponRestrictSmg = false;
    m_vendorSanityEnabled = false;
    m_vendorSanityStockLine.clear();
    m_completionGoal = 0;
    m_includePhantomLibertyDlc = false;
    m_worldVersion = 0;
}

void APBridge::ResetSessionDataLocked()
{
    m_deathLinkPending = false;
    m_breathLinkPending = false;
    m_lastBreathLink = {};
    ResetSlotDataLocked();
    std::queue<ReceivedItemEntry> emptyItems;
    m_receivedItems.swap(emptyItems);
    std::queue<int64_t> emptyCheckedLocations;
    m_checkedLocations.swap(emptyCheckedLocations);
    m_checkedLocationSet.clear();
    m_lastPolledNetworkIndex = -1;
    m_lastPolledShouldNotify = false;
    m_lastPolledNotifySender.clear();
    m_lastPolledNotifyDisplayName.clear();
    m_lastPolledChatMessageJson.clear();
}

void APBridge::ShutdownInternal(bool clearConnectionError, const std::string& overrideError)
{
    std::lock_guard<std::mutex> shutdownLock(m_shutdownMutex);
    bool needsApShutdown = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        needsApShutdown = m_initialized || m_started || AP_IsInit();
        m_shuttingDown.store(true, std::memory_order_release);
        m_initialized = false;
        m_started = false;
        m_connectAttemptActive = false;
    }

    if (needsApShutdown)
    {
        AP_Shutdown();
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        ResetSessionDataLocked();
        if (clearConnectionError)
        {
            m_localConnectionError.clear();
        }
        else if (!overrideError.empty())
        {
            m_localConnectionError = overrideError;
        }
        m_shuttingDown.store(false, std::memory_order_release);
    }
}

bool APBridge::IsReady() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return IsReadyLocked();
}

bool APBridge::IsReadyLocked() const
{
    return m_initialized && AP_IsInit();
}

bool APBridge::IsAuthenticatedLocked() const
{
    return m_initialized && AP_IsInit() && AP_GetConnectionStatus() == AP_ConnectionStatus::Authenticated;
}

bool APBridge::IsConnected() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_initialized && AP_GetConnectionStatus() == AP_ConnectionStatus::Authenticated;
}

int32_t APBridge::GetConnectionStatus() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized)
    {
        return 0;
    }
    return static_cast<int32_t>(AP_GetConnectionStatus());
}

std::string APBridge::GetLastConnectionError() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_localConnectionError.empty())
    {
        return m_localConnectionError;
    }
    if (!m_initialized)
    {
        return "";
    }
    if (m_connectAttemptActive && AP_GetConnectionStatus() != AP_ConnectionStatus::ConnectionRefused)
    {
        // APCpp's raw last-connection-error is updated on every websocket Error/Close event,
        // including transient ones during the wss:// -> ws:// retry/fallback sequence (IXWebSocket
        // reports these with an errno/WSA value of 0, which strerror renders as "Success" - hence
        // the confusing "Connect error: Success" message). Surfacing that here while an attempt is
        // still active makes RedScript/CET treat a mid-retry hiccup as a final failure. Genuinely
        // terminal outcomes don't need this: a refusal flips AP_GetConnectionStatus() to
        // ConnectionRefused, which ProcessConnectionAttempt() already resolves by clearing
        // m_connectAttemptActive before this is queried again; a bridge-level timeout sets
        // m_localConnectionError directly, which is returned above.
        return "";
    }
    return AP_GetLastConnectionErrorString();
}

bool APBridge::SendLocationCheck(int64_t locationId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!IsAuthenticatedLocked())
    {
        return false;
    }

    AP_SendItem(locationId);
    return true;
}

bool APBridge::SendDeathLink(const std::string& cause)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!IsAuthenticatedLocked())
    {
        std::fprintf(stderr, "CyberpunkAP: SendDeathLink rejected - bridge not authenticated\n");
        return false;
    }

    std::fprintf(stderr, "CyberpunkAP: SendDeathLink invoking APCpp (cause=\"%s\")\n", cause.c_str());
    return AP_DeathLinkSend(cause);
}

bool APBridge::SendBreathLink(const std::string& cause)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto now = std::chrono::steady_clock::now();
    if (!IsAuthenticatedLocked() || m_breathLinkPending || now - m_lastBreathLink < kBreathLinkCooldown)
    {
        return false;
    }

    if (!AP_BreathLinkSend(cause))
    {
        return false;
    }
    m_lastBreathLink = now;
    return true;
}

bool APBridge::SendSay(const std::string& text)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!IsAuthenticatedLocked())
    {
        return false;
    }

    AP_Say(text);
    return true;
}

bool APBridge::StoryComplete()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!IsAuthenticatedLocked())
    {
        return false;
    }

    AP_StoryComplete();
    return true;
}

bool APBridge::PollReceivedItemId(int64_t& outItemId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lastPolledNetworkIndex = -1;
    m_lastPolledShouldNotify = false;
    m_lastPolledNotifySender.clear();
    m_lastPolledNotifyDisplayName.clear();

    if (m_receivedItems.empty())
    {
        outItemId = -1;
        return false;
    }

    const ReceivedItemEntry entry = m_receivedItems.front();
    m_receivedItems.pop();
    outItemId = entry.itemId;
    m_lastPolledNetworkIndex = entry.networkIndex;
    m_lastPolledShouldNotify = entry.shouldNotify;
    m_lastPolledNotifySender = entry.senderName;
    m_lastPolledNotifyDisplayName = entry.itemDisplayName;
    return true;
}

bool APBridge::PollCheckedLocationId(int64_t& outLocationId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_checkedLocations.empty())
    {
        outLocationId = -1;
        return false;
    }

    outLocationId = m_checkedLocations.front();
    m_checkedLocations.pop();
    return true;
}

bool APBridge::PollChatMessage()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lastPolledChatMessageJson.clear();
    if (!IsReadyLocked())
    {
        return false;
    }

    std::string json;
    if (!AP_PollChatMessageString(json))
    {
        return false;
    }

    m_lastPolledChatMessageJson = std::move(json);
    return !m_lastPolledChatMessageJson.empty();
}

std::string APBridge::GetPolledChatMessageJson() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastPolledChatMessageJson;
}

int32_t APBridge::GetPolledItemNetworkIndex() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastPolledNetworkIndex;
}

bool APBridge::GetPolledItemShouldNotify() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastPolledShouldNotify;
}

std::string APBridge::GetPolledItemNotifySender() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastPolledNotifySender;
}

std::string APBridge::GetPolledItemNotifyDisplayName() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastPolledNotifyDisplayName;
}

bool APBridge::IsDeathLinkPending() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_deathLinkPending;
}

void APBridge::ClearDeathLink()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_deathLinkPending)
    {
        if (m_initialized && AP_IsInit())
        {
            AP_DeathLinkClear();
        }
        m_deathLinkPending = false;
    }
}

bool APBridge::GetDeathLinkEnabled() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_deathLinkEnabled;
}

bool APBridge::IsBreathLinkPending() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_breathLinkPending;
}

void APBridge::ClearBreathLink()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_breathLinkPending)
    {
        m_breathLinkPending = false;
        m_lastBreathLink = std::chrono::steady_clock::now();
    }
}

bool APBridge::GetBreathLinkEnabled() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_breathLinkEnabled;
}

bool APBridge::GetRestrictByMajorDistrict() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_restrictByMajorDistrict;
}

bool APBridge::GetRestrictBySubDistrict() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_restrictBySubDistrict;
}

int32_t APBridge::GetDistrictTokenGatedMajorMask() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_districtTokenGatedMajorMask;
}

int32_t APBridge::GetWeaponRestrictionType() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_weaponRestrictionType;
}

bool APBridge::GetWeaponRestrictPistol() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_weaponRestrictPistol;
}

bool APBridge::GetWeaponRestrictMelee() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_weaponRestrictMelee;
}

bool APBridge::GetWeaponRestrictRifle() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_weaponRestrictRifle;
}

bool APBridge::GetWeaponRestrictSniper() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_weaponRestrictSniper;
}

bool APBridge::GetWeaponRestrictLmg() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_weaponRestrictLmg;
}

bool APBridge::GetWeaponRestrictShotgun() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_weaponRestrictShotgun;
}

bool APBridge::GetWeaponRestrictSmg() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_weaponRestrictSmg;
}

bool APBridge::GetVendorSanityEnabled() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_vendorSanityEnabled;
}

std::string APBridge::GetVendorSanityStockLine() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_vendorSanityStockLine;
}

int32_t APBridge::GetCompletionGoal() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_completionGoal;
}

bool APBridge::GetIncludePhantomLibertyDlc() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_includePhantomLibertyDlc;
}

int32_t APBridge::GetSessionIdentityHash() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!IsAuthenticatedLocked())
    {
        return 0;
    }

    const std::string seedName = AP_GetSeedName();
    if (seedName.empty())
    {
        return 0;
    }

    const std::string identity =
        seedName + ":" + std::to_string(AP_GetPlayerTeam()) + ":" + std::to_string(AP_GetPlayerID());

    uint32_t hash = 2166136261u;
    for (unsigned char c : identity)
    {
        hash ^= c;
        hash *= 16777619u;
    }

    const int32_t masked = static_cast<int32_t>(hash & 0x7FFFFFFFu);
    return masked == 0 ? 1 : masked;
}

int32_t APBridge::GetItemClearSequence() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_itemClearSequence;
}

int32_t APBridge::GetSlotDataRevision() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_slotDataRevision;
}

void APBridge::OnItemClear()
{
    APBridge& bridge = APBridge::Get();
    if (bridge.m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }

    std::lock_guard<std::mutex> lock(bridge.m_mutex);
    if (bridge.m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }

    std::queue<ReceivedItemEntry> emptyItems;
    bridge.m_receivedItems.swap(emptyItems);
    std::queue<int64_t> emptyCheckedLocations;
    bridge.m_checkedLocations.swap(emptyCheckedLocations);
    bridge.m_checkedLocationSet.clear();
    bridge.m_lastPolledNetworkIndex = -1;
    bridge.m_lastPolledShouldNotify = false;
    bridge.m_lastPolledNotifySender.clear();
    bridge.m_lastPolledNotifyDisplayName.clear();
    bridge.m_lastPolledChatMessageJson.clear();
    bridge.ResetSlotDataLocked();
    ++bridge.m_itemClearSequence;
    ++bridge.m_slotDataRevision;
}

void APBridge::OnItemReceived(int64_t itemId,
                              std::string senderName,
                              std::string itemDisplayName,
                              bool notify,
                              int32_t networkIndex)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().PushItem(itemId, senderName, itemDisplayName, notify, networkIndex);
}

void APBridge::OnLocationChecked(int64_t locationId)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().PushCheckedLocation(locationId);
}

void APBridge::OnDeathLinkReceived()
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    std::fprintf(stderr, "CyberpunkAP: inbound DeathLink received - marked pending\n");
    APBridge::Get().MarkDeathLinkPending();
}

void APBridge::OnSlotDataDeathLink(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    std::fprintf(stderr, "CyberpunkAP: slot_data death_link=%d\n", value);
    APBridge::Get().SetDeathLinkEnabled(value != 0);
}

void APBridge::OnBreathLinkReceived(std::string source, std::string cause)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    std::fprintf(stderr,
                 "CyberpunkAP: inbound BreathLink received (source=\"%s\", cause=\"%s\")\n",
                 source.c_str(),
                 cause.c_str());
    APBridge::Get().MarkBreathLinkPending();
}

void APBridge::OnSlotDataBreathLink(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetBreathLinkEnabled(value != 0);
}

void APBridge::OnSlotDataRestrictByMajorDistrict(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetRestrictByMajorDistrict(value != 0);
}

void APBridge::OnSlotDataRestrictBySubDistrict(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetRestrictBySubDistrict(value != 0);
}

void APBridge::OnSlotDataDistrictTokenGatedMajorMask(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetDistrictTokenGatedMajorMask(value);
}

void APBridge::OnSlotDataWeaponRestrictionType(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetWeaponRestrictionType(value);
}

void APBridge::OnSlotDataWeaponRestrictPistol(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetWeaponRestrictPistol(value != 0);
}

void APBridge::OnSlotDataWeaponRestrictMelee(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetWeaponRestrictMelee(value != 0);
}

void APBridge::OnSlotDataWeaponRestrictRifle(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetWeaponRestrictRifle(value != 0);
}

void APBridge::OnSlotDataWeaponRestrictSniper(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetWeaponRestrictSniper(value != 0);
}

void APBridge::OnSlotDataWeaponRestrictLmg(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetWeaponRestrictLmg(value != 0);
}

void APBridge::OnSlotDataWeaponRestrictShotgun(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetWeaponRestrictShotgun(value != 0);
}

void APBridge::OnSlotDataWeaponRestrictSmg(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetWeaponRestrictSmg(value != 0);
}

void APBridge::OnSlotDataVendorSanity(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetVendorSanityEnabled(value != 0);
}

void APBridge::OnSlotDataVendorSanityStock(std::string value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetVendorSanityStockLine(value);
}

void APBridge::OnSlotDataCompletionGoal(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetCompletionGoal(value);
}

void APBridge::OnSlotDataIncludePhantomLibertyDlc(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetIncludePhantomLibertyDlc(value != 0);
}

void APBridge::OnSlotDataWorldVersion(int value)
{
    if (APBridge::Get().m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    APBridge::Get().SetWorldVersion(value);
}

void APBridge::PushItem(int64_t itemId,
                        const std::string& senderName,
                        const std::string& itemDisplayName,
                        bool shouldNotify,
                        int32_t networkIndex)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    if (m_receivedItems.size() >= kMaxReceivedItemsQueueSize)
    {
        std::fprintf(stderr,
                     "CyberpunkAP: received items queue cap (%zu) exceeded; dropping itemId=%lld (networkIndex=%d)\n",
                     kMaxReceivedItemsQueueSize,
                     static_cast<long long>(itemId),
                     networkIndex);
        return;
    }
    m_receivedItems.push({itemId, senderName, itemDisplayName, shouldNotify, networkIndex});
}

void APBridge::PushCheckedLocation(int64_t locationId)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    if (m_checkedLocationSet.find(locationId) != m_checkedLocationSet.end())
    {
        return;
    }
    if (m_checkedLocations.size() >= kMaxCheckedLocationsQueueSize ||
        m_checkedLocationSet.size() >= kMaxCheckedLocationsQueueSize)
    {
        std::fprintf(stderr,
                     "CyberpunkAP: checked locations queue cap (%zu) exceeded; dropping locationId=%lld\n",
                     kMaxCheckedLocationsQueueSize,
                     static_cast<long long>(locationId));
        return;
    }
    m_checkedLocationSet.insert(locationId);
    m_checkedLocations.push(locationId);
}

void APBridge::MarkDeathLinkPending()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_deathLinkPending = true;
}

void APBridge::MarkBreathLinkPending()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_breathLinkPending = true;
}

void APBridge::SetBreathLinkEnabled(bool value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_breathLinkEnabled = value;
    ++m_slotDataRevision;
}

void APBridge::SetRestrictByMajorDistrict(bool value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_restrictByMajorDistrict = value;
    ++m_slotDataRevision;
}

void APBridge::SetDeathLinkEnabled(bool value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_deathLinkEnabled = value;
    ++m_slotDataRevision;
}

void APBridge::SetRestrictBySubDistrict(bool value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_restrictBySubDistrict = value;
    ++m_slotDataRevision;
}

void APBridge::SetDistrictTokenGatedMajorMask(int32_t value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_districtTokenGatedMajorMask = value;
    ++m_slotDataRevision;
}

void APBridge::SetWeaponRestrictionType(int32_t value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_weaponRestrictionType = value;
    ++m_slotDataRevision;
}

void APBridge::SetWeaponRestrictPistol(bool value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_weaponRestrictPistol = value;
    ++m_slotDataRevision;
}

void APBridge::SetWeaponRestrictMelee(bool value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_weaponRestrictMelee = value;
    ++m_slotDataRevision;
}

void APBridge::SetWeaponRestrictRifle(bool value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_weaponRestrictRifle = value;
    ++m_slotDataRevision;
}

void APBridge::SetWeaponRestrictSniper(bool value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_weaponRestrictSniper = value;
    ++m_slotDataRevision;
}

void APBridge::SetWeaponRestrictLmg(bool value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_weaponRestrictLmg = value;
    ++m_slotDataRevision;
}

void APBridge::SetWeaponRestrictShotgun(bool value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_weaponRestrictShotgun = value;
    ++m_slotDataRevision;
}

void APBridge::SetWeaponRestrictSmg(bool value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_weaponRestrictSmg = value;
    ++m_slotDataRevision;
}

void APBridge::SetVendorSanityEnabled(bool value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_vendorSanityEnabled = value;
    ++m_slotDataRevision;
}

void APBridge::SetVendorSanityStockLine(const std::string& value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_vendorSanityStockLine = NormalizeSlotDataRawString(value);
    ++m_slotDataRevision;
}

void APBridge::SetCompletionGoal(int32_t value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_completionGoal = value;
    ++m_slotDataRevision;
}

void APBridge::SetIncludePhantomLibertyDlc(bool value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_includePhantomLibertyDlc = value;
    ++m_slotDataRevision;
}

void APBridge::SetWorldVersion(int32_t value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown.load(std::memory_order_acquire))
    {
        return;
    }
    m_worldVersion = value;
    ++m_slotDataRevision;
}
} // namespace CyberpunkArchipelago
