#include <cstdint>
#include <cstdio>
#include <functional>
#include <json/value.h>
#include <map>
#include <mutex>
#include <string>

extern Json::Value sp_save_root;
extern std::string sp_save_path;
extern std::mutex ap_sp_save_mutex;

extern const int AP_OFFLINE_SLOT;

std::string apWriteJsonCompact(const Json::Value& value);
void WriteFileJSON(Json::Value root, std::string path);
bool parse_response(std::string msg, std::string &request);

static void operation_replace(Json::Value& store, const std::string& key, const Json::Value& new_val) {
    store[key] = new_val;
}

static void operation_or(Json::Value& store, const std::string& key, const Json::Value& new_val) {
    // Semi-broken implementation. Assumes integer or bool values atm
    const Json::Value current = store.get(key, Json::nullValue);
    if (current.isInt64() && (new_val.isInt64() || new_val.isInt())) {
        int64_t value = current.asInt64();
        store[key] = value | new_val.asInt64();
    } else if (current.isBool() && new_val.isBool()) {
        bool value = current.asBool();
        store[key] = value || new_val.asBool();
    }
}

static void operation_default(Json::Value& store, const std::string& key, const Json::Value& new_val) {
    // Noop as default is set in resolveDataStorageOp.
    (void)store;
    (void)key;
    (void)new_val;
}

static const std::map<std::string, std::function<void(Json::Value&, const std::string&, const Json::Value&)>> known_operations = {
    {"replace", operation_replace},
    {"or", operation_or},
    {"default", operation_default},
};

void resolveDataStorageOp(Json::Value dataOp) {
    if (!dataOp.isObject()) {
        return;
    }

    const Json::Value cmdVal = dataOp.get("cmd", Json::nullValue);
    if (!cmdVal.isString()) {
        return;
    }
    const std::string cmd = cmdVal.asString();

    if (cmd == "Set") {
        const Json::Value keyVal = dataOp.get("key", Json::nullValue);
        if (!keyVal.isString()) {
            return;
        }
        const std::string key = keyVal.asString();

        Json::Value original_value;
        Json::Value new_value;
        Json::Value save_snapshot;
        std::string save_path;
        {
            std::lock_guard<std::mutex> lock(ap_sp_save_mutex);
            if (!sp_save_root.isObject()) {
                sp_save_root = Json::objectValue;
            }
            if (!sp_save_root["store"].isObject()) {
                sp_save_root["store"] = Json::objectValue;
            }
            Json::Value& store = sp_save_root["store"];
            original_value = store.get(key, Json::nullValue);
            const Json::Value defaultVal = dataOp.get("default", Json::nullValue);
            if (original_value.isNull() && !defaultVal.isNull()) {
                // Key not in store. Set default
                store[key] = defaultVal;
            }
            const Json::Value opsVal = dataOp.get("operations", Json::nullValue);
            if (opsVal.isArray()) {
                for (const Json::Value& atomicOp : opsVal) {
                    if (!atomicOp.isObject()) {
                        continue;
                    }
                    const Json::Value opNameVal = atomicOp.get("operation", Json::nullValue);
                    if (!opNameVal.isString()) {
                        continue;
                    }
                    const std::string operation_str = opNameVal.asString();
                    const Json::Value newVal = atomicOp.get("value", Json::nullValue);
                    auto opIt = known_operations.find(operation_str);
                    if (opIt != known_operations.end()) {
                        opIt->second(store, key, newVal);
                    } else {
                        printf("AP: Unimplement Datastore operation \"%s\" in offline session!\n", operation_str.c_str());
                    }
                }
            }
            new_value = store.get(key, Json::nullValue);
            save_snapshot = sp_save_root;
            save_path = sp_save_path;
        }

        if (!save_path.empty()) {
            WriteFileJSON(save_snapshot, save_path);
        }

        const Json::Value wantReplyVal = dataOp.get("want_reply", false);
        if (wantReplyVal.isBool() && wantReplyVal.asBool()) {
            Json::Value fake_msg = Json::arrayValue;
            std::string req;
            fake_msg[0]["cmd"] = "SetReply";
            fake_msg[0]["key"] = key;
            fake_msg[0]["value"] = new_value;
            fake_msg[0]["original_value"] = original_value;
            fake_msg[0]["slot"] = AP_OFFLINE_SLOT;
            parse_response(apWriteJsonCompact(fake_msg), req);
        }
    } else if (cmd == "Get") {
        const Json::Value keysVal = dataOp.get("keys", Json::nullValue);
        if (!keysVal.isArray()) {
            return;
        }
        Json::Value fake_msg = Json::arrayValue;
        std::string req;
        fake_msg[0]["cmd"] = "Retrieved";
        fake_msg[0]["keys"] = Json::objectValue;
        {
            std::lock_guard<std::mutex> lock(ap_sp_save_mutex);
            const Json::Value store = (sp_save_root.isObject() && sp_save_root["store"].isObject())
                ? sp_save_root["store"]
                : Json::Value(Json::objectValue);
            for (const Json::Value& key_v : keysVal) {
                if (!key_v.isString()) {
                    continue;
                }
                const std::string key = key_v.asString();
                fake_msg[0]["keys"][key] = store.get(key, Json::nullValue);
            }
        }
        parse_response(apWriteJsonCompact(fake_msg), req);
    }
}
