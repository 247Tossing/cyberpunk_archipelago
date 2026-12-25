#include "Archipelago.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef IXWEBSOCKET_USE_TLS
#include <wincrypt.h>
#endif
#endif

#include "ixwebsocket/IXNetSystem.h"
#include "ixwebsocket/IXWebSocket.h"
#include "ixwebsocket/IXUserAgent.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <json/json.h>
#include <json/reader.h>
#include <json/value.h>
#include <json/writer.h>
#include <memory>
#include <mutex>
#include <queue>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

extern const int AP_OFFLINE_SLOT = 1404;
constexpr int AP_OFFLINE_TEAM = 0;
constexpr char const* AP_OFFLINE_NAME = "You";
constexpr AP_NetworkVersion AP_DEFAULT_NETWORK_VERSION = {0,5,1}; // Default for compatibility reasons
constexpr size_t AP_CHAT_MESSAGE_LIMIT = 1000;
constexpr size_t AP_LEGACY_MESSAGE_LIMIT = 1000;

// Synchronization
static std::mutex ap_lifecycle_mutex;
static std::mutex ap_state_mutex;
std::mutex ap_sp_save_mutex;

// Atomic Flags
static std::atomic<bool> init{false};
static std::atomic<bool> auth{false};
static std::atomic<bool> refused{false};
static std::atomic<bool> multiworld{true};
static std::atomic<bool> deathlinkstat{false};
static std::atomic<bool> deathlinksupported{false};
static std::atomic<bool> enable_deathlink{false};
static std::atomic<bool> breathlinksupported{false};
static std::atomic<bool> enable_breathlink{false};
// BreathLink "source": a random integer identifying this client, as in RingLink. The player name goes in "cause".
static const int breathlink_id = static_cast<int>(std::random_device{}());
static std::atomic<bool> queueitemrecvmsg{true};
static std::atomic<bool> legacy_msg_queue_enabled{true};
static std::atomic<bool> shutting_down{false};

// Gifting interop (shared with Archipelago_Gifting.cpp)
std::atomic<bool> gifting_supported{false};
std::atomic<bool> gifting_autoReject{true};
void handleGiftAPISetReply(const AP_SetReply& reply);
void resetGiftingState();

// Singleplayer interop (shared with Archipelago_DataStorageSim.cpp)
std::string sp_save_path;
Json::Value sp_save_root;
void resolveDataStorageOp(Json::Value op);

// Guarded by ap_state_mutex
static bool isSSL = true;
static bool ssl_success = false;
static bool explicit_scheme = false;
static bool net_system_initialized = false;
static bool ws_configured = false;
static int ap_player_id = 0;
static int ap_player_team = 0;
static std::string ap_player_name;
static size_t ap_player_name_hash = 0;
static std::string ap_ip;
static std::string ap_game;
static std::string ap_passwd;
static std::string last_connection_error;
static std::uint64_t ap_uuid = 0;
static std::mt19937_64 rando;
static AP_NetworkVersion client_version = AP_DEFAULT_NETWORK_VERSION;

// Deathlink Stuff (guarded by ap_state_mutex)
static int deathlink_amnesty = 0;
static int cur_deathlink_amnesty = 0;

// Message System (guarded by ap_state_mutex)
static std::deque<AP_Message*> messageQueue;
static std::deque<std::string> chatMessageQueue;
static std::string polledChatMessageJson;
static uint64_t chat_session_epoch = 0;

// Thread-local buffers for legacy C-string getters
static thread_local std::string tls_last_connection_error;
static thread_local std::string tls_polled_chat_message_json;
static thread_local uint64_t tls_polled_chat_epoch = 0;

// Data Maps & Sets (guarded by ap_state_mutex)
static std::map<std::pair<int, int>, AP_NetworkPlayer> map_players;
static std::map<std::pair<std::string, int64_t>, std::string> map_location_id_name;
static std::map<std::pair<std::string, int64_t>, std::string> map_item_id_name;
static std::set<int> teams_set;

// Callback function pointers (guarded by ap_state_mutex)
static std::function<void()> resetItemValues = nullptr;
static std::function<void(int64_t, std::string, std::string, bool, int32_t)> getitemfunc = nullptr;
static std::function<void(int64_t)> checklocfunc = nullptr;
static std::function<void(std::vector<AP_NetworkItem>)> locinfofunc = nullptr;
static std::function<void(std::string, std::string)> recvdeath = nullptr;
static std::function<void(std::string, std::string)> recvbreath = nullptr;
static std::function<void(AP_SetReply)> setreplyfunc = nullptr;
static std::function<void(AP_Bounce)> bouncedfunc = nullptr;

// Serverdata Management (guarded by ap_state_mutex)
static std::map<std::string, AP_DataType> map_serverdata_typemanage;
static AP_GetServerDataRequest resync_serverdata_request;
static uint32_t last_item_idx = 0;
static uint32_t session_received_count = 0;
static bool resync_retrieved = false;
static bool initial_sync_sent = false;

// Singleplayer Seed Info (guarded by ap_state_mutex)
static Json::Value sp_ap_root;

// Misc Data for Clients (guarded by ap_state_mutex)
static AP_RoomInfo lib_room_info;

// Server Data Stuff (guarded by ap_state_mutex)
static std::map<std::string, AP_GetServerDataRequest*> map_server_data;
static std::queue<std::pair<Json::Value, AP_RequestStatus*>> queue_server_data;

// Slot Data Stuff (guarded by ap_state_mutex)
static std::map<std::string, std::function<void(int)>> map_slotdata_callback_int;
static std::map<std::string, std::function<void(std::string)>> map_slotdata_callback_raw;
static std::map<std::string, std::function<void(std::map<int, int>)>> map_slotdata_callback_mapintint;

// Datapackage Stuff (guarded by ap_state_mutex)
static std::filesystem::path datapkg_cache_dir;
static std::set<std::string> datapkg_outdated_games;

// WebSocket instance (methods synchronized internally by IXWebSocket; NEVER stop/call while holding ap_state_mutex)
static ix::WebSocket webSocket;

// Shared Helpers (also declared in Archipelago_DataStorageSim.cpp / Archipelago_Gifting.cpp)
std::string apWriteJsonCompact(const Json::Value& value) {
    Json::StreamWriterBuilder builder;
    builder["indentation"] = "";
    builder["emitUTF8"] = true;
    return Json::writeString(builder, value);
}

bool apParseJsonString(const std::string& input, Json::Value& out) {
    out = Json::nullValue;
    if (input.empty()) {
        return false;
    }
    Json::CharReaderBuilder builder;
    builder["collectComments"] = false;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    std::string errs;
    return reader->parse(input.data(), input.data() + input.size(), &out, &errs);
}

uint64_t apNextRandomUint64() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    return rando();
}

// Forward Declarations
bool parse_response(std::string msg, std::string &request);
void WriteFileJSON(Json::Value val, std::string path);
AP_NetworkPlayer getPlayer(int team, int slot);
AP_NetworkPlayer getPlayer(int team, std::string name);

namespace {
bool parseJsonStream(std::istream& is, Json::Value& out) {
    out = Json::nullValue;
    if (!is.good()) {
        return false;
    }
    Json::CharReaderBuilder builder;
    builder["collectComments"] = false;
    std::string errs;
    return Json::parseFromStream(builder, is, &out, &errs);
}

const Json::Value& jsonNullSingleton() {
    static const Json::Value kNull;
    return kNull;
}

const Json::Value& jsonField(const Json::Value& obj, const char* key) {
    if (!obj.isObject() || key == nullptr) {
        return jsonNullSingleton();
    }
    const Json::Value* found = obj.find(key, key + std::strlen(key));
    return found ? *found : jsonNullSingleton();
}

const Json::Value& jsonField(const Json::Value& obj, const std::string& key) {
    if (!obj.isObject()) {
        return jsonNullSingleton();
    }
    const Json::Value* found = obj.find(key);
    return found ? *found : jsonNullSingleton();
}

int jsonAsInt(const Json::Value& v, int fallback = 0) {
    if (v.isInt()) return v.asInt();
    if (v.isBool()) return v.asBool() ? 1 : 0;
    if (v.isNumeric() && v.isConvertibleTo(Json::intValue)) return v.asInt();
    return fallback;
}

int64_t jsonAsInt64(const Json::Value& v, int64_t fallback = 0) {
    if (v.isInt64()) return v.asInt64();
    if (v.isInt()) return static_cast<int64_t>(v.asInt());
    if (v.isUInt64() && v.isInt64()) return v.asInt64();
    if (v.isBool()) return v.asBool() ? 1 : 0;
    return fallback;
}

bool jsonAsBool(const Json::Value& v, bool fallback = false) {
    if (v.isBool()) return v.asBool();
    if (v.isNumeric()) return v.asBool();
    return fallback;
}

double jsonAsDouble(const Json::Value& v, double fallback = 0.0) {
    if (v.isNumeric()) return v.asDouble();
    if (v.isBool()) return v.asBool() ? 1.0 : 0.0;
    return fallback;
}

std::string jsonAsString(const Json::Value& v, const std::string& fallback = "") {
    if (v.isString()) return v.asString();
    if (v.isInt64()) return std::to_string(v.asInt64());
    if (v.isUInt64()) return std::to_string(v.asUInt64());
    if (v.isBool()) return v.asBool() ? "true" : "false";
    if (v.isDouble()) return v.asString();
    return fallback;
}

std::string trimWhitespace(std::string s) {
    auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), [&](unsigned char c) { return !isSpace(c); }));
    s.erase(std::find_if(s.rbegin(), s.rend(), [&](unsigned char c) { return !isSpace(c); }).base(), s.end());
    return s;
}

bool startsWithIgnoreCase(std::string_view text, std::string_view prefix) {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(text[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

std::filesystem::path resolveDataPkgCacheDir() {
    std::error_code ec;
#ifdef _WIN32
    wchar_t localAppDataBuf[32768];
    const DWORD localAppDataLen = GetEnvironmentVariableW(
        L"LOCALAPPDATA",
        localAppDataBuf,
        static_cast<DWORD>(sizeof(localAppDataBuf) / sizeof(localAppDataBuf[0])));
    if (localAppDataLen > 0 &&
        localAppDataLen < static_cast<DWORD>(sizeof(localAppDataBuf) / sizeof(localAppDataBuf[0]))) {
        return std::filesystem::path(std::wstring(localAppDataBuf, localAppDataLen)) /
               "CyberpunkArchipelago" / "datapkg-cache";
    }
#else
    if (const char* xdgCache = std::getenv("XDG_CACHE_HOME");
        xdgCache != nullptr && xdgCache[0] != '\0') {
        return std::filesystem::path(xdgCache) / "cyberpunk_archipelago" / "datapkg-cache";
    }
    if (const char* home = std::getenv("HOME");
        home != nullptr && home[0] != '\0') {
        return std::filesystem::path(home) / ".cache" / "cyberpunk_archipelago" / "datapkg-cache";
    }
#endif
    std::filesystem::path tmp = std::filesystem::temp_directory_path(ec);
    if (!ec && !tmp.empty()) {
        return tmp / "cyberpunk_archipelago_datapkg";
    }
    return std::filesystem::path("cyberpunk_archipelago_datapkg");
}

#if defined(IXWEBSOCKET_USE_TLS) && defined(_WIN32)
std::string exportWindowsRootCaPem(const std::filesystem::path& cacheDir) {
    std::error_code ec;
    std::filesystem::create_directories(cacheDir, ec);
    const std::filesystem::path pemPath = cacheDir / "windows-root-ca.pem";

    std::string allPem;
    std::set<std::vector<uint8_t>> seenDer;

    auto appendStore = [&](DWORD storeScope) {
        const DWORD flags = CERT_STORE_READONLY_FLAG | CERT_STORE_OPEN_EXISTING_FLAG | storeScope;
        HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, flags, L"Root");
        if (!store) {
            return;
        }
        PCCERT_CONTEXT ctx = nullptr;
        while ((ctx = CertEnumCertificatesInStore(store, ctx)) != nullptr) {
            if ((ctx->dwCertEncodingType & X509_ASN_ENCODING) == 0 ||
                ctx->pbCertEncoded == nullptr || ctx->cbCertEncoded == 0) {
                continue;
            }
            std::vector<uint8_t> der(ctx->pbCertEncoded, ctx->pbCertEncoded + ctx->cbCertEncoded);
            if (!seenDer.insert(std::move(der)).second) {
                continue;
            }
            DWORD pemLen = 0;
            if (!CryptBinaryToStringA(ctx->pbCertEncoded, ctx->cbCertEncoded,
                                      CRYPT_STRING_BASE64HEADER, nullptr, &pemLen) || pemLen == 0) {
                continue;
            }
            std::string pem(pemLen, '\0');
            if (CryptBinaryToStringA(ctx->pbCertEncoded, ctx->cbCertEncoded,
                                     CRYPT_STRING_BASE64HEADER, &pem[0], &pemLen)) {
                pem.resize(pemLen);
                while (!pem.empty() && pem.back() == '\0') {
                    pem.pop_back();
                }
                allPem += pem;
                if (!allPem.empty() && allPem.back() != '\n') {
                    allPem.push_back('\n');
                }
            }
        }
        CertCloseStore(store, 0);
    };

    appendStore(CERT_SYSTEM_STORE_CURRENT_USER);
    appendStore(CERT_SYSTEM_STORE_LOCAL_MACHINE);

    if (allPem.empty()) {
        return "";
    }

    std::ofstream out(pemPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return "";
    }
    out.write(allPem.data(), static_cast<std::streamsize>(allPem.size()));
    out.flush();
    if (!out.good()) {
        return "";
    }
    return pemPath.string();
}
#endif

bool APSend(const std::string& req) {
    if (webSocket.getReadyState() != ix::ReadyState::Open) {
        printf("AP: Not Connected. Send will fail.\n");
        return false;
    }
    return webSocket.send(req).success;
}

void AP_Init_GenericLocked() {
    ap_player_name_hash = std::hash<std::string>{}(ap_player_name);
    if (datapkg_cache_dir.empty()) {
        datapkg_cache_dir = resolveDataPkgCacheDir();
    }
    std::error_code ec;
    std::filesystem::create_directories(datapkg_cache_dir, ec);
}

void seedDefaultServerPlayerLocked() {
    AP_NetworkPlayer archipelago {
        -1,
        0,
        "Archipelago",
        "Archipelago",
        "__Server"
    };
    map_players[{-1, 0}] = archipelago;
    map_players[{0, 0}] = archipelago;
}

AP_NetworkPlayer getPlayerLocked(int team, int slot) {
    auto it = map_players.find({team, slot});
    if (it != map_players.end()) {
        return it->second;
    }
    if (slot == 0) {
        auto srv = map_players.find({-1, 0});
        if (srv != map_players.end()) {
            return srv->second;
        }
        srv = map_players.find({0, 0});
        if (srv != map_players.end()) {
            return srv->second;
        }
        return AP_NetworkPlayer{-1, 0, "Archipelago", "Archipelago", "__Server"};
    }
    return AP_NetworkPlayer{team, slot, "Unknown", "Unknown", ""};
}

AP_NetworkPlayer getPlayerLocked(int team, const std::string& name) {
    for (const auto& entry : map_players) {
        if (entry.second.name == name && entry.second.team == team) {
            return entry.second;
        }
    }
    static const AP_NetworkPlayer ERR_Player = {
        -1,
        -1,
        "ERR",
        "ERR",
        "ERR"
    };
    return ERR_Player;
}

std::string getItemNameLocked(const std::string& game, int64_t id) {
    const std::pair<std::string, int64_t> item = {game, id};
    auto it = map_item_id_name.find(item);
    return it != map_item_id_name.end()
        ? it->second
        : std::string("Unknown Item") + std::to_string(id) + " from " + game;
}

std::string getLocationNameLocked(const std::string& game, int64_t id) {
    const std::pair<std::string, int64_t> location = {game, id};
    auto it = map_location_id_name.find(location);
    return it != map_location_id_name.end()
        ? it->second
        : std::string("Unknown Location") + std::to_string(id) + " from " + game;
}

void pushLegacyMessageLocked(AP_Message* msg) {
    if (!msg) {
        return;
    }
    if (!legacy_msg_queue_enabled.load()) {
        delete msg;
        return;
    }
    messageQueue.push_back(msg);
    while (messageQueue.size() > AP_LEGACY_MESSAGE_LIMIT) {
        delete messageQueue.front();
        messageQueue.pop_front();
    }
}

std::string getColorForItemFlags(int flags) {
    if (flags == 0) return "cyan";
    if ((flags & 0b001) != 0) return "plum";
    if ((flags & 0b010) != 0) return "slateblue";
    if ((flags & 0b100) != 0) return "salmon";
    return "cyan";
}

std::string getColorForHintStatus(int hintStatus) {
    if (hintStatus == 30) return "green";
    if (hintStatus == 20) return "plum";
    if (hintStatus == 10) return "yellow";
    return "red";
}

int64_t getNodeNumericValue(const Json::Value& valueNode, int64_t fallback) {
    if (valueNode.isInt64()) return valueNode.asInt64();
    if (valueNode.isInt()) return static_cast<int64_t>(valueNode.asInt());
    if (valueNode.isUInt64() && valueNode.isInt64()) return valueNode.asInt64();
    if (valueNode.isString()) {
        try {
            const std::string s = valueNode.asString();
            size_t parsedChars = 0;
            const int64_t v = std::stoll(s, &parsedChars);
            if (parsedChars == s.size()) {
                return v;
            }
        } catch (...) {
            return fallback;
        }
    }
    return fallback;
}

void appendChatMessageFromPrintJsonLocked(const Json::Value& packet) {
    Json::Value output;
    output["type"] = jsonAsString(jsonField(packet, "type"));
    output["segments"] = Json::arrayValue;
    const Json::Value& data = jsonField(packet, "data");
    if (!data.isArray()) {
        return;
    }

    for (const auto& node : data) {
        if (!node.isObject()) {
            continue;
        }
        Json::Value segment;
        const std::string nodeType = jsonAsString(jsonField(node, "type"), "text");
        std::string color;
        std::string text;

        if (nodeType == "player_id") {
            const int slot = static_cast<int>(getNodeNumericValue(jsonField(node, "text"), 0));
            AP_NetworkPlayer player = getPlayerLocked(ap_player_team, slot);
            text = player.alias;
            color = (slot == ap_player_id) ? "magenta" : "yellow";
        } else if (nodeType == "player_name") {
            text = jsonAsString(jsonField(node, "text"));
            color = "yellow";
        } else if (nodeType == "item_name") {
            text = jsonAsString(jsonField(node, "text"));
            color = getColorForItemFlags(jsonAsInt(jsonField(node, "flags"), 0));
        } else if (nodeType == "item_id") {
            const int playerSlot = static_cast<int>(getNodeNumericValue(jsonField(node, "player"), ap_player_id));
            AP_NetworkPlayer player = getPlayerLocked(ap_player_team, playerSlot);
            const int64_t itemId = getNodeNumericValue(jsonField(node, "text"), 0);
            text = getItemNameLocked(player.game, itemId);
            color = getColorForItemFlags(jsonAsInt(jsonField(node, "flags"), 0));
        } else if (nodeType == "location_name") {
            text = jsonAsString(jsonField(node, "text"));
            color = "green";
        } else if (nodeType == "location_id") {
            const int playerSlot = static_cast<int>(getNodeNumericValue(jsonField(node, "player"), ap_player_id));
            AP_NetworkPlayer player = getPlayerLocked(ap_player_team, playerSlot);
            const int64_t locationId = getNodeNumericValue(jsonField(node, "text"), 0);
            text = getLocationNameLocked(player.game, locationId);
            color = "green";
        } else if (nodeType == "entrance_name") {
            text = jsonAsString(jsonField(node, "text"));
            color = "blue";
        } else if (nodeType == "hint_status") {
            text = jsonAsString(jsonField(node, "text"));
            color = getColorForHintStatus(jsonAsInt(jsonField(node, "hint_status"), 0));
        } else if (nodeType == "color") {
            text = jsonAsString(jsonField(node, "text"));
            color = jsonAsString(jsonField(node, "color"));
        } else {
            text = jsonAsString(jsonField(node, "text"));
        }

        if (text.empty()) {
            continue;
        }

        segment["text"] = text;
        segment["color"] = color;
        output["segments"].append(segment);
    }

    if (!output["segments"].empty()) {
        chatMessageQueue.push_back(apWriteJsonCompact(output));
        while (chatMessageQueue.size() > AP_CHAT_MESSAGE_LIMIT) {
            chatMessageQueue.pop_front();
        }
    }
}

std::filesystem::path getDataPkgCachePathLocked(const std::string& game, const std::string& hash) {
    if (datapkg_cache_dir.empty()) {
        datapkg_cache_dir = resolveDataPkgCacheDir();
    }
    std::string alphanum_game, alphanum_hash;
    auto alphanum_func = [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    };
    std::copy_if(game.begin(), game.end(), std::back_inserter(alphanum_game), alphanum_func);
    std::copy_if(hash.begin(), hash.end(), std::back_inserter(alphanum_hash), alphanum_func);

    return datapkg_cache_dir / (alphanum_game + "-" + alphanum_hash + ".json");
}

void parseDataPkgLocked(const std::string& game, const Json::Value& package) {
    if (!package.isObject()) {
        return;
    }
    const Json::Value& itemsObj = jsonField(package, "item_name_to_id");
    if (itemsObj.isObject()) {
        for (const std::string& item_name : itemsObj.getMemberNames()) {
            const Json::Value& idVal = jsonField(itemsObj, item_name);
            if (idVal.isInt64() || idVal.isInt() || (idVal.isUInt64() && idVal.isInt64())) {
                map_item_id_name[{game, jsonAsInt64(idVal, 0)}] = item_name;
            }
        }
    }
    const Json::Value& locsObj = jsonField(package, "location_name_to_id");
    if (locsObj.isObject()) {
        for (const std::string& location : locsObj.getMemberNames()) {
            const Json::Value& idVal = jsonField(locsObj, location);
            if (idVal.isInt64() || idVal.isInt() || (idVal.isUInt64() && idVal.isInt64())) {
                map_location_id_name[{game, jsonAsInt64(idVal, 0)}] = location;
            }
        }
    }
}

bool loadDataPkgLocked(const std::string& game, const std::string& hash) {
    const std::filesystem::path cache_path = getDataPkgCachePathLocked(game, hash);
    std::ifstream cache_file(cache_path, std::ios::binary);
    if (!cache_file.is_open()) {
        return false;
    }
    try {
        Json::Value datapkg;
        if (!parseJsonStream(cache_file, datapkg)) {
            return false;
        }
        if (!datapkg.isObject() ||
            !jsonField(datapkg, "item_name_to_id").isObject() ||
            !jsonField(datapkg, "location_name_to_id").isObject()) {
            return false;
        }
        parseDataPkgLocked(game, datapkg);
    } catch (...) {
        return false; // Redownload corrupt/malformed Json files
    }
    return true;
}

void cacheDataPkgsLocked(const Json::Value& serverPkgs) {
    if (!serverPkgs.isObject()) {
        return;
    }
    const Json::Value& gamesObj = jsonField(serverPkgs, "games");
    if (!gamesObj.isObject()) {
        return;
    }
    const auto gameNames = gamesObj.getMemberNames();
    if (gameNames.empty()) {
        datapkg_outdated_games.clear();
        return;
    }
    for (const std::string& game : gameNames) {
        const Json::Value& pkg = jsonField(gamesObj, game);
        if (!pkg.isObject()) {
            datapkg_outdated_games.erase(game);
            continue;
        }
        const std::string hash = jsonAsString(jsonField(pkg, "checksum"));
        const std::filesystem::path cache_path = getDataPkgCachePathLocked(game, hash);

        parseDataPkgLocked(game, pkg);
        std::error_code ec;
        std::filesystem::create_directories(cache_path.parent_path(), ec);
        WriteFileJSON(pkg, cache_path.string());

        datapkg_outdated_games.erase(game);
        printf("AP: Game Cache updated for %s\n", game.c_str());
    }
}

Json::Value buildGetDataPackageLocked() {
    // Fetch multiple games from the server at once to take advantage of compression.
    // Fetch up to 3 games at a time. Except if exactly 4 are left; then do 2 and 2 instead.
    int num_to_fetch = (datapkg_outdated_games.size() == 4 ? 2 : (std::min)(3, static_cast<int>(datapkg_outdated_games.size())));

    Json::Value server_req;
    server_req["cmd"] = "GetDataPackage";
    server_req["games"] = Json::arrayValue;
    for (const std::string& game : datapkg_outdated_games) {
        server_req["games"].append(game);
        if (!(--num_to_fetch > 0)) {
            break;
        }
    }
    return server_req;
}

void maybeFinalizeAuthAndSyncLocked(Json::Value& outgoing) {
    if (initial_sync_sent || !resync_retrieved || !datapkg_outdated_games.empty()) {
        return;
    }
    if (multiworld.load()) {
        Json::Value syncReq;
        syncReq["cmd"] = "Sync";
        outgoing.append(syncReq);
    }
    initial_sync_sent = true;
    auth.store(true);
    ssl_success = isSSL;
    refused.store(false);
}

void AP_BulkSetServerDataLocked(AP_SetServerDataRequest* request, bool trackStatus = true) {
    if (request == nullptr) {
        return;
    }
    request->status = AP_RequestStatus::Pending;

    Json::Value req_t;
    req_t["cmd"] = "Set";
    req_t["key"] = request->key;
    req_t["operations"] = Json::arrayValue;
    switch (request->type) {
        case AP_DataType::Int:
            for (size_t i = 0; i < request->operations.size(); i++) {
                Json::Value op;
                op["operation"] = request->operations[i].operation;
                op["value"] = request->operations[i].value ? *static_cast<const int*>(request->operations[i].value) : 0;
                req_t["operations"].append(op);
            }
            if (request->default_value != nullptr) {
                req_t["default"] = *static_cast<const int*>(request->default_value);
            }
            break;
        case AP_DataType::Double:
            for (size_t i = 0; i < request->operations.size(); i++) {
                Json::Value op;
                op["operation"] = request->operations[i].operation;
                op["value"] = request->operations[i].value ? *static_cast<const double*>(request->operations[i].value) : 0.0;
                req_t["operations"].append(op);
            }
            if (request->default_value != nullptr) {
                req_t["default"] = *static_cast<const double*>(request->default_value);
            }
            break;
        default:
            for (size_t i = 0; i < request->operations.size(); i++) {
                Json::Value op;
                op["operation"] = request->operations[i].operation;
                Json::Value data;
                if (request->operations[i].value != nullptr) {
                    apParseJsonString(*static_cast<const std::string*>(request->operations[i].value), data);
                }
                op["value"] = data;
                req_t["operations"].append(op);
            }
            if (request->default_value != nullptr) {
                Json::Value default_val_json;
                apParseJsonString(*static_cast<const std::string*>(request->default_value), default_val_json);
                req_t["default"] = default_val_json;
            }
            break;
    }
    req_t["want_reply"] = request->want_reply;
    map_serverdata_typemanage[request->key] = request->type;

    queue_server_data.push({req_t, trackStatus ? &request->status : nullptr});
}

void AP_BulkGetServerDataLocked(AP_GetServerDataRequest* request) {
    if (request == nullptr) {
        return;
    }
    request->status = AP_RequestStatus::Pending;

    if (map_server_data.find(request->key) != map_server_data.end()) {
        return;
    }

    map_server_data[request->key] = request;

    Json::Value req_t;
    req_t["cmd"] = "Get";
    req_t["keys"][0] = request->key;

    queue_server_data.push({req_t, &request->status});
}

void commitServerDataLocked(Json::Value& multiworldArray, std::vector<Json::Value>& offlineOps) {
    while (!queue_server_data.empty()) {
        std::pair<Json::Value, AP_RequestStatus*> request = queue_server_data.front();
        queue_server_data.pop();
        const std::string cmd = jsonAsString(jsonField(request.first, "cmd"));
        if ((cmd == "Set" || cmd == "SetNotify") && request.second != nullptr) {
            *(request.second) = AP_RequestStatus::Done;
        }
        if (multiworld.load()) {
            multiworldArray.append(request.first);
        } else {
            offlineOps.push_back(request.first);
        }
    }
}

void dispatchOfflineOpsAndPayload(const std::string& multiworldPayload, const std::vector<Json::Value>& offlineOps) {
    for (const Json::Value& op : offlineOps) {
        resolveDataStorageOp(op);
    }
    if (!multiworldPayload.empty()) {
        APSend(multiworldPayload);
    }
}

void AP_SetNotifyLocked(const std::map<std::string, AP_DataType>& keylist, bool requestCurrentValue) {
    if (keylist.empty()) {
        return;
    }
    Json::Value req_t;
    req_t["cmd"] = "SetNotify";
    req_t["keys"] = Json::arrayValue;

    int zeroInt = 0;
    double zeroDouble = 0.0;
    std::string zeroRaw = "0";
    std::string emptyJson = "{}";

    std::vector<AP_SetServerDataRequest> requests;
    if (requestCurrentValue) {
        requests.reserve(keylist.size());
    }

    for (const auto& keytypepair : keylist) {
        req_t["keys"].append(keytypepair.first);
        map_serverdata_typemanage[keytypepair.first] = keytypepair.second;

        if (requestCurrentValue) {
            AP_SetServerDataRequest setDefaultRequest;
            setDefaultRequest.key = keytypepair.first;
            setDefaultRequest.type = keytypepair.second;
            setDefaultRequest.want_reply = true;
            switch (keytypepair.second) {
                case AP_DataType::Int:
                    setDefaultRequest.operations = {{"default", &zeroInt}};
                    setDefaultRequest.default_value = &zeroInt;
                    break;
                case AP_DataType::Double:
                    setDefaultRequest.operations = {{"default", &zeroDouble}};
                    setDefaultRequest.default_value = &zeroDouble;
                    break;
                case AP_DataType::Raw:
                    setDefaultRequest.operations = {{"default", &zeroRaw}};
                    setDefaultRequest.default_value = &emptyJson;
                    break;
            }
            requests.push_back(std::move(setDefaultRequest));
        }
    }

    queue_server_data.push({req_t, nullptr});

    for (AP_SetServerDataRequest& request : requests) {
        AP_BulkSetServerDataLocked(&request, false);
    }
}

std::string buildBouncePayload(const AP_Bounce& bounce) {
    Json::Value req_t;
    req_t[0]["cmd"] = "Bounce";

    #define ADD_TARGETS(targets) \
        if (bounce.targets != nullptr && !bounce.targets->empty()) { \
            for (size_t i = 0; i < bounce.targets->size(); i++) { \
                req_t[0][#targets].append((*(bounce.targets))[i]); \
            } \
        }
    ADD_TARGETS(games)
    ADD_TARGETS(slots)
    ADD_TARGETS(tags)
    #undef ADD_TARGETS

    Json::Value data;
    apParseJsonString(bounce.data, data);
    req_t[0]["data"] = data;
    return apWriteJsonCompact(req_t);
}
} // namespace

void AP_Init(const char* ip, const char* game, const char* player_name, const char* passwd) {
    std::lock_guard<std::mutex> lifecycleLock(ap_lifecycle_mutex);
    std::string initialUrl;
    std::string caPemPath;
    bool shouldInitNet = false;

    {
        std::lock_guard<std::mutex> lock(ap_state_mutex);
        multiworld.store(true);
        init.store(false);
        auth.store(false);
        refused.store(false);
        deathlinkstat.store(false);
        enable_deathlink.store(false);
        enable_breathlink.store(false);
        last_connection_error.clear();
        session_received_count = 0;
        resync_retrieved = false;
        initial_sync_sent = false;
        last_item_idx = 0;
        deathlink_amnesty = 0;
        cur_deathlink_amnesty = 0;
        ssl_success = false;
        datapkg_outdated_games.clear();

        uint64_t milliseconds_since_epoch = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        rando = std::mt19937_64(milliseconds_since_epoch);

        std::string trimmedIp = trimWhitespace(ip ? ip : "");
        if (trimmedIp.empty()) {
            trimmedIp = "archipelago.gg:38281";
            printf("AP: Using default Server Adress: '%s'\n", trimmedIp.c_str());
        } else {
            printf("AP: Using Server Adress: '%s'\n", trimmedIp.c_str());
        }

        if (startsWithIgnoreCase(trimmedIp, "wss://")) {
            explicit_scheme = true;
            isSSL = true;
            ap_ip = "wss://" + trimmedIp.substr(6);
            initialUrl = ap_ip;
        } else if (startsWithIgnoreCase(trimmedIp, "ws://")) {
            explicit_scheme = true;
            isSSL = false;
            ap_ip = "ws://" + trimmedIp.substr(5);
            initialUrl = ap_ip;
        } else {
            explicit_scheme = false;
            isSSL = true;
            ap_ip = trimmedIp;
            initialUrl = "wss://" + ap_ip;
        }

        ap_game = game ? game : "";
        ap_player_name = player_name ? player_name : "";
        ap_passwd = passwd ? passwd : "";

        printf("AP: Initializing...\n");

        map_players.clear();
        seedDefaultServerPlayerLocked();
        AP_Init_GenericLocked();

        if (!net_system_initialized) {
            shouldInitNet = true;
            net_system_initialized = true;
        }
        ws_configured = true;

#if defined(IXWEBSOCKET_USE_TLS) && defined(_WIN32)
        caPemPath = exportWindowsRootCaPem(datapkg_cache_dir);
#endif
    }

    if (shouldInitNet) {
        if (!ix::initNetSystem()) {
            std::lock_guard<std::mutex> lock(ap_state_mutex);
            net_system_initialized = false;
        }
    }

    webSocket.enableAutomaticReconnection();
    webSocket.setUrl(initialUrl);
#if defined(IXWEBSOCKET_USE_TLS) && defined(_WIN32)
    if (!caPemPath.empty()) {
        ix::SocketTLSOptions tlsOpts;
        tlsOpts.caFile = caPemPath;
        webSocket.setTLSOptions(tlsOpts);
    }
#endif
    webSocket.setOnMessageCallback([](const ix::WebSocketMessagePtr& msg) {
        try {
            if (!msg || shutting_down.load()) {
                return;
            }
            if (msg->type == ix::WebSocketMessageType::Message) {
                std::string request;
                if (parse_response(msg->str, request) && !shutting_down.load()) {
                    APSend(request);
                }
            } else if (msg->type == ix::WebSocketMessageType::Open) {
                {
                    std::lock_guard<std::mutex> lock(ap_state_mutex);
                    last_connection_error.clear();
                }
                printf("AP: Connected to Archipelago\n");
            } else if (msg->type == ix::WebSocketMessageType::Error ||
                       msg->type == ix::WebSocketMessageType::Close) {
                auth.store(false);
                std::string fallbackUrl;
                int retriesShown = msg->errorInfo.retries - 1;
                {
                    std::lock_guard<std::mutex> lock(ap_state_mutex);
                    for (auto it = map_server_data.begin(); it != map_server_data.end(); ) {
                        if (it->second != nullptr) {
                            it->second->status = AP_RequestStatus::Error;
                        }
                        it = map_server_data.erase(it);
                    }
                    if (!refused.load()) {
                        if (msg->type == ix::WebSocketMessageType::Error) {
                            if (!msg->errorInfo.reason.empty()) {
                                last_connection_error = msg->errorInfo.reason;
                            } else {
                                last_connection_error = "Unable to connect to Archipelago server.";
                            }
                        } else {
                            if (!msg->closeInfo.reason.empty()) {
                                last_connection_error = msg->closeInfo.reason;
                            } else if (last_connection_error.empty()) {
                                last_connection_error = "Unable to connect to Archipelago server.";
                            }
                        }
                    }
                    if (msg->type == ix::WebSocketMessageType::Error) {
                        printf("AP: Error connecting to Archipelago. Retries: %d\n", retriesShown);
                        // Fall back to plaintext ws:// on the very first failed wss:// attempt
                        // only when no explicit scheme was provided by the caller.
                        if (retriesShown >= 0 && isSSL && !ssl_success && !explicit_scheme) {
                            printf("AP: SSL connection failed. Attempting unencrypted...\n");
                            fallbackUrl = "ws://" + ap_ip;
                            isSSL = false;
                        }
                    }
                }
                if (!fallbackUrl.empty()) {
                    webSocket.setUrl(fallbackUrl);
                }
            }
        } catch (const std::exception& e) {
            printf("AP: Exception in WebSocket callback: %s\n", e.what());
        } catch (...) {
            printf("AP: Unknown exception in WebSocket callback\n");
        }
    });
    webSocket.enablePerMessageDeflate();
    webSocket.setPingInterval(45);
}

void AP_Init(const char* filename) {
    std::lock_guard<std::mutex> lifecycleLock(ap_lifecycle_mutex);
    Json::Value apRoot;
    Json::Value saveRoot;
    const std::string fileStr = filename ? filename : "";
    const std::string savePath = fileStr + ".save";

    {
        std::ifstream mwfile(fileStr, std::ios::binary);
        if (mwfile.is_open()) {
            parseJsonStream(mwfile, apRoot);
        }
    }
    {
        std::ifstream savefile(savePath, std::ios::binary);
        if (savefile.is_open()) {
            parseJsonStream(savefile, saveRoot);
        }
    }
    WriteFileJSON(saveRoot, savePath);

    {
        std::lock_guard<std::mutex> spLock(ap_sp_save_mutex);
        sp_save_path = savePath;
        sp_save_root = saveRoot;
    }

    {
        std::lock_guard<std::mutex> lock(ap_state_mutex);
        multiworld.store(false);
        init.store(false);
        auth.store(false);
        refused.store(false);
        deathlinkstat.store(false);
        enable_deathlink.store(false);
        enable_breathlink.store(false);
        last_connection_error.clear();
        session_received_count = 0;
        resync_retrieved = false;
        initial_sync_sent = false;
        last_item_idx = 0;
        sp_ap_root = std::move(apRoot);
        ap_player_name = AP_OFFLINE_NAME;
        ap_player_id = AP_OFFLINE_SLOT;
        ap_player_team = AP_OFFLINE_TEAM;
        map_players.clear();
        seedDefaultServerPlayerLocked();
        AP_Init_GenericLocked();
    }
}

void AP_Start() {
    std::unique_lock<std::mutex> lifecycleLock(ap_lifecycle_mutex);
    init.store(true);
    {
        std::lock_guard<std::mutex> lock(ap_state_mutex);
        last_connection_error.clear();
    }
    if (multiworld.load()) {
        webSocket.start();
    } else {
        Json::Value checkedLocsSnapshot = Json::arrayValue;
        {
            std::lock_guard<std::mutex> spLock(ap_sp_save_mutex);
            if (!sp_save_root.isObject()) {
                sp_save_root = Json::objectValue;
            }
            if (!jsonAsBool(jsonField(sp_save_root, "init"), false)) {
                sp_save_root["init"] = true;
                sp_save_root["checked_locations"] = Json::arrayValue;
                sp_save_root["store"] = Json::objectValue;
            }
            if (jsonField(sp_save_root, "checked_locations").isArray()) {
                checkedLocsSnapshot = sp_save_root["checked_locations"];
            }
        }

        Json::Value dataPkgData;
        Json::Value slotData;
        Json::Value locToItem;
        std::string gameName;
        {
            std::lock_guard<std::mutex> lock(ap_state_mutex);
            dataPkgData = jsonField(jsonField(sp_ap_root, "data_package"), "data");
            const Json::Value& games = jsonField(dataPkgData, "games");
            if (!games.isObject() || games.empty()) {
                printf("AP: Invalid singleplayer data package.\n");
                return;
            }
            const auto names = games.getMemberNames();
            if (names.empty()) {
                return;
            }
            ap_game = names[0];
            gameName = ap_game;
            slotData = jsonField(sp_ap_root, "slot_data");
            locToItem = jsonField(sp_ap_root, "location_to_item");
        }

        lifecycleLock.unlock();

        Json::Value fake_msg = Json::arrayValue;
        fake_msg[0]["cmd"] = "Connected";
        fake_msg[0]["team"] = AP_OFFLINE_TEAM;
        fake_msg[0]["slot"] = AP_OFFLINE_SLOT;
        fake_msg[0]["slot_info"][std::to_string(AP_OFFLINE_SLOT)]["game"] = gameName;
        fake_msg[0]["players"] = Json::arrayValue;
        fake_msg[0]["players"][0]["team"] = AP_OFFLINE_TEAM;
        fake_msg[0]["players"][0]["slot"] = AP_OFFLINE_SLOT;
        fake_msg[0]["players"][0]["alias"] = AP_OFFLINE_NAME;
        fake_msg[0]["players"][0]["name"] = AP_OFFLINE_NAME;
        fake_msg[0]["checked_locations"] = checkedLocsSnapshot;
        fake_msg[0]["slot_data"] = slotData;

        std::string req;
        parse_response(apWriteJsonCompact(fake_msg), req);

        fake_msg = Json::arrayValue;
        fake_msg[0]["cmd"] = "DataPackage";
        fake_msg[0]["data"] = dataPkgData;
        parse_response(apWriteJsonCompact(fake_msg), req);

        fake_msg = Json::arrayValue;
        fake_msg[0]["cmd"] = "ReceivedItems";
        fake_msg[0]["index"] = 0;
        fake_msg[0]["items"] = Json::arrayValue;
        for (unsigned int i = 0; i < checkedLocsSnapshot.size(); i++) {
            Json::Value item;
            item["item"] = jsonAsInt64(jsonField(locToItem, jsonAsString(checkedLocsSnapshot[i])), 0);
            item["location"] = 0;
            item["player"] = AP_OFFLINE_SLOT;
            fake_msg[0]["items"].append(item);
        }
        parse_response(apWriteJsonCompact(fake_msg), req);
    }
}

void AP_Shutdown() {
    std::lock_guard<std::mutex> lifecycleLock(ap_lifecycle_mutex);
    shutting_down.store(true);

    bool needsWsStop = false;
    {
        std::lock_guard<std::mutex> lock(ap_state_mutex);
        needsWsStop = multiworld.load() && (ws_configured || init.load() || net_system_initialized);
    }

    if (needsWsStop) {
        webSocket.stop();
        webSocket.setOnMessageCallback([](const ix::WebSocketMessagePtr&) {});
#ifdef IXWEBSOCKET_USE_TLS
        webSocket.setTLSOptions(ix::SocketTLSOptions{});
#endif
    }

    resetGiftingState();

    bool shouldUninitNet = false;
    {
        std::lock_guard<std::mutex> lock(ap_state_mutex);

        init.store(false);
        auth.store(false);
        refused.store(false);
        multiworld.store(true);
        isSSL = true;
        ssl_success = false;
        explicit_scheme = false;
        ws_configured = false;
        ap_player_id = 0;
        ap_player_team = 0;
        ap_player_name.clear();
        ap_player_name_hash = 0;
        ap_ip.clear();
        ap_game.clear();
        ap_passwd.clear();
        last_connection_error.clear();
        ap_uuid = 0;
        client_version = AP_DEFAULT_NETWORK_VERSION;
        deathlinkstat.store(false);
        deathlinksupported.store(false);
        enable_deathlink.store(false);
        breathlinksupported.store(false);
        enable_breathlink.store(false);
        deathlink_amnesty = 0;
        cur_deathlink_amnesty = 0;
        gifting_autoReject.store(true);
        gifting_supported.store(false);

        while (!messageQueue.empty()) {
            delete messageQueue.front();
            messageQueue.pop_front();
        }
        chatMessageQueue.clear();
        polledChatMessageJson.clear();
        ++chat_session_epoch;
        queueitemrecvmsg.store(true);
        legacy_msg_queue_enabled.store(true);

        map_players.clear();
        map_location_id_name.clear();
        map_item_id_name.clear();
        teams_set.clear();

        resetItemValues = nullptr;
        getitemfunc = nullptr;
        checklocfunc = nullptr;
        locinfofunc = nullptr;
        recvdeath = nullptr;
        setreplyfunc = nullptr;
        recvbreath = nullptr;
        bouncedfunc = nullptr;

        map_serverdata_typemanage.clear();
        resync_serverdata_request = AP_GetServerDataRequest{};
        last_item_idx = 0;
        session_received_count = 0;
        resync_retrieved = false;
        initial_sync_sent = false;

        lib_room_info = AP_RoomInfo{};
        for (auto it = map_server_data.begin(); it != map_server_data.end(); ) {
            if (it->second != nullptr) {
                it->second->status = AP_RequestStatus::Error;
            }
            it = map_server_data.erase(it);
        }
        while (!queue_server_data.empty()) {
            queue_server_data.pop();
        }

        map_slotdata_callback_int.clear();
        map_slotdata_callback_raw.clear();
        map_slotdata_callback_mapintint.clear();

        datapkg_outdated_games.clear();
        sp_ap_root = Json::objectValue;

        shouldUninitNet = net_system_initialized;
        net_system_initialized = false;
    }

    {
        std::lock_guard<std::mutex> spLock(ap_sp_save_mutex);
        sp_save_path.clear();
        sp_save_root.clear();
    }

    if (shouldUninitNet) {
        ix::uninitNetSystem();
    }

    shutting_down.store(false);
}

bool AP_IsInit() {
    return init.load();
}

void AP_SetClientVersion(AP_NetworkVersion* version) {
    if (version == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    client_version.major = version->major;
    client_version.minor = version->minor;
    client_version.build = version->build;
}

void AP_SendItem(int64_t idx) {
    AP_SendItem(std::set<int64_t>{ idx });
}

void AP_SendItem(std::set<int64_t> const& locations) {
    if (multiworld.load()) {
        std::string payload;
        {
            std::lock_guard<std::mutex> lock(ap_state_mutex);
            for (int64_t idx : locations) {
                printf("AP: Checked '%s'.\n", getLocationNameLocked(ap_game, idx).c_str());
            }
            Json::Value req_t;
            req_t[0]["cmd"] = "LocationChecks";
            req_t[0]["locations"] = Json::arrayValue;
            for (int64_t loc : locations) {
                req_t[0]["locations"].append(static_cast<Json::Int64>(loc));
            }
            payload = apWriteJsonCompact(req_t);
        }
        APSend(payload);
    } else {
        std::set<int64_t> new_locations;
        Json::Value saveSnapshot;
        std::string savePath;
        {
            std::lock_guard<std::mutex> spLock(ap_sp_save_mutex);
            if (!sp_save_root.isObject()) {
                sp_save_root = Json::objectValue;
            }
            if (!sp_save_root["checked_locations"].isArray()) {
                sp_save_root["checked_locations"] = Json::arrayValue;
            }
            for (int64_t idx : locations) {
                bool was_previously_checked = false;
                for (const auto& itr : sp_save_root["checked_locations"]) {
                    if (jsonAsInt64(itr, 0) == idx) {
                        was_previously_checked = true;
                        break;
                    }
                }
                if (!was_previously_checked) {
                    new_locations.insert(idx);
                    sp_save_root["checked_locations"].append(static_cast<Json::Int64>(idx));
                }
            }
            saveSnapshot = sp_save_root;
            savePath = sp_save_path;
        }

        if (!savePath.empty()) {
            WriteFileJSON(saveSnapshot, savePath);
        }

        uint32_t currentIdx = 0;
        int playerId = AP_OFFLINE_SLOT;
        Json::Value locToItem;
        {
            std::lock_guard<std::mutex> lock(ap_state_mutex);
            for (int64_t idx : locations) {
                printf("AP: Checked '%s'.\n", getLocationNameLocked(ap_game, idx).c_str());
            }
            currentIdx = last_item_idx;
            playerId = ap_player_id;
            locToItem = jsonField(sp_ap_root, "location_to_item");
        }

        Json::Value recvMsg = Json::arrayValue;
        recvMsg[0]["cmd"] = "ReceivedItems";
        recvMsg[0]["index"] = currentIdx;
        recvMsg[0]["items"] = Json::arrayValue;
        for (int64_t idx : new_locations) {
            int64_t recv_item_id = jsonAsInt64(jsonField(locToItem, std::to_string(idx)), 0);
            if (recv_item_id == 0) {
                continue;
            }
            Json::Value item;
            item["item"] = static_cast<Json::Int64>(recv_item_id);
            item["location"] = static_cast<Json::Int64>(idx);
            item["player"] = playerId;
            recvMsg[0]["items"].append(item);
        }
        std::string req;
        if (!recvMsg[0]["items"].empty()) {
            parse_response(apWriteJsonCompact(recvMsg), req);
        }

        Json::Value roomMsg = Json::arrayValue;
        roomMsg[0]["cmd"] = "RoomUpdate";
        roomMsg[0]["checked_locations"] = Json::arrayValue;
        for (int64_t idx : new_locations) {
            roomMsg[0]["checked_locations"].append(static_cast<Json::Int64>(idx));
        }
        parse_response(apWriteJsonCompact(roomMsg), req);
    }
}

void AP_SendLocationScouts(std::set<int64_t> const& locations, int create_as_hint) {
    if (multiworld.load()) {
        Json::Value req_t;
        req_t[0]["cmd"] = "LocationScouts";
        req_t[0]["locations"] = Json::arrayValue;
        for (int64_t loc : locations) {
            req_t[0]["locations"].append(static_cast<Json::Int64>(loc));
        }
        req_t[0]["create_as_hint"] = create_as_hint;
        APSend(apWriteJsonCompact(req_t));
    } else {
        int playerId = AP_OFFLINE_SLOT;
        Json::Value locToItem;
        {
            std::lock_guard<std::mutex> lock(ap_state_mutex);
            playerId = ap_player_id;
            locToItem = jsonField(sp_ap_root, "location_to_item");
        }
        Json::Value fake_msg;
        fake_msg[0]["cmd"] = "LocationInfo";
        fake_msg[0]["locations"] = Json::arrayValue;
        for (int64_t loc : locations) {
            Json::Value netitem;
            netitem["item"] = static_cast<Json::Int64>(jsonAsInt64(jsonField(locToItem, std::to_string(loc)), 0));
            netitem["location"] = static_cast<Json::Int64>(loc);
            netitem["player"] = playerId;
            netitem["flags"] = 0b001; // Hardcoded for SP seeds.
            fake_msg[0]["locations"].append(netitem);
        }
    }
}

void AP_StoryComplete() {
    if (!multiworld.load()) {
        return;
    }
    Json::Value req_t;
    req_t[0]["cmd"] = "StatusUpdate";
    req_t[0]["status"] = 30; //CLIENT_GOAL
    APSend(apWriteJsonCompact(req_t));
}

bool AP_DeathLinkSend(const std::string &cause) {
    if (!multiworld.load() || !auth.load() || !enable_deathlink.load()) {
        return false;
    }

    std::string payload;
    {
        std::lock_guard<std::mutex> lock(ap_state_mutex);
        if (!multiworld.load() || !auth.load() || !enable_deathlink.load()) {
            return false;
        }
        if (cur_deathlink_amnesty > 0) {
            cur_deathlink_amnesty--;
            return false;
        }
        cur_deathlink_amnesty = deathlink_amnesty;

        const auto timestamp = std::chrono::system_clock::now();
        Json::Value v;
        v["time"] = static_cast<Json::Int64>(
            std::chrono::duration_cast<std::chrono::seconds>(timestamp.time_since_epoch()).count());
        v["source"] = ap_player_name; // Name and Shame >:D
        if (!cause.empty()) {
            std::string cause_pname = cause;
            constexpr std::string_view pname_you{"%YOU%"};
            size_t pname_marker = cause_pname.find(pname_you);
            if (pname_marker != std::string::npos) {
                cause_pname.replace(pname_marker, pname_you.size(), ap_player_name);
            }
            v["cause"] = cause_pname;
        }

        AP_Bounce b;
        b.data = apWriteJsonCompact(v);
        b.games = nullptr;
        b.slots = nullptr;
        std::vector<std::string> tags = {std::string("DeathLink")};
        b.tags = &tags;
        payload = buildBouncePayload(b);
    }

    return APSend(payload);
}

bool AP_BreathLinkSend(const std::string &cause) {
    if (!multiworld.load() || !auth.load() || !enable_breathlink.load()) {
        return false;
    }

    std::string payload;
    {
        std::lock_guard<std::mutex> lock(ap_state_mutex);
        Json::Value v;
        // Fractional seconds, like Python's time.time(): other clients compare this value for echo detection.
        v["time"] = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
        v["source"] = breathlink_id;
        v["cause"] = cause;

        AP_Bounce b;
        b.data = apWriteJsonCompact(v);
        std::vector<std::string> tags = {std::string("BreathLink")};
        b.tags = &tags;
        payload = buildBouncePayload(b);
    }

    return APSend(payload);
}

int AP_GetDeathLinkAmnestyRemaining() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    return cur_deathlink_amnesty;
}

void AP_EnableQueueItemRecvMsgs(bool b) {
    queueitemrecvmsg.store(b);
}

void AP_EnableLegacyMessageQueue(bool enable) {
    legacy_msg_queue_enabled.store(enable);
}

void AP_SetItemClearCallback(std::function<void()> f_itemclr) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    resetItemValues = std::move(f_itemclr);
}

void AP_SetItemRecvCallback(std::function<void(int64_t, std::string, std::string, bool, int32_t)> f_itemrecv) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    getitemfunc = std::move(f_itemrecv);
}

void AP_SetLocationCheckedCallback(std::function<void(int64_t)> f_locrecv) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    checklocfunc = std::move(f_locrecv);
}

void AP_SetLocationInfoCallback(std::function<void(std::vector<AP_NetworkItem>)> f_locinfrecv) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    locinfofunc = std::move(f_locinfrecv);
}

void AP_SetDeathLinkRecvCallback(std::function<void()> f_deathrecv) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    if (f_deathrecv) {
        recvdeath = [f_deathrecv](std::string, std::string) { f_deathrecv(); };
    } else {
        recvdeath = nullptr;
    }
}

void AP_SetDeathLinkRecvCallback(std::function<void(std::string, std::string)> f_deathrecv) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    recvdeath = std::move(f_deathrecv);
}

void AP_RegisterSlotDataIntCallback(std::string key, std::function<void(int)> f_slotdata) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    map_slotdata_callback_int[key] = std::move(f_slotdata);
}

void AP_RegisterSlotDataRawCallback(std::string key, std::function<void(std::string)> f_slotdata) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    map_slotdata_callback_raw[key] = std::move(f_slotdata);
}

void AP_RegisterSlotDataMapIntIntCallback(std::string key, std::function<void(std::map<int, int>)> f_slotdata) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    map_slotdata_callback_mapintint[key] = std::move(f_slotdata);
}

void AP_SetDeathLinkSupported(bool supdeathlink) {
    deathlinksupported.store(supdeathlink);
}

void AP_SetBreathLinkSupported(bool supbreathlink) {
    breathlinksupported.store(supbreathlink);
}

void AP_SetBreathLinkRecvCallback(std::function<void(std::string, std::string)> f_breathrecv) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    recvbreath = std::move(f_breathrecv);
}

bool AP_DeathLinkPending() {
    return deathlinkstat.load();
}

void AP_DeathLinkClear() {
    deathlinkstat.store(false);
}

bool AP_IsMessagePending() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    return !messageQueue.empty();
}

AP_Message* AP_GetLatestMessage() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    return messageQueue.empty() ? nullptr : messageQueue.front();
}

void AP_ClearLatestMessage() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    if (!messageQueue.empty()) {
        delete messageQueue.front();
        messageQueue.pop_front();
    }
}

bool AP_PollChatMessage() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    if (chatMessageQueue.empty()) {
        polledChatMessageJson.clear();
        tls_polled_chat_message_json.clear();
        tls_polled_chat_epoch = chat_session_epoch;
        return false;
    }

    polledChatMessageJson = std::move(chatMessageQueue.front());
    chatMessageQueue.pop_front();
    tls_polled_chat_message_json = polledChatMessageJson;
    tls_polled_chat_epoch = chat_session_epoch;
    return true;
}

const char* AP_GetPolledChatMessageJson() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    if (tls_polled_chat_epoch != chat_session_epoch) {
        tls_polled_chat_message_json.clear();
        tls_polled_chat_epoch = chat_session_epoch;
    }
    return tls_polled_chat_message_json.c_str();
}

bool AP_PollChatMessageString(std::string& outJson) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    if (chatMessageQueue.empty()) {
        outJson.clear();
        polledChatMessageJson.clear();
        return false;
    }

    outJson = std::move(chatMessageQueue.front());
    chatMessageQueue.pop_front();
    polledChatMessageJson = outJson;
    return true;
}

void AP_Say(std::string text) {
    Json::Value req_t;
    req_t[0]["cmd"] = "Say";
    req_t[0]["text"] = text;
    APSend(apWriteJsonCompact(req_t));
}

int AP_GetRoomInfo(AP_RoomInfo* client_roominfo) {
    if (client_roominfo == nullptr || !auth.load()) {
        return 1;
    }
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    if (!auth.load()) {
        return 1;
    }
    *client_roominfo = lib_room_info;
    return 0;
}

AP_ConnectionStatus AP_GetConnectionStatus() {
    if (!multiworld.load() && auth.load()) {
        return AP_ConnectionStatus::Authenticated;
    }
    if (refused.load()) {
        return AP_ConnectionStatus::ConnectionRefused;
    }
    const ix::ReadyState readyState = webSocket.getReadyState();
    if (readyState == ix::ReadyState::Connecting) {
        return AP_ConnectionStatus::Negotiating;
    }
    if (readyState == ix::ReadyState::Open) {
        if (auth.load()) {
            return AP_ConnectionStatus::Authenticated;
        }
        return AP_ConnectionStatus::Connected;
    }
    return AP_ConnectionStatus::Disconnected;
}

const char* AP_GetLastConnectionError() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    tls_last_connection_error = last_connection_error;
    return tls_last_connection_error.c_str();
}

std::string AP_GetLastConnectionErrorString() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    return last_connection_error;
}

std::uint64_t AP_GetUUID() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    return ap_uuid;
}

int AP_GetPlayerID() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    return ap_player_id;
}

std::string AP_GetSeedName() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    return lib_room_info.seed_name;
}

int AP_GetPlayerTeam() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    return ap_player_team;
}

void AP_BulkSetServerData(AP_SetServerDataRequest* request) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    AP_BulkSetServerDataLocked(request);
}

void AP_CommitServerData() {
    std::string multiworldPayload;
    std::vector<Json::Value> offlineOps;
    {
        std::lock_guard<std::mutex> lock(ap_state_mutex);
        Json::Value req = Json::arrayValue;
        commitServerDataLocked(req, offlineOps);
        if (multiworld.load() && !req.empty()) {
            multiworldPayload = apWriteJsonCompact(req);
        }
    }
    dispatchOfflineOpsAndPayload(multiworldPayload, offlineOps);
}

void AP_SetServerData(AP_SetServerDataRequest* request) {
    std::string multiworldPayload;
    std::vector<Json::Value> offlineOps;
    {
        std::lock_guard<std::mutex> lock(ap_state_mutex);
        AP_BulkSetServerDataLocked(request);
        Json::Value req = Json::arrayValue;
        commitServerDataLocked(req, offlineOps);
        if (multiworld.load() && !req.empty()) {
            multiworldPayload = apWriteJsonCompact(req);
        }
    }
    dispatchOfflineOpsAndPayload(multiworldPayload, offlineOps);
}

void AP_RegisterSetReplyCallback(std::function<void(AP_SetReply)> f_setreply) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    setreplyfunc = std::move(f_setreply);
}

void AP_SetNotify(std::map<std::string, AP_DataType> keylist, bool requestCurrentValue) {
    std::string multiworldPayload;
    std::vector<Json::Value> offlineOps;
    {
        std::lock_guard<std::mutex> lock(ap_state_mutex);
        AP_SetNotifyLocked(keylist, requestCurrentValue);
        Json::Value req = Json::arrayValue;
        commitServerDataLocked(req, offlineOps);
        if (multiworld.load() && !req.empty()) {
            multiworldPayload = apWriteJsonCompact(req);
        }
    }
    dispatchOfflineOpsAndPayload(multiworldPayload, offlineOps);
}

void AP_SetNotify(std::string key, AP_DataType type, bool requestCurrentValue) {
    std::map<std::string, AP_DataType> keylist;
    keylist[std::move(key)] = type;
    AP_SetNotify(std::move(keylist), requestCurrentValue);
}

void AP_BulkGetServerData(AP_GetServerDataRequest* request) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    AP_BulkGetServerDataLocked(request);
}

void AP_GetServerData(AP_GetServerDataRequest* request) {
    std::string multiworldPayload;
    std::vector<Json::Value> offlineOps;
    {
        std::lock_guard<std::mutex> lock(ap_state_mutex);
        AP_BulkGetServerDataLocked(request);
        Json::Value req = Json::arrayValue;
        commitServerDataLocked(req, offlineOps);
        if (multiworld.load() && !req.empty()) {
            multiworldPayload = apWriteJsonCompact(req);
        }
    }
    dispatchOfflineOpsAndPayload(multiworldPayload, offlineOps);
}

std::string AP_GetPrivateServerDataPrefix() {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    return "APCpp" + std::to_string(ap_player_name_hash) + "APCpp" + std::to_string(ap_player_id) + "APCpp";
}

void AP_SendBounce(AP_Bounce bounce) {
    APSend(buildBouncePayload(bounce));
}

void AP_RegisterBouncedCallback(std::function<void(AP_Bounce)> f_bounced) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    bouncedfunc = std::move(f_bounced);
}

bool parse_response(std::string msg, std::string &request) {
    try {
        if (shutting_down.load()) {
            return false;
        }

        Json::Value root;
        if (!apParseJsonString(msg, root) || !root.isArray()) {
            printf("AP: Ignoring invalid or non-array server message.\n");
            return false;
        }

        Json::Value outgoing = Json::arrayValue;

        for (unsigned int i = 0; i < root.size(); i++) {
            if (shutting_down.load()) {
                return false;
            }
            const Json::Value& pkt = root[i];
            if (!pkt.isObject()) {
                continue;
            }
            const std::string cmd = jsonAsString(jsonField(pkt, "cmd"));

            if (cmd == "RoomInfo") {
                std::lock_guard<std::mutex> lock(ap_state_mutex);
                const Json::Value& versionObj = jsonField(pkt, "version");
                lib_room_info.version.major = jsonAsInt(jsonField(versionObj, "major"), 0);
                lib_room_info.version.minor = jsonAsInt(jsonField(versionObj, "minor"), 0);
                lib_room_info.version.build = jsonAsInt(jsonField(versionObj, "build"), 0);

                std::vector<std::string> serv_tags;
                const Json::Value& tagsArr = jsonField(pkt, "tags");
                if (tagsArr.isArray()) {
                    for (const auto& itr : tagsArr) {
                        serv_tags.push_back(jsonAsString(itr));
                    }
                }
                lib_room_info.tags = std::move(serv_tags);
                lib_room_info.password_required = jsonAsBool(jsonField(pkt, "password"), false);

                std::map<std::string, int> serv_permissions;
                const Json::Value& permsObj = jsonField(pkt, "permissions");
                if (permsObj.isObject()) {
                    for (const auto& itr : permsObj.getMemberNames()) {
                        serv_permissions[itr] = jsonAsInt(jsonField(permsObj, itr), 0);
                    }
                }
                lib_room_info.permissions = std::move(serv_permissions);
                lib_room_info.hint_cost = jsonAsInt(jsonField(pkt, "hint_cost"), 0);
                lib_room_info.location_check_points = jsonAsInt(jsonField(pkt, "location_check_points"), 0);

                std::map<std::string, std::string> serv_datapkg_checksums;
                const Json::Value& checksumsObj = jsonField(pkt, "datapackage_checksums");
                if (checksumsObj.isObject()) {
                    for (const auto& itr : checksumsObj.getMemberNames()) {
                        serv_datapkg_checksums[itr] = jsonAsString(jsonField(checksumsObj, itr));
                    }
                }
                lib_room_info.datapackage_checksums = std::move(serv_datapkg_checksums);
                lib_room_info.seed_name = jsonAsString(jsonField(pkt, "seed_name"));
                lib_room_info.time = jsonAsDouble(jsonField(pkt, "time"), 0.0);

                if (!auth.load()) {
                    ap_uuid = rando();
                    Json::Value req_t;
                    req_t["cmd"] = "Connect";
                    req_t["game"] = ap_game;
                    req_t["name"] = ap_player_name;
                    req_t["password"] = ap_passwd;
                    req_t["uuid"] = static_cast<Json::UInt64>(ap_uuid);
                    req_t["tags"] = Json::arrayValue;
                    req_t["version"]["major"] = client_version.major;
                    req_t["version"]["minor"] = client_version.minor;
                    req_t["version"]["build"] = client_version.build;
                    req_t["version"]["class"] = "Version";
                    req_t["items_handling"] = 7; // Full Remote
                    outgoing.append(req_t);
                }
            } else if (cmd == "Connected") {
                printf("AP: Authenticated\n");
                std::function<void()> clrCb;
                std::function<void(int64_t)> locCb;
                std::vector<int64_t> checkedLocs;
                std::vector<std::pair<std::function<void(int)>, int>> pendingIntSlotCbs;
                std::vector<std::pair<std::function<void(std::string)>, std::string>> pendingRawSlotCbs;
                std::vector<std::pair<std::function<void(std::map<int, int>)>, std::map<int, int>>> pendingMapSlotCbs;

                {
                    std::lock_guard<std::mutex> lock(ap_state_mutex);
                    ap_player_id = jsonAsInt(jsonField(pkt, "slot"), 0); // MUST be set before resetItemValues!
                    ap_player_team = jsonAsInt(jsonField(pkt, "team"), 0);

                    auth.store(false);
                    session_received_count = 0;
                    last_item_idx = 0;
                    resync_retrieved = !multiworld.load();
                    initial_sync_sent = false;
                    datapkg_outdated_games.clear();
                    enable_deathlink.store(false);
                    deathlink_amnesty = 0;
                    enable_breathlink.store(false);
                    cur_deathlink_amnesty = 0;

                    map_players.clear();
                    teams_set.clear();
                    seedDefaultServerPlayerLocked();

                    const Json::Value& playersArr = jsonField(pkt, "players");
                    const Json::Value& slotInfoObj = jsonField(pkt, "slot_info");
                    if (playersArr.isArray()) {
                        for (unsigned int j = 0; j < playersArr.size(); j++) {
                            const Json::Value& p = playersArr[j];
                            if (!p.isObject()) {
                                continue;
                            }
                            const int pTeam = jsonAsInt(jsonField(p, "team"), 0);
                            const int pSlot = jsonAsInt(jsonField(p, "slot"), 0);
                            AP_NetworkPlayer player = {
                                pTeam,
                                pSlot,
                                jsonAsString(jsonField(p, "name")),
                                jsonAsString(jsonField(p, "alias")),
                                jsonAsString(jsonField(jsonField(slotInfoObj, std::to_string(pSlot)), "game"))
                            };
                            map_players[{pTeam, pSlot}] = std::move(player);
                            teams_set.insert(pTeam);
                        }
                    }

                    const Json::Value& checkedArr = jsonField(pkt, "checked_locations");
                    if (checkedArr.isArray()) {
                        checkedLocs.reserve(checkedArr.size());
                        for (unsigned int j = 0; j < checkedArr.size(); j++) {
                            checkedLocs.push_back(jsonAsInt64(checkedArr[j], 0));
                        }
                    }

                    const Json::Value& slotData = jsonField(pkt, "slot_data");
                    if (slotData.isObject()) {
                        const bool dlFlag =
                            jsonAsBool(jsonField(slotData, "death_link"), false) ||
                            jsonAsBool(jsonField(slotData, "DeathLink"), false);
                        if (dlFlag && deathlinksupported.load()) {
                            enable_deathlink.store(true);
                        }
                        if (jsonAsBool(jsonField(slotData, "breath_link"), false) && breathlinksupported.load()) {
                            enable_breathlink.store(true);
                        }
                        const Json::Value& amnestyNode = jsonField(slotData, "death_link_amnesty");
                        const Json::Value& amnestyAltNode = jsonField(slotData, "DeathLink_Amnesty");
                        if (!amnestyNode.isNull()) {
                            deathlink_amnesty = (std::max)(0, jsonAsInt(amnestyNode, 0));
                        } else if (!amnestyAltNode.isNull()) {
                            deathlink_amnesty = (std::max)(0, jsonAsInt(amnestyAltNode, 0));
                        }
                        cur_deathlink_amnesty = deathlink_amnesty;

                        for (auto slot_itr = slotData.begin(); slot_itr != slotData.end(); ++slot_itr) {
                            const std::string key = slot_itr.key().asString();
                            if (auto it = map_slotdata_callback_int.find(key); it != map_slotdata_callback_int.end()) {
                                if (it->second) {
                                    pendingIntSlotCbs.emplace_back(it->second, jsonAsInt(*slot_itr, 0));
                                }
                            } else if (auto itRaw = map_slotdata_callback_raw.find(key); itRaw != map_slotdata_callback_raw.end()) {
                                if (itRaw->second) {
                                    pendingRawSlotCbs.emplace_back(itRaw->second, apWriteJsonCompact(*slot_itr));
                                }
                            } else if (auto itMap = map_slotdata_callback_mapintint.find(key); itMap != map_slotdata_callback_mapintint.end()) {
                                if (itMap->second && slot_itr->isObject()) {
                                    std::map<int, int> out;
                                    for (const auto& map_idx_itr : slot_itr->getMemberNames()) {
                                        try {
                                            size_t parsedChars = 0;
                                            const int parsedKey = std::stoi(map_idx_itr, &parsedChars);
                                            if (parsedChars == map_idx_itr.size()) {
                                                out[parsedKey] = jsonAsInt(jsonField(*slot_itr, map_idx_itr), 0);
                                            }
                                        } catch (...) {
                                            // Ignore non-integer keys in map<int,int> slot data
                                        }
                                    }
                                    pendingMapSlotCbs.emplace_back(itMap->second, std::move(out));
                                }
                            } else {
                                if (key != "death_link" && key != "death_link_amnesty" &&
                                    key != "DeathLink" && key != "DeathLink_Amnesty" &&
                                    key != "breath_link") {
                                    printf("AP: Warning: Unmapped slot data with key \"%s\"!\n", key.c_str());
                                }
                            }
                        }
                    }

                    clrCb = resetItemValues;
                    locCb = checklocfunc;
                }

                // Invoke user callbacks outside ap_state_mutex
                if (clrCb) {
                    clrCb();
                }
                if (locCb) {
                    for (int64_t loc_id : checkedLocs) {
                        locCb(loc_id);
                    }
                }
                for (const auto& entry : pendingIntSlotCbs) {
                    entry.first(entry.second);
                }
                for (const auto& entry : pendingRawSlotCbs) {
                    entry.first(entry.second);
                }
                for (const auto& entry : pendingMapSlotCbs) {
                    entry.first(entry.second);
                }

                if (shutting_down.load()) {
                    return false;
                }

                std::vector<Json::Value> offlineOps;
                {
                    std::lock_guard<std::mutex> lock(ap_state_mutex);
                    if (shutting_down.load()) {
                        return false;
                    }

                    if (gifting_supported.load()) {
                        // Order is important, Motherboxes must be retrieved before personal box for auto-rejection reasons
                        std::map<std::string, AP_DataType> giftMotherBoxKeys;
                        for (int team : teams_set) {
                            giftMotherBoxKeys.emplace("GiftBoxes;" + std::to_string(team), AP_DataType::Raw);
                        }
                        AP_SetNotifyLocked(giftMotherBoxKeys, true);
                        AP_SetNotifyLocked(
                            {{"GiftBox;" + std::to_string(ap_player_team) + ";" + std::to_string(ap_player_id), AP_DataType::Raw}},
                            true);
                    }

                    if (multiworld.load()) {
                        resync_serverdata_request = AP_GetServerDataRequest{};
                        resync_serverdata_request.key = "APCppLastRecv" + ap_player_name + std::to_string(ap_player_id);
                        resync_serverdata_request.value = &last_item_idx;
                        resync_serverdata_request.type = AP_DataType::Int;
                        AP_BulkGetServerDataLocked(&resync_serverdata_request);
                    }

                    commitServerDataLocked(outgoing, offlineOps);

                    if (multiworld.load()) {
                        // ConnectUpdate replaces the whole tag list, so all link tags must go out together.
                        Json::Value linkTags(Json::arrayValue);
                        if (enable_deathlink.load() && deathlinksupported.load()) {
                            linkTags.append("DeathLink");
                        }
                        if (enable_breathlink.load() && breathlinksupported.load()) {
                            linkTags.append("BreathLink");
                        }
                        if (!linkTags.empty()) {
                            Json::Value setlinktags;
                            setlinktags["cmd"] = "ConnectUpdate";
                            setlinktags["tags"] = linkTags;
                            outgoing.append(setlinktags);
                        }

                        for (const auto& game_pkg : lib_room_info.datapackage_checksums) {
                            if (!loadDataPkgLocked(game_pkg.first, game_pkg.second)) {
                                datapkg_outdated_games.insert(game_pkg.first);
                            }
                        }

                        if (!datapkg_outdated_games.empty()) {
                            outgoing.append(buildGetDataPackageLocked());
                        } else {
                            maybeFinalizeAuthAndSyncLocked(outgoing);
                        }
                    } else {
                        resync_retrieved = true;
                        maybeFinalizeAuthAndSyncLocked(outgoing);
                    }
                }

                for (const Json::Value& op : offlineOps) {
                    resolveDataStorageOp(op);
                }
            } else if (cmd == "DataPackage") {
                std::lock_guard<std::mutex> lock(ap_state_mutex);
                cacheDataPkgsLocked(jsonField(pkt, "data"));
                if (!datapkg_outdated_games.empty()) {
                    outgoing.append(buildGetDataPackageLocked());
                } else {
                    maybeFinalizeAuthAndSyncLocked(outgoing);
                }
            } else if (cmd == "Retrieved") {
                std::lock_guard<std::mutex> lock(ap_state_mutex);
                const Json::Value& keysObj = jsonField(pkt, "keys");
                if (keysObj.isObject()) {
                    const std::string resyncKey = resync_serverdata_request.key;
                    for (const auto& itr : keysObj.getMemberNames()) {
                        auto mapIt = map_server_data.find(itr);
                        if (mapIt == map_server_data.end()) {
                            continue;
                        }
                        AP_GetServerDataRequest* target = mapIt->second;
                        const Json::Value& valNode = jsonField(keysObj, itr);
                        if (target == &resync_serverdata_request) {
                            if (valNode.isNull()) {
                                last_item_idx = 0;
                            } else {
                                const int val = jsonAsInt(valNode, 0);
                                last_item_idx = (val > 0) ? static_cast<uint32_t>(val) : 0;
                            }
                            resync_retrieved = true;
                            target->status = AP_RequestStatus::Done;
                        } else if (target != nullptr) {
                            if (target->value != nullptr) {
                                switch (target->type) {
                                    case AP_DataType::Int:
                                        *static_cast<int*>(target->value) = jsonAsInt(valNode, 0);
                                        break;
                                    case AP_DataType::Double:
                                        *static_cast<double*>(target->value) = jsonAsDouble(valNode, 0.0);
                                        break;
                                    case AP_DataType::Raw:
                                        *static_cast<std::string*>(target->value) = apWriteJsonCompact(valNode);
                                        break;
                                }
                            }
                            target->status = AP_RequestStatus::Done;
                        }
                        map_server_data.erase(mapIt);
                    }

                    if (multiworld.load() && !resync_retrieved && !resyncKey.empty()) {
                        auto resyncIt = map_server_data.find(resyncKey);
                        if (resyncIt != map_server_data.end() &&
                            (keysObj.empty() || map_server_data.size() == 1)) {
                            last_item_idx = 0;
                            resync_retrieved = true;
                            if (resyncIt->second != nullptr) {
                                resyncIt->second->status = AP_RequestStatus::Done;
                            }
                            map_server_data.erase(resyncIt);
                        }
                    }
                }
                maybeFinalizeAuthAndSyncLocked(outgoing);
            } else if (cmd == "SetReply") {
                bool callGift = false;
                std::string giftKey;
                std::string giftValRaw;
                std::string giftOrigValRaw;

                std::function<void(AP_SetReply)> replyCb;
                std::string replyKey;
                AP_DataType replyType = AP_DataType::Raw;
                int int_val = 0;
                int int_orig_val = 0;
                double dbl_val = 0.0;
                double dbl_orig_val = 0.0;
                std::string raw_val;
                std::string raw_orig_val;

                {
                    std::lock_guard<std::mutex> lock(ap_state_mutex);
                    const std::string key = jsonAsString(jsonField(pkt, "key"));
                    const Json::Value& valNode = jsonField(pkt, "value");
                    const Json::Value& origNode = jsonField(pkt, "original_value");

                    if (gifting_supported.load() && key.rfind("GiftBox", 0) == 0) {
                        callGift = true;
                        giftKey = key;
                        giftValRaw = apWriteJsonCompact(valNode);
                        giftOrigValRaw = apWriteJsonCompact(origNode);
                    }

                    if (setreplyfunc) {
                        replyCb = setreplyfunc;
                        replyKey = key;
                        auto typeIt = map_serverdata_typemanage.find(key);
                        replyType = (typeIt != map_serverdata_typemanage.end()) ? typeIt->second : AP_DataType::Raw;
                        switch (replyType) {
                            case AP_DataType::Int:
                                int_val = jsonAsInt(valNode, 0);
                                int_orig_val = jsonAsInt(origNode, 0);
                                break;
                            case AP_DataType::Double:
                                dbl_val = jsonAsDouble(valNode, 0.0);
                                dbl_orig_val = jsonAsDouble(origNode, 0.0);
                                break;
                            default:
                                raw_val = apWriteJsonCompact(valNode);
                                raw_orig_val = apWriteJsonCompact(origNode);
                                break;
                        }
                    }
                }

                // Invoke gifting handler and user SetReply callback outside ap_state_mutex
                if (callGift) {
                    AP_SetReply giftReply;
                    giftReply.key = giftKey;
                    giftReply.value = &giftValRaw;
                    giftReply.original_value = &giftOrigValRaw;
                    handleGiftAPISetReply(giftReply);
                }

                if (replyCb) {
                    AP_SetReply setreply;
                    setreply.key = replyKey;
                    switch (replyType) {
                        case AP_DataType::Int:
                            setreply.value = &int_val;
                            setreply.original_value = &int_orig_val;
                            break;
                        case AP_DataType::Double:
                            setreply.value = &dbl_val;
                            setreply.original_value = &dbl_orig_val;
                            break;
                        default:
                            setreply.value = &raw_val;
                            setreply.original_value = &raw_orig_val;
                            break;
                    }
                    replyCb(setreply);
                }
            } else if (cmd == "PrintJSON") {
                std::lock_guard<std::mutex> lock(ap_state_mutex);
                appendChatMessageFromPrintJsonLocked(pkt);
                if (!legacy_msg_queue_enabled.load()) {
                    continue;
                }

                const std::string printType = jsonAsString(jsonField(pkt, "type"));
                if (printType == "ItemSend" || printType == "ItemCheat") {
                    const int recvSlot = jsonAsInt(jsonField(pkt, "receiving"), 0);
                    AP_NetworkPlayer recv_player = getPlayerLocked(ap_player_team, recvSlot);
                    AP_NetworkPlayer self_player = getPlayerLocked(ap_player_team, ap_player_id);
                    if (recvSlot == ap_player_id ||
                        (!recv_player.alias.empty() && recv_player.alias == self_player.alias)) {
                        continue;
                    }
                    const Json::Value& itemObj = jsonField(pkt, "item");
                    AP_ItemSendMessage* msgObj = new AP_ItemSendMessage;
                    msgObj->type = AP_MessageType::ItemSend;
                    msgObj->item = getItemNameLocked(recv_player.game, jsonAsInt64(jsonField(itemObj, "item"), 0));
                    msgObj->recvPlayer = recv_player.alias;
                    msgObj->text = msgObj->item + std::string(" was sent to ") + msgObj->recvPlayer;
                    pushLegacyMessageLocked(msgObj);
                } else if (printType == "Hint") {
                    const Json::Value& itemObj = jsonField(pkt, "item");
                    AP_NetworkPlayer send_player = getPlayerLocked(ap_player_team, jsonAsInt(jsonField(itemObj, "player"), 0));
                    AP_NetworkPlayer recv_player = getPlayerLocked(ap_player_team, jsonAsInt(jsonField(pkt, "receiving"), 0));
                    AP_HintMessage* msgObj = new AP_HintMessage;
                    msgObj->type = AP_MessageType::Hint;
                    msgObj->item = getItemNameLocked(recv_player.game, jsonAsInt64(jsonField(itemObj, "item"), 0));
                    msgObj->sendPlayer = send_player.alias;
                    msgObj->recvPlayer = recv_player.alias;
                    msgObj->location = getLocationNameLocked(send_player.game, jsonAsInt64(jsonField(itemObj, "location"), 0));
                    msgObj->checked = jsonAsBool(jsonField(pkt, "found"), false);
                    msgObj->text = std::string("Item ") + msgObj->item + std::string(" from ") + msgObj->sendPlayer +
                        std::string(" to ") + msgObj->recvPlayer + std::string(" at ") + msgObj->location +
                        std::string(msgObj->checked ? " (Checked)" : " (Unchecked)");
                    pushLegacyMessageLocked(msgObj);
                } else if (printType == "Countdown") {
                    AP_CountdownMessage* msgObj = new AP_CountdownMessage;
                    msgObj->type = AP_MessageType::Countdown;
                    msgObj->timer = jsonAsInt(jsonField(pkt, "countdown"), 0);
                    const Json::Value& dataArr = jsonField(pkt, "data");
                    if (dataArr.isArray() && !dataArr.empty() && dataArr[0u].isObject()) {
                        msgObj->text = jsonAsString(jsonField(dataArr[0u], "text"));
                    }
                    pushLegacyMessageLocked(msgObj);
                } else {
                    AP_Message* msgObj = new AP_Message;
                    msgObj->text = "";
                    const Json::Value& dataArr = jsonField(pkt, "data");
                    if (dataArr.isArray()) {
                        for (const auto& itr : dataArr) {
                            if (!itr.isObject()) {
                                continue;
                            }
                            if (jsonAsString(jsonField(itr, "type")) == "player_id") {
                                const int slot = static_cast<int>(getNodeNumericValue(jsonField(itr, "text"), 0));
                                msgObj->text += getPlayerLocked(ap_player_team, slot).alias;
                            } else {
                                const std::string txt = jsonAsString(jsonField(itr, "text"));
                                if (!txt.empty()) {
                                    msgObj->text += txt;
                                }
                            }
                        }
                    }
                    pushLegacyMessageLocked(msgObj);
                }
            } else if (cmd == "LocationInfo") {
                std::vector<AP_NetworkItem> locations;
                std::function<void(std::vector<AP_NetworkItem>)> locInfoCb;
                {
                    std::lock_guard<std::mutex> lock(ap_state_mutex);
                    const Json::Value& locsArr = jsonField(pkt, "locations");
                    if (locsArr.isArray()) {
                        locations.reserve(locsArr.size());
                        for (unsigned int j = 0; j < locsArr.size(); j++) {
                            const Json::Value& locObj = locsArr[j];
                            if (!locObj.isObject()) {
                                continue;
                            }
                            AP_NetworkItem item;
                            item.item = jsonAsInt64(jsonField(locObj, "item"), 0);
                            item.location = jsonAsInt64(jsonField(locObj, "location"), 0);
                            AP_NetworkPlayer player = getPlayerLocked(ap_player_team, jsonAsInt(jsonField(locObj, "player"), 0));
                            item.player = player.slot;
                            item.flags = jsonAsInt(jsonField(locObj, "flags"), 0);
                            item.itemName = getItemNameLocked(player.game, item.item);
                            item.locationName = getLocationNameLocked(ap_game, item.location);
                            item.playerName = player.alias;
                            locations.push_back(std::move(item));
                        }
                    }
                    locInfoCb = locinfofunc;
                }
                if (locInfoCb) {
                    locInfoCb(std::move(locations));
                } else {
                    printf("AP: Received LocationInfo but no handler registered!\n");
                }
            } else if (cmd == "ReceivedItems") {
                struct PendingItemRecv {
                    int64_t itemId;
                    std::string senderAlias;
                    std::string itemDisplayName;
                    bool notify;
                    int32_t networkIndex;
                };

                std::vector<PendingItemRecv> pendingItems;
                std::function<void(int64_t, std::string, std::string, bool, int32_t)> recvCb;
                std::vector<Json::Value> offlineOps;

                {
                    std::lock_guard<std::mutex> lock(ap_state_mutex);
                    // Ignore initial Connect burst ReceivedItems before resync/datapackage completes;
                    // Sync will request the authoritative index=0 list once ready.
                    if (multiworld.load() && !initial_sync_sent) {
                        continue;
                    }

                    const Json::Value& itemsArr = jsonField(pkt, "items");
                    if (!itemsArr.isArray()) {
                        continue;
                    }
                    const int item_idx = jsonAsInt(jsonField(pkt, "index"), 0);
                    if (item_idx < 0) {
                        if (multiworld.load()) {
                            Json::Value syncReq;
                            syncReq["cmd"] = "Sync";
                            outgoing.append(syncReq);
                        }
                        continue;
                    }

                    const uint32_t start_idx = static_cast<uint32_t>(item_idx);
                    const uint32_t item_count = static_cast<uint32_t>(itemsArr.size());

                    if (start_idx > 0 && start_idx > session_received_count) {
                        // Gap detected: request authoritative full resync from server.
                        if (multiworld.load()) {
                            Json::Value syncReq;
                            syncReq["cmd"] = "Sync";
                            outgoing.append(syncReq);
                        }
                        continue;
                    }

                    const uint32_t prev_last_item_idx = last_item_idx;
                    for (uint32_t j = 0; j < item_count; j++) {
                        const uint32_t abs_idx = start_idx + j;
                        if (start_idx > 0 && abs_idx < session_received_count) {
                            // Overlapping item already processed in this session.
                            continue;
                        }
                        const Json::Value& itemObj = itemsArr[j];
                        if (!itemObj.isObject()) {
                            continue;
                        }
                        const int64_t item_id = jsonAsInt64(jsonField(itemObj, "item"), 0);
                        const bool notify = (start_idx == 0)
                            ? (prev_last_item_idx <= j && multiworld.load())
                            : true;
                        const AP_NetworkPlayer sender = getPlayerLocked(
                            ap_player_team,
                            jsonAsInt(jsonField(itemObj, "player"), 0));
                        const std::string itemDisplayName = getItemNameLocked(ap_game, item_id);

                        pendingItems.push_back({
                            item_id,
                            sender.alias,
                            itemDisplayName,
                            notify,
                            static_cast<int32_t>(abs_idx)
                        });

                        if (queueitemrecvmsg.load() && legacy_msg_queue_enabled.load() && notify) {
                            AP_ItemRecvMessage* msgObj = new AP_ItemRecvMessage;
                            msgObj->type = AP_MessageType::ItemRecv;
                            msgObj->item = itemDisplayName;
                            msgObj->sendPlayer = sender.alias;
                            msgObj->text = std::string("Received ") + msgObj->item + std::string(" from ") + msgObj->sendPlayer;
                            pushLegacyMessageLocked(msgObj);
                        }
                    }

                    if (start_idx == 0) {
                        session_received_count = item_count;
                        last_item_idx = item_count;
                    } else {
                        const uint32_t new_end = start_idx + item_count;
                        if (new_end > session_received_count) {
                            session_received_count = new_end;
                        }
                        if (new_end > last_item_idx) {
                            last_item_idx = new_end;
                        }
                    }

                    if (last_item_idx != prev_last_item_idx && !ap_player_name.empty()) {
                        int persistedLastIdx = static_cast<int>(last_item_idx);
                        AP_SetServerDataRequest persistReq;
                        persistReq.key = "APCppLastRecv" + ap_player_name + std::to_string(ap_player_id);
                        persistReq.operations = {{"replace", &persistedLastIdx}};
                        persistReq.default_value = nullptr;
                        persistReq.type = AP_DataType::Int;
                        persistReq.want_reply = false;
                        AP_BulkSetServerDataLocked(&persistReq, false);
                        commitServerDataLocked(outgoing, offlineOps);
                    }

                    recvCb = getitemfunc;
                }

                if (recvCb) {
                    for (const auto& entry : pendingItems) {
                        recvCb(entry.itemId, entry.senderAlias, entry.itemDisplayName, entry.notify, entry.networkIndex);
                    }
                }
                for (const Json::Value& op : offlineOps) {
                    resolveDataStorageOp(op);
                }
            } else if (cmd == "RoomUpdate") {
                std::vector<int64_t> checkedLocs;
                std::function<void(int64_t)> locCb;
                {
                    std::lock_guard<std::mutex> lock(ap_state_mutex);
                    const Json::Value& checkedArr = jsonField(pkt, "checked_locations");
                    if (checkedArr.isArray()) {
                        checkedLocs.reserve(checkedArr.size());
                        for (unsigned int j = 0; j < checkedArr.size(); j++) {
                            checkedLocs.push_back(jsonAsInt64(checkedArr[j], 0));
                        }
                    }
                    const Json::Value& playersArr = jsonField(pkt, "players");
                    if (playersArr.isArray()) {
                        for (const auto& itr : playersArr) {
                            if (!itr.isObject()) {
                                continue;
                            }
                            const int pTeam = jsonAsInt(jsonField(itr, "team"), ap_player_team);
                            const int pSlot = jsonAsInt(jsonField(itr, "slot"), -1);
                            if (pSlot < 0) {
                                continue;
                            }
                            const std::string pAlias = jsonAsString(jsonField(itr, "alias"));
                            const std::string pName = jsonAsString(jsonField(itr, "name"));
                            auto it = map_players.find({pTeam, pSlot});
                            if (it != map_players.end()) {
                                it->second.alias = pAlias;
                                if (!pName.empty()) {
                                    it->second.name = pName;
                                }
                            } else {
                                map_players[{pTeam, pSlot}] = AP_NetworkPlayer{pTeam, pSlot, pName, pAlias, ""};
                            }
                        }
                    }
                    locCb = checklocfunc;
                }
                if (locCb) {
                    for (int64_t loc_id : checkedLocs) {
                        locCb(loc_id);
                    }
                }
            } else if (cmd == "ConnectionRefused") {
                std::string errCopy;
                {
                    std::lock_guard<std::mutex> lock(ap_state_mutex);
                    auth.store(false);
                    refused.store(true);
                    last_connection_error.clear();
                    const Json::Value& errsArr = jsonField(pkt, "errors");
                    if (errsArr.isArray() && !errsArr.empty()) {
                        for (unsigned int j = 0; j < errsArr.size(); j++) {
                            if (j > 0) {
                                last_connection_error += ", ";
                            }
                            last_connection_error += jsonAsString(errsArr[j]);
                        }
                    }
                    if (last_connection_error.empty()) {
                        last_connection_error = "Connection refused by the server.";
                    }
                    errCopy = last_connection_error;
                }
                webSocket.disableAutomaticReconnection();
                printf("AP: Archipelago Server has refused connection: %s\n", errCopy.c_str());
                fflush(stdout);
            } else if (cmd == "Bounced") {
                std::function<void(AP_Bounce)> bounceCb;
                std::function<void(std::string, std::string)> deathCb;
                bool triggerDeath = false;
                std::string deathSource;
                std::string deathCause;
                std::function<void(std::string, std::string)> breathCb;
                std::string breathSource;
                std::string breathCause;

                std::vector<std::string> games;
                std::vector<std::string> slots;
                std::vector<std::string> tags;
                bool hasGames = false;
                bool hasSlots = false;
                bool hasTags = false;
                std::string bounceData;

                {
                    std::lock_guard<std::mutex> lock(ap_state_mutex);
                    bounceCb = bouncedfunc;
                    if (enable_breathlink.load() && recvbreath) {
                        const Json::Value& tagsArr = jsonField(pkt, "tags");
                        const Json::Value& dataObj = jsonField(pkt, "data");
                        if (tagsArr.isArray() && dataObj.isObject()) {
                            for (unsigned int j = 0; j < tagsArr.size(); j++) {
                                if (jsonAsString(tagsArr[j]) == "BreathLink") {
                                    breathSource = jsonAsString(jsonField(dataObj, "source"));
                                    if (breathSource != std::to_string(breathlink_id)) { // The server echoes our own Bounce back
                                        breathCb = recvbreath;
                                        breathCause = jsonAsString(jsonField(dataObj, "cause"));
                                    }
                                    break;
                                }
                            }
                        }
                    }
                    if (!enable_deathlink.load() && !bounceCb && !breathCb) {
                        continue;
                    }
                    if (!bounceCb) {
                        const Json::Value& tagsArr = jsonField(pkt, "tags");
                        const Json::Value& dataObj = jsonField(pkt, "data");
                        if (tagsArr.isArray() && dataObj.isObject()) {
                            for (unsigned int j = 0; j < tagsArr.size(); j++) {
                                if (enable_deathlink.load() && jsonAsString(tagsArr[j]) == "DeathLink") {
                                    const std::string source = jsonAsString(jsonField(dataObj, "source"));
                                    const std::string ownAlias = getPlayerLocked(ap_player_team, ap_player_id).alias;
                                    if ((!ap_player_name.empty() && source == ap_player_name) ||
                                        (!ownAlias.empty() && source == ownAlias)) {
                                        break; // Ignore self-echo DeathLink
                                    }
                                    deathlinkstat.store(true);
                                    if (recvdeath) {
                                        triggerDeath = true;
                                        deathCb = recvdeath;
                                        deathSource = source;
                                        deathCause = jsonAsString(jsonField(dataObj, "cause"));
                                    }
                                    break;
                                }
                            }
                        }
                    } else {
                        const Json::Value& gamesArr = jsonField(pkt, "games");
                        if (gamesArr.isArray()) {
                            hasGames = true;
                            for (unsigned int j = 0; j < gamesArr.size(); j++) {
                                games.push_back(jsonAsString(gamesArr[j]));
                            }
                        }
                        const Json::Value& slotsArr = jsonField(pkt, "slots");
                        if (slotsArr.isArray()) {
                            hasSlots = true;
                            for (unsigned int j = 0; j < slotsArr.size(); j++) {
                                slots.push_back(jsonAsString(slotsArr[j]));
                            }
                        }
                        const Json::Value& tagsArr = jsonField(pkt, "tags");
                        if (tagsArr.isArray()) {
                            hasTags = true;
                            for (unsigned int j = 0; j < tagsArr.size(); j++) {
                                tags.push_back(jsonAsString(tagsArr[j]));
                            }
                        }
                        bounceData = apWriteJsonCompact(jsonField(pkt, "data"));
                    }
                }

                if (breathCb) {
                    breathCb(breathSource, breathCause);
                }
                if (triggerDeath && deathCb) {
                    deathCb(deathSource, deathCause);
                } else if (bounceCb) {
                    AP_Bounce bounce;
                    bounce.games = hasGames ? &games : nullptr;
                    bounce.slots = hasSlots ? &slots : nullptr;
                    bounce.tags = hasTags ? &tags : nullptr;
                    bounce.data = std::move(bounceData);
                    bounceCb(bounce);
                }
            }
        }

        if (!outgoing.empty()) {
            request = apWriteJsonCompact(outgoing);
            return true;
        }
        return false;
    } catch (const std::exception& e) {
        printf("AP: Exception in parse_response: %s\n", e.what());
        return false;
    } catch (...) {
        printf("AP: Unknown exception in parse_response\n");
        return false;
    }
}

void WriteFileJSON(Json::Value val, std::string path) {
    if (path.empty()) {
        return;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return;
    }
    const std::string encoded = apWriteJsonCompact(val);
    out.write(encoded.data(), static_cast<std::streamsize>(encoded.size()));
    out.flush();
}

AP_NetworkPlayer getPlayer(int team, int slot) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    return getPlayerLocked(team, slot);
}

AP_NetworkPlayer getPlayer(int team, std::string name) {
    std::lock_guard<std::mutex> lock(ap_state_mutex);
    return getPlayerLocked(team, name);
}
