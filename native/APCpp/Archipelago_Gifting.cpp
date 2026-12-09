#include "Archipelago.h"
#include <atomic>
#include <json/json.h>
#include <json/value.h>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

extern std::atomic<bool> gifting_supported;
extern std::atomic<bool> gifting_autoReject;

// Stuff that is only used for Gifting
std::map<std::pair<int,std::string>,AP_GiftBoxProperties> map_players_to_giftbox;
std::mutex map_players_to_giftbox_mutex;
std::vector<AP_Gift> cur_gifts_available;
std::mutex cur_gifts_available_mutex;

// PRIV Func Declarations Start
std::string apWriteJsonCompact(const Json::Value& value);
bool apParseJsonString(const std::string& input, Json::Value& out);
uint64_t apNextRandomUint64();
AP_RequestStatus sendGiftInternal(const AP_Gift& gift);
AP_RequestStatus rejectGiftsInternal(std::vector<AP_Gift>& giftsToReject);
AP_NetworkPlayer getPlayer(int team, int slot);
AP_NetworkPlayer getPlayer(int team, std::string name);
AP_GiftBoxProperties getLocalGiftBoxProperties();
bool hasOpenGiftBox(int team, std::string player);
void resetGiftingState();
// PRIV Func Declarations End

#define AP_PLAYER_GIFTBOX_KEY ("GiftBox;" + std::to_string(AP_GetPlayerTeam()) + ";" + std::to_string(AP_GetPlayerID()))
#define CURRENT_GIFT_PROTOCOL_VERSION 3

namespace {
int safeJsonInt(const Json::Value& v, int fallback) {
    if (v.isInt()) return v.asInt();
    if (v.isBool()) return v.asBool() ? 1 : 0;
    if (v.isNumeric() && v.isConvertibleTo(Json::intValue)) return v.asInt();
    return fallback;
}

uint64_t safeJsonUInt(const Json::Value& v, uint64_t fallback) {
    if (v.isUInt()) return v.asUInt();
    if (v.isInt() && v.asInt() >= 0) return static_cast<uint64_t>(v.asInt());
    if (v.isUInt64()) return v.asUInt64();
    if (v.isInt64() && v.asInt64() >= 0) return static_cast<uint64_t>(v.asInt64());
    return fallback;
}

uint64_t safeJsonUInt64(const Json::Value& v, uint64_t fallback) {
    if (v.isUInt64()) return v.asUInt64();
    if (v.isInt64() && v.asInt64() >= 0) return static_cast<uint64_t>(v.asInt64());
    if (v.isUInt()) return v.asUInt();
    if (v.isInt() && v.asInt() >= 0) return static_cast<uint64_t>(v.asInt());
    return fallback;
}

double safeJsonDouble(const Json::Value& v, double fallback) {
    if (v.isNumeric()) return v.asDouble();
    return fallback;
}

bool safeJsonBool(const Json::Value& v, bool fallback) {
    if (v.isBool()) return v.asBool();
    if (v.isNumeric()) return v.asBool();
    return fallback;
}

std::string safeJsonString(const Json::Value& v, const std::string& fallback) {
    if (v.isString()) return v.asString();
    return fallback;
}
} // namespace

void resetGiftingState() {
    {
        std::scoped_lock lock(map_players_to_giftbox_mutex);
        map_players_to_giftbox.clear();
    }
    {
        std::scoped_lock lock(cur_gifts_available_mutex);
        cur_gifts_available.clear();
    }
}

AP_RequestStatus AP_SetGiftBoxProperties(AP_GiftBoxProperties props) {
    if (!gifting_supported.load()){
        printf("AP: Gifting isn't enabled yet, please call AP_SetGiftingSupported(true) first");
        return AP_RequestStatus::Error;
    }

    const int playerTeam = AP_GetPlayerTeam();
    const int playerId = AP_GetPlayerID();

    // Create Local Box if needed
    AP_SetServerDataRequest req_local_box;
    req_local_box.key = "GiftBox;" + std::to_string(playerTeam) + ";" + std::to_string(playerId);
    std::string LocalGiftBoxDef_s = apWriteJsonCompact(Json::objectValue);
    req_local_box.default_value = &LocalGiftBoxDef_s;
    std::string zero = "0";
    req_local_box.operations = {{"default", &zero}};
    req_local_box.type = AP_DataType::Raw;
    req_local_box.want_reply = true;
    AP_BulkSetServerData(&req_local_box);

    // Set Properties
    Json::Value GlobalGiftBox = Json::objectValue;
    const std::string playerKey = std::to_string(playerId);
    GlobalGiftBox[playerKey]["is_open"] = props.IsOpen;
    GlobalGiftBox[playerKey]["accepts_any_gift"] = props.AcceptsAnyGift;
    GlobalGiftBox[playerKey]["desired_traits"] = Json::arrayValue;
    for (const std::string& trait_s : props.DesiredTraits)
        GlobalGiftBox[playerKey]["desired_traits"].append(trait_s);
    GlobalGiftBox[playerKey]["minimum_gift_data_version"] = CURRENT_GIFT_PROTOCOL_VERSION;
    GlobalGiftBox[playerKey]["maximum_gift_data_version"] = CURRENT_GIFT_PROTOCOL_VERSION;

    // Update entry in MotherBox
    AP_SetServerDataRequest req_global_box;
    req_global_box.key = "GiftBoxes;" + std::to_string(playerTeam);
    std::string GlobalGiftBox_s = apWriteJsonCompact(GlobalGiftBox);
    std::string DefBoxGlobal_s = "{}";
    req_global_box.operations = {{"update", &GlobalGiftBox_s}};
    req_global_box.default_value = &DefBoxGlobal_s;
    req_global_box.type = AP_DataType::Raw;
    req_global_box.want_reply = false;
    AP_BulkSetServerData(&req_global_box);

    // Set Values
    AP_CommitServerData();
    while (req_local_box.status == AP_RequestStatus::Pending && req_global_box.status == AP_RequestStatus::Pending && AP_GetConnectionStatus() == AP_ConnectionStatus::Authenticated) {
        std::this_thread::yield();
    }
    if (req_global_box.status != AP_RequestStatus::Done || req_local_box.status != AP_RequestStatus::Done)
        return AP_RequestStatus::Error;
    return AP_RequestStatus::Done;
}

std::map<std::pair<int,std::string>,AP_GiftBoxProperties> AP_QueryGiftBoxes() {
    std::scoped_lock lock(map_players_to_giftbox_mutex);
    return map_players_to_giftbox;
}

// Get currently available Gifts in own gift box
std::vector<AP_Gift> AP_CheckGifts() {
    std::scoped_lock lock(cur_gifts_available_mutex);
    return cur_gifts_available;
}

AP_RequestStatus AP_SendGift(AP_Gift gift) {
    if (!gifting_supported.load()){
        printf("AP: Gifting isn't enabled yet, please call AP_SetGiftingSupported(true) first");
        return AP_RequestStatus::Error;
    }

    if (gift.IsRefund) return AP_RequestStatus::Error;

    const int playerTeam = AP_GetPlayerTeam();
    if (hasOpenGiftBox(gift.ReceiverTeam, gift.Receiver)) {
        gift.SenderTeam = playerTeam;
        gift.Sender = getPlayer(playerTeam, AP_GetPlayerID()).name;
        return sendGiftInternal(gift);
    }

    return AP_RequestStatus::Error;
}

AP_RequestStatus AP_AcceptGift(std::string id) {
    return AP_AcceptGift(std::set<std::string>{ id });
}
AP_RequestStatus AP_AcceptGift(std::set<std::string> ids) {
    if (!gifting_supported.load()){
        printf("AP: Gifting isn't enabled yet, please call AP_SetGiftingSupported(true) first");
        return AP_RequestStatus::Error;
    }

    if (ids.empty())
        return AP_RequestStatus::Done;

    AP_SetServerDataRequest req;
    req.key = AP_PLAYER_GIFTBOX_KEY;
    req.type = AP_DataType::Raw;
    req.want_reply = true;
    req.operations = std::vector<AP_DataStorageOperation>();

    std::vector<std::string> id_strings;
    id_strings.reserve(ids.size());
    for (const std::string& id : ids)
        id_strings.push_back(apWriteJsonCompact(Json::Value(id)));
    for (size_t i = 0; i < id_strings.size(); i++)
        req.operations.push_back({"pop", &id_strings[i]});

    AP_SetServerData(&req);
    while (req.status == AP_RequestStatus::Pending && AP_GetConnectionStatus() == AP_ConnectionStatus::Authenticated) {
        std::this_thread::yield();
    }
    return req.status;
}

AP_RequestStatus AP_RejectGift(std::string id) {
    return AP_RejectGift(std::set<std::string>{ id });
}
AP_RequestStatus AP_RejectGift(std::set<std::string> ids) {
    if (!gifting_supported.load()){
        printf("AP: Gifting isn't enabled yet, please call AP_SetGiftingSupported(true) first");
        return AP_RequestStatus::Error;
    }

    std::vector<AP_Gift> gifts;
    std::vector<AP_Gift> availableGiftsCopy = AP_CheckGifts();

    for (const std::string& id : ids) {
        bool found = false;

        for (AP_Gift& gift : availableGiftsCopy){
            if (gift.ID == id){
                found = true;
                gifts.push_back(gift);
                break;
            }
        }

        if (!found)
            return AP_RequestStatus::Error;
    }

    return rejectGiftsInternal(gifts);
}

AP_RequestStatus rejectGiftsInternal(std::vector<AP_Gift>& giftsToReject){
    std::set<std::string> giftIds;

    for (const AP_Gift& gift : giftsToReject){
        giftIds.insert(gift.ID);
    }

    AP_RequestStatus status = AP_AcceptGift(giftIds);
    if (status == AP_RequestStatus::Error) {
        return AP_RequestStatus::Error;
    }

    bool hasError = false;
    for (AP_Gift& gift : giftsToReject) {
        gift.IsRefund = true;
        if (sendGiftInternal(gift) == AP_RequestStatus::Error)
            hasError = true;
    }

    return (hasError) ? AP_RequestStatus::Error : AP_RequestStatus::Done;
}

void AP_UseGiftAutoReject(bool enable) {
    gifting_autoReject.store(enable);
}

void AP_SetGiftingSupported(bool enabled){
    gifting_supported.store(enabled);
}

// PRIV
AP_GiftBoxProperties getLocalGiftBoxProperties(){
    const int playerTeam = AP_GetPlayerTeam();
    std::pair<int,std::string> localGiftbox = {playerTeam, getPlayer(playerTeam, AP_GetPlayerID()).name};

    std::scoped_lock lock(map_players_to_giftbox_mutex);

    if (map_players_to_giftbox.count(localGiftbox) > 0)
        return map_players_to_giftbox[localGiftbox];

    AP_GiftBoxProperties uninitialized;
    uninitialized.IsOpen = false;
    uninitialized.AcceptsAnyGift = false;
    return uninitialized;
}

bool hasOpenGiftBox(int team, std::string player){
    std::pair<int,std::string> giftTarget = {team, player};

    std::scoped_lock lock(map_players_to_giftbox_mutex);
    return map_players_to_giftbox.count(giftTarget)
        && map_players_to_giftbox[giftTarget].IsOpen == true;
}

void handleGiftAPISetReply(const AP_SetReply& reply) {
    if (reply.value == nullptr) {
        return;
    }

    if (reply.key == AP_PLAYER_GIFTBOX_KEY) {
        Json::Value local_giftbox;
        if (!apParseJsonString(*static_cast<const std::string*>(reply.value), local_giftbox) || !local_giftbox.isObject()) {
            return;
        }

        std::map<std::string,AP_Gift> gifts;
        std::set<std::string> invalid_gifts;
        for (const std::string& gift_id : local_giftbox.getMemberNames()) {
            AP_Gift gift;
            gift.ID = gift_id;

            const Json::Value& giftNode = local_giftbox[gift_id];
            if (!giftNode.isObject()) {
                invalid_gifts.insert(gift_id);
                continue;
            }
            int sender_team = safeJsonInt(giftNode.get("sender_team", -1), -1);
            int sender_slot = safeJsonInt(giftNode.get("sender_slot", -1), -1);
            int receiver_team = safeJsonInt(giftNode.get("receiver_team", -1), -1);
            int receiver_slot = safeJsonInt(giftNode.get("receiver_slot", -1), -1);
            if (sender_team < 0 || sender_slot < 0 || receiver_team < 0 || receiver_slot < 0) {
                invalid_gifts.insert(gift_id);
                continue;
            }
            gift.ItemName = safeJsonString(giftNode.get("item_name", "Unknown"), "Unknown");
            gift.Amount = safeJsonUInt(giftNode.get("amount", 1), 1);
            gift.ItemValue = safeJsonUInt64(giftNode.get("item_value", 0), 0); //technically this value is unbounded so even uint64 isnt enough
            gift.Sender = getPlayer(sender_team, sender_slot).name;
            gift.Receiver = getPlayer(receiver_team, receiver_slot).name;
            gift.SenderTeam = sender_team;
            gift.ReceiverTeam = receiver_team;
            gift.IsRefund = safeJsonBool(giftNode.get("is_refund", false), false);

            const Json::Value traitsVal = giftNode.get("traits", Json::arrayValue);
            if (traitsVal.isArray()) {
                for (const Json::Value& trait_v : traitsVal) {
                    if (!trait_v.isObject()) {
                        invalid_gifts.insert(gift_id);
                        break;
                    }
                    AP_GiftTrait trait;
                    trait.Trait = safeJsonString(trait_v.get("trait", "Unknown"), "Unknown");
                    trait.Quality = safeJsonDouble(trait_v.get("quality", 1.), 1.);
                    trait.Duration = safeJsonDouble(trait_v.get("duration", 1.), 1.);
                    gift.Traits.push_back(trait);
                }
            } else if (!traitsVal.isNull()) {
                invalid_gifts.insert(gift_id);
            }

            if (!invalid_gifts.count(gift_id))
                gifts[gift_id] = gift;
        }
        if (!invalid_gifts.empty())
            AP_AcceptGift(invalid_gifts);

        // Perform auto-reject if giftbox closed, or traits do not match
        if (gifting_autoReject.load()) {
            AP_GiftBoxProperties local_box_props = getLocalGiftBoxProperties();
            std::vector<AP_Gift> giftsToReject;
            if (!local_box_props.IsOpen) {
                for (const std::pair<const std::string, AP_Gift>& gift : gifts)
                    giftsToReject.push_back(gift.second);
            } else if (!local_box_props.AcceptsAnyGift) {
                std::set<std::string> desired_traits(local_box_props.DesiredTraits.begin(), local_box_props.DesiredTraits.end());
                for (const std::pair<const std::string, AP_Gift>& gift : gifts) {
                    bool found = false;
                    for (const AP_GiftTrait& item_trait : gift.second.Traits) {
                        if (desired_traits.count(item_trait.Trait)) {
                            found = true;
                            break;
                        }
                    }
                    if (!found)
                        giftsToReject.push_back(gift.second);
                }
            }

            if (!giftsToReject.empty()){
                rejectGiftsInternal(giftsToReject);

                for (const AP_Gift& gift : giftsToReject) {
                    gifts.erase(gift.ID);
                }
            }
        }

        std::scoped_lock lock(cur_gifts_available_mutex);
        cur_gifts_available.clear();
        for (const std::pair<const std::string, AP_Gift>& gift : gifts) {
            cur_gifts_available.push_back(gift.second);
        }
    } else if (reply.key.rfind("GiftBoxes;", 0) == 0) {
        int team = 0;
        try {
            const std::string teamStr = reply.key.substr(10); //10 = length of "GiftBoxes;"
            size_t parsedChars = 0;
            team = std::stoi(teamStr, &parsedChars);
            if (parsedChars != teamStr.size()) {
                return;
            }
        } catch (...) {
            return;
        }

        Json::Value json_data;
        if (!apParseJsonString(*static_cast<const std::string*>(reply.value), json_data) || !json_data.isObject()) {
            return;
        }

        std::vector<std::pair<std::string, AP_GiftBoxProperties>> parsedBoxes;
        for (const std::string& motherbox_slot : json_data.getMemberNames()) {
            int slot = 0;
            try {
                size_t parsedChars = 0;
                slot = std::stoi(motherbox_slot, &parsedChars);
                if (parsedChars != motherbox_slot.size()) {
                    continue;
                }
            } catch (...) {
                continue;
            }

            const Json::Value& player_global_props = json_data[motherbox_slot];
            if (!player_global_props.isObject()) {
                continue;
            }

            int min_supported_version = safeJsonInt(player_global_props.get("minimum_gift_data_version", CURRENT_GIFT_PROTOCOL_VERSION), CURRENT_GIFT_PROTOCOL_VERSION);
            int max_supported_version = safeJsonInt(player_global_props.get("maximum_gift_data_version", CURRENT_GIFT_PROTOCOL_VERSION), CURRENT_GIFT_PROTOCOL_VERSION);

            if (max_supported_version < CURRENT_GIFT_PROTOCOL_VERSION || min_supported_version > CURRENT_GIFT_PROTOCOL_VERSION)
                continue; //we cant send gifts to clients incompatiable with our version

            std::vector<std::string> DesiredTraits;
            const Json::Value desiredTraitsVal = player_global_props.get("desired_traits", Json::arrayValue);
            if (desiredTraitsVal.isArray()) {
                for (unsigned int i = 0; i < desiredTraitsVal.size(); i++) {
                    if (desiredTraitsVal[i].isString()) {
                        DesiredTraits.push_back(desiredTraitsVal[i].asString());
                    }
                }
            }

            AP_GiftBoxProperties properties;
            properties.IsOpen = safeJsonBool(player_global_props.get("is_open", false), false);
            properties.AcceptsAnyGift = safeJsonBool(player_global_props.get("accepts_any_gift", false), false);
            properties.DesiredTraits = std::move(DesiredTraits);

            parsedBoxes.emplace_back(getPlayer(team, slot).name, std::move(properties));
        }

        std::scoped_lock lock(map_players_to_giftbox_mutex);
        for (auto it = map_players_to_giftbox.begin(); it != map_players_to_giftbox.end(); ) {
            if (it->first.first == team) {
                it = map_players_to_giftbox.erase(it);
            } else {
                ++it;
            }
        }
        for (auto& entry : parsedBoxes) {
            map_players_to_giftbox[{team, entry.first}] = std::move(entry.second);
        }
    }
}

AP_RequestStatus sendGiftInternal(const AP_Gift& gift) {
    const int playerTeam = AP_GetPlayerTeam();
    if (gift.IsRefund && gift.Sender == getPlayer(playerTeam, AP_GetPlayerID()).name) {
        // Loop detected! Rejecting a gift to yourself means you dont want what is in here. Should be safe to return success immediately
        return AP_RequestStatus::Done;
    }
    std::string giftbox_key = "GiftBox;";
    AP_NetworkPlayer SenderPlayer = getPlayer(gift.SenderTeam, gift.Sender);
    AP_NetworkPlayer ReceiverPlayer = getPlayer(gift.ReceiverTeam, gift.Receiver);
    if (!gift.IsRefund)
        giftbox_key += std::to_string(gift.ReceiverTeam) + ";" + std::to_string(ReceiverPlayer.slot);
    else
        giftbox_key += std::to_string(gift.SenderTeam) + ";" + std::to_string(SenderPlayer.slot);

    Json::Value giftVal;
    if (gift.IsRefund) {
        giftVal["id"] = gift.ID;
    } else {
        uint64_t random1 = apNextRandomUint64();
        uint64_t random2 = apNextRandomUint64();
        std::ostringstream id;
        id << std::hex << random1 << random2;
        giftVal["id"] = id.str();
    }
    giftVal["item_name"] = gift.ItemName;
    giftVal["amount"] = static_cast<Json::UInt64>(gift.Amount);
    if (gift.ItemValue > 0) giftVal["item_value"] = static_cast<Json::UInt64>(gift.ItemValue);
    giftVal["traits"] = Json::arrayValue;
    for (const AP_GiftTrait& trait : gift.Traits) {
        Json::Value trait_v;
        trait_v["trait"] = trait.Trait;
        if (trait.Quality != 1.) trait_v["quality"] = trait.Quality;
        if (trait.Duration != 1.) trait_v["duration"] = trait.Duration;
        giftVal["traits"].append(trait_v);
    }
    giftVal["sender_slot"] = SenderPlayer.slot;
    giftVal["receiver_slot"] = ReceiverPlayer.slot;
    giftVal["sender_team"] = gift.SenderTeam;
    giftVal["receiver_team"] = gift.ReceiverTeam;
    giftVal["is_refund"] = gift.IsRefund;
    Json::Value player_box_update;
    player_box_update[giftVal["id"].asString()] = giftVal;
    std::string gift_s = apWriteJsonCompact(player_box_update);

    AP_SetServerDataRequest req;
    req.key = giftbox_key;
    req.type = AP_DataType::Raw;
    req.want_reply = true;
    Json::Value defVal = Json::objectValue;
    std::string defVal_s = apWriteJsonCompact(defVal);
    req.default_value = &defVal_s;

    req.operations = {
        {"update", &gift_s}
    };

    AP_SetServerData(&req);
    while (req.status == AP_RequestStatus::Pending && AP_GetConnectionStatus() == AP_ConnectionStatus::Authenticated) {
        std::this_thread::yield();
    }
    return req.status;
}
