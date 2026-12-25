#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <queue>
#include <string>
#include <unordered_set>

#include "Archipelago.h"

namespace CyberpunkArchipelago
{
class APBridge
{
public:
    static APBridge& Get();

    bool Initialize(const std::string& serverAddress,
                    const std::string& gameName,
                    const std::string& slotName,
                    const std::string& password);
    bool Connect();
    void ProcessConnectionAttempt();
    void Shutdown();

    bool IsReady() const;
    bool IsConnected() const;
    int32_t GetConnectionStatus() const;
    std::string GetLastConnectionError() const;

    bool SendLocationCheck(int64_t locationId);
    bool SendDeathLink(const std::string& cause);
    bool SendBreathLink(const std::string& cause);
    bool SendSay(const std::string& text);
    bool StoryComplete();

    bool PollReceivedItemId(int64_t& outItemId);
    bool PollCheckedLocationId(int64_t& outLocationId);
    bool PollChatMessage();
    std::string GetPolledChatMessageJson() const;
    int32_t GetPolledItemNetworkIndex() const;
    bool GetPolledItemShouldNotify() const;
    std::string GetPolledItemNotifySender() const;
    std::string GetPolledItemNotifyDisplayName() const;
    bool IsDeathLinkPending() const;
    void ClearDeathLink();
    bool GetDeathLinkEnabled() const;
    bool IsBreathLinkPending() const;
    void ClearBreathLink();
    bool GetBreathLinkEnabled() const;

    bool GetRestrictByMajorDistrict() const;
    bool GetRestrictBySubDistrict() const;
    int32_t GetDistrictTokenGatedMajorMask() const;
    int32_t GetWeaponRestrictionType() const;
    bool GetWeaponRestrictPistol() const;
    bool GetWeaponRestrictMelee() const;
    bool GetWeaponRestrictRifle() const;
    bool GetWeaponRestrictSniper() const;
    bool GetWeaponRestrictLmg() const;
    bool GetWeaponRestrictShotgun() const;
    bool GetWeaponRestrictSmg() const;
    bool GetVendorSanityEnabled() const;
    std::string GetVendorSanityStockLine() const;
    int32_t GetCompletionGoal() const;
    bool GetIncludePhantomLibertyDlc() const;
    int32_t GetSessionIdentityHash() const;
    int32_t GetItemClearSequence() const;
    int32_t GetSlotDataRevision() const;

private:
    APBridge() = default;
    APBridge(const APBridge&) = delete;
    APBridge& operator=(const APBridge&) = delete;

    static void OnItemClear();
    static void OnItemReceived(int64_t itemId,
                               std::string senderName,
                               std::string itemDisplayName,
                               bool notify,
                               int32_t networkIndex);
    static void OnLocationChecked(int64_t locationId);
    static void OnDeathLinkReceived();
    static void OnBreathLinkReceived(std::string source, std::string cause);
    static void OnSlotDataDeathLink(int value);
    static void OnSlotDataBreathLink(int value);
    static void OnSlotDataRestrictByMajorDistrict(int value);
    static void OnSlotDataRestrictBySubDistrict(int value);
    static void OnSlotDataDistrictTokenGatedMajorMask(int value);
    static void OnSlotDataWeaponRestrictionType(int value);
    static void OnSlotDataWeaponRestrictPistol(int value);
    static void OnSlotDataWeaponRestrictMelee(int value);
    static void OnSlotDataWeaponRestrictRifle(int value);
    static void OnSlotDataWeaponRestrictSniper(int value);
    static void OnSlotDataWeaponRestrictLmg(int value);
    static void OnSlotDataWeaponRestrictShotgun(int value);
    static void OnSlotDataWeaponRestrictSmg(int value);
    static void OnSlotDataVendorSanity(int value);
    static void OnSlotDataVendorSanityStock(std::string value);
    static void OnSlotDataCompletionGoal(int value);
    static void OnSlotDataIncludePhantomLibertyDlc(int value);
    static void OnSlotDataWorldVersion(int value);

    bool IsReadyLocked() const;         // caller must hold m_mutex
    bool IsAuthenticatedLocked() const; // caller must hold m_mutex

    void PushItem(int64_t itemId,
                  const std::string& senderName,
                  const std::string& itemDisplayName,
                  bool shouldNotify,
                  int32_t networkIndex);
    void PushCheckedLocation(int64_t locationId);

    struct ReceivedItemEntry
    {
        int64_t itemId;
        std::string senderName;
        std::string itemDisplayName;
        bool shouldNotify;
        int32_t networkIndex;
    };

    void MarkDeathLinkPending();
    void SetDeathLinkEnabled(bool value);
    void MarkBreathLinkPending();
    void SetBreathLinkEnabled(bool value);
    void SetRestrictByMajorDistrict(bool value);
    void SetRestrictBySubDistrict(bool value);
    void SetDistrictTokenGatedMajorMask(int32_t value);
    void SetWeaponRestrictionType(int32_t value);
    void SetWeaponRestrictPistol(bool value);
    void SetWeaponRestrictMelee(bool value);
    void SetWeaponRestrictRifle(bool value);
    void SetWeaponRestrictSniper(bool value);
    void SetWeaponRestrictLmg(bool value);
    void SetWeaponRestrictShotgun(bool value);
    void SetWeaponRestrictSmg(bool value);
    void SetVendorSanityEnabled(bool value);
    void SetVendorSanityStockLine(const std::string& value);
    void SetCompletionGoal(int32_t value);
    void SetIncludePhantomLibertyDlc(bool value);
    void SetWorldVersion(int32_t value);
    void ResetSlotDataLocked();    // caller must hold m_mutex
    void ResetSessionDataLocked(); // caller must hold m_mutex
    void ShutdownInternal(bool clearConnectionError, const std::string& overrideError = "");

    mutable std::mutex m_shutdownMutex;
    mutable std::mutex m_mutex;
    std::atomic<bool> m_shuttingDown{false};
    bool m_initialized{false};
    bool m_started{false};
    bool m_connectAttemptActive{false};
    std::chrono::steady_clock::time_point m_connectAttemptStart{};
    std::string m_localConnectionError;
    bool m_deathLinkPending{false};
    bool m_deathLinkEnabled{false};
    bool m_breathLinkPending{false};
    bool m_breathLinkEnabled{false};
    // Last time a BreathLink was sent, received or applied; starts the outbound cooldown.
    std::chrono::steady_clock::time_point m_lastBreathLink{};
    bool m_restrictByMajorDistrict{false};
    bool m_restrictBySubDistrict{false};
    int32_t m_districtTokenGatedMajorMask{0};
    int32_t m_weaponRestrictionType{0};
    bool m_weaponRestrictPistol{false};
    bool m_weaponRestrictMelee{false};
    bool m_weaponRestrictRifle{false};
    bool m_weaponRestrictSniper{false};
    bool m_weaponRestrictLmg{false};
    bool m_weaponRestrictShotgun{false};
    bool m_weaponRestrictSmg{false};
    bool m_vendorSanityEnabled{false};
    std::string m_vendorSanityStockLine;
    int32_t m_completionGoal{0};
    bool m_includePhantomLibertyDlc{false};
    int32_t m_worldVersion{0};
    int32_t m_itemClearSequence{0};
    int32_t m_slotDataRevision{0};
    std::queue<ReceivedItemEntry> m_receivedItems;
    std::queue<int64_t> m_checkedLocations;
    std::unordered_set<int64_t> m_checkedLocationSet;
    int32_t m_lastPolledNetworkIndex{-1};
    bool m_lastPolledShouldNotify{false};
    std::string m_lastPolledNotifySender;
    std::string m_lastPolledNotifyDisplayName;
    std::string m_lastPolledChatMessageJson;
};
} // namespace CyberpunkArchipelago
