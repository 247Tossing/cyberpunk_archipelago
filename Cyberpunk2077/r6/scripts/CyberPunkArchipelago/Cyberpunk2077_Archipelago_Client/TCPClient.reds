module Archipelago

public class TCPClient extends ScriptableService {
    private let serverAddress: String = "archipelago.gg:38281";
    private let gameName: String = "Cyberpunk 2077";
    private let slotName: String = "Player1";
    private let password: String = "";
    private let initialized: Bool = false;
    private let lastConnectionError: String = "";
    private let chatMessages: array<String>;

    // Tracks APGameSystem availability across Pump ticks so we can log only on transitions
    // (Pump runs ~20x/sec, so logging every tick would flood scripting.log).
    private let lastGameSystemAvailableLogged: Bool = false;
    private let hasLoggedGameSystemAvailability: Bool = false;

    // Settle-tracking for APGameState.itemResyncPending (see ArmItemResyncPending). Counts Pump
    // ticks since pending was armed, and consecutive ticks with no item queue activity, so we know
    // when the post-spawn/connect backlog has finished draining and district enforcement can resume.
    private let ticksSincePendingSet: Int32 = 0;
    private let emptyPollStreakWhilePending: Int32 = 0;

    private let lastSlotDataRevision: Int32 = 0;
    private let hasSyncedSlotDataRevision: Bool = false;
    private let lastItemClearSequence: Int32 = 0;
    private let hasSyncedItemClearSequence: Bool = false;
    private let wasAuthenticatedWithGameSystem: Bool = false;
    private let deathLinkFlagTicks: Int32 = 0;
    private let breathLinkFlagTicks: Int32 = 0;

    private static func IsWhitespaceChar(ch: String) -> Bool {
        return StrCmp(ch, " ") == 0
            || StrCmp(ch, "\t") == 0
            || StrCmp(ch, "\n") == 0
            || StrCmp(ch, "\r") == 0;
    }

    private static func TrimWhitespace(value: String) -> String {
        let trimmed: String = value;
        while StrLen(trimmed) > 0 && TCPClient.IsWhitespaceChar(StrLeft(trimmed, 1)) {
            trimmed = StrRight(trimmed, StrLen(trimmed) - 1);
        }
        while StrLen(trimmed) > 0 && TCPClient.IsWhitespaceChar(StrRight(trimmed, 1)) {
            trimmed = StrLeft(trimmed, StrLen(trimmed) - 1);
        }
        return trimmed;
    }

    private static func BuildServerAddress(ip: String, port: Int32) -> String {
        let cleanIp: String = TCPClient.TrimWhitespace(ip);
        let lowerIp: String = StrLower(cleanIp);
        let hasScheme: Bool = false;
        let hostPart: String = cleanIp;

        if StrBeginsWith(lowerIp, "wss://") {
            hasScheme = true;
            hostPart = StrRight(cleanIp, StrLen(cleanIp) - 6);
        } else if StrBeginsWith(lowerIp, "ws://") {
            hasScheme = true;
            hostPart = StrRight(cleanIp, StrLen(cleanIp) - 5);
        }

        let authority: String = hostPart;
        let hasPath: Bool = StrContains(hostPart, "/");
        if hasPath {
            authority = StrBeforeFirst(hostPart, "/");
        }

        if StrBeginsWith(authority, "[") {
            if StrContains(authority, "]:") || hasPath {
                return cleanIp;
            }
            return s"\(cleanIp):\(port)";
        }

        let firstColon: Int32 = StrFindFirst(authority, ":");
        if firstColon >= 0 {
            let lastColon: Int32 = StrFindLast(authority, ":");
            if firstColon == lastColon || hasPath || hasScheme {
                return cleanIp;
            }
            return s"[\(cleanIp)]:\(port)";
        }

        if hasPath {
            return cleanIp;
        }
        return s"\(cleanIp):\(port)";
    }

    private func ResetLocalSessionState() -> Void {
        this.initialized = false;
        this.lastConnectionError = "";
        this.ClearChatMessages();
        this.lastSlotDataRevision = 0;
        this.hasSyncedSlotDataRevision = false;
        this.lastItemClearSequence = 0;
        this.hasSyncedItemClearSequence = false;
        this.wasAuthenticatedWithGameSystem = false;
        this.deathLinkFlagTicks = 0;
        this.ticksSincePendingSet = 0;
        this.breathLinkFlagTicks = 0;
        this.emptyPollStreakWhilePending = 0;
        let gameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(APConstants.GetAPGameStateName()) as APGameState;
        if IsDefined(gameState) {
            gameState.ResetSessionState();
        }
    }

    public func Configure(server: String, game: String, slot: String, pass: String) -> Void {
        this.serverAddress = server;
        this.gameName = game;
        this.slotName = slot;
        this.password = pass;
        this.initialized = AP_Initialize(this.serverAddress, this.gameName, this.slotName, this.password);
        if !this.initialized {
            this.lastConnectionError = AP_GetLastConnectionError();
            if StrLen(this.lastConnectionError) == 0 {
                this.lastConnectionError = "Failed to initialize Archipelago client.";
            }
        }
    }

    public func ConnectFromCET(ip: String, port: Int32, slotName: String, password: String) -> Void {
        // Always reset prior connection state so APBridge.Initialize doesn't early-return
        // on reconnect attempts (drops, refusals, or timeouts leave the native layer
        // initialized+started, which would otherwise make Initialize/Connect no-ops).
        AP_Disconnect();
        this.ResetLocalSessionState();

        let cleanIp: String = TCPClient.TrimWhitespace(ip);
        let cleanSlot: String = TCPClient.TrimWhitespace(slotName);

        if StrLen(cleanIp) == 0 {
            this.lastConnectionError = "Server host cannot be empty.";
            APLogger.LogInfo(s"TCPClient: ERROR - \(this.lastConnectionError)");
            return;
        }

        if port < 1 || port > 65535 {
            this.lastConnectionError = "Invalid port number. Must be between 1 and 65535.";
            APLogger.LogInfo(s"TCPClient: ERROR - \(this.lastConnectionError)");
            return;
        }

        if StrLen(cleanSlot) == 0 {
            this.lastConnectionError = "Slot name cannot be empty.";
            APLogger.LogInfo(s"TCPClient: ERROR - \(this.lastConnectionError)");
            return;
        }

        let serverTarget: String = TCPClient.BuildServerAddress(cleanIp, port);
        this.Configure(serverTarget, this.gameName, cleanSlot, password);
        if !this.initialized {
            APLogger.LogInfo(s"TCPClient: ERROR - \(this.lastConnectionError)");
            return;
        }

        if !AP_Connect() {
            this.lastConnectionError = AP_GetLastConnectionError();
            if StrLen(this.lastConnectionError) == 0 {
                this.lastConnectionError = "Failed to start Archipelago connection.";
            }
            APLogger.LogInfo(s"TCPClient: ERROR - \(this.lastConnectionError)");
        }
    }

    public func DisconnectFromCET() -> Void {
        AP_Disconnect();
        this.ResetLocalSessionState();
    }

    public func IsConnected() -> Bool {
        return AP_IsConnected();
    }

    public func GetConnectionStatusCode() -> Int32 {
        return AP_GetConnectionStatus();
    }

    public func GetLastConnectionError() -> String {
        let nativeError: String = AP_GetLastConnectionError();
        if StrLen(nativeError) > 0 {
            this.lastConnectionError = nativeError;
        }
        return this.lastConnectionError;
    }

    public func GetConnectionStatusMessage() -> String {
        let status: Int32 = AP_GetConnectionStatus();
        if status == 2 {
            return "Connected to Archipelago";
        }
        if status == 1 {
            return "Connected (auth pending)";
        }
        if status == 4 {
            return "Negotiating with server...";
        }
        if status == 3 {
            let errorMessage: String = this.GetLastConnectionError();
            if StrLen(errorMessage) > 0 {
                return s"Connection refused: \(errorMessage)";
            }
            return "Connection refused";
        }
        if this.initialized {
            return "Connecting...";
        }
        return "Not connected";
    }

    public func SendCheck(checkString: String) -> Void {
        if !this.IsConnected() {
            APLogger.LogInfo(s"TCPClient: Not connected, dropping check: \(checkString)");
            return;
        }

        let locationAddress: Int64 = APNativeMappings.ResolveLocationAddress(checkString);
        if locationAddress < 0l {
            APLogger.LogInfo(s"TCPClient: No location mapping for \(checkString)");
            return;
        }

        let sent: Bool = AP_SendLocationCheck(locationAddress);
        if !sent {
            APLogger.LogInfo(s"TCPClient: AP_SendLocationCheck failed for \(checkString)");
        }
    }

    public func SendDeathLink() -> Void {
        let message: String = s"\(this.slotName) died in Night City";
        if !this.IsConnected() {
            APLogger.LogInfo("DeathLink: SendDeathLink aborted — not connected to Archipelago");
            return;
        }

        APLogger.LogDebug(s"DeathLink: SendDeathLink calling native — cause=\"\(message)\", slot=\"\(this.slotName)\"");
        let sent: Bool = AP_SendDeathLink(message);
        if sent {
            APLogger.LogInfo(s"DeathLink: AP_SendDeathLink returned true (cause=\"\(message)\")");
            let said: Bool = AP_Say(message);
            if said {
                APLogger.LogInfo("DeathLink: announced death in chat");
            } else {
                APLogger.LogInfo("DeathLink: chat announce failed");
            }
        } else {
            APLogger.LogInfo("DeathLink: AP_SendDeathLink returned false — not sent (disabled, not ready, or absorbed by amnesty)");
        }
    }

    public func SendBreathLink() -> Void {
        if !this.IsConnected() {
            return;
        }
        if AP_SendBreathLink(s"\(this.slotName) ran out of stamina in Night City") {
            APLogger.LogInfo("BreathLink: sent");
        } else {
            APLogger.LogDebug("BreathLink: not sent (disabled, not ready, or on cooldown)");
        }
    }

    public func SendReadySignal() -> Void {
    }

    public func SendSyncCheckRequest() -> Void {
    }

    public func SendSyncCompleteResponse(currentCount: Int32) -> Void {
    }

    private func ClearChatMessages() -> Void {
        let empty: array<String>;
        this.chatMessages = empty;
    }

    private func PushChatMessage(rawMessageJson: String) -> Void {
        let currentCount: Int32 = ArraySize(this.chatMessages);
        if currentCount < 1000 {
            ArrayPush(this.chatMessages, rawMessageJson);
            return;
        }

        let trimmed: array<String>;
        let idx: Int32 = 1;
        while idx < currentCount {
            ArrayPush(trimmed, this.chatMessages[idx]);
            idx += 1;
        }
        ArrayPush(trimmed, rawMessageJson);
        this.chatMessages = trimmed;
    }

    public func GetChatMessageCount() -> Int32 {
        return ArraySize(this.chatMessages);
    }

    public func GetChatMessageJson(index: Int32) -> String {
        if index < 0 || index >= ArraySize(this.chatMessages) {
            return "";
        }
        return this.chatMessages[index];
    }

    public func SendChatFromCET(text: String) -> Bool {
        if !this.IsConnected() {
            return false;
        }

        if StrLen(text) == 0 {
            return false;
        }

        return AP_Say(text);
    }

    // Marks a district-enforcement deferral window: APDistrictManager.HandleDistrictRestriction will
    // not teleport the player while APGameState.itemResyncPending is set, since quest facts read
    // during this window may not yet reflect tokens the player already owns (the native item queue
    // is still being drained by Pump after a save load or fresh connect). Resets the settle counters
    // so Pump starts watching for the queue to go quiet again.
    private func ArmItemResyncPending() -> Void {
        let gameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.APGameState") as APGameState;
        if !IsDefined(gameState) {
            return;
        }
        if !gameState.IsItemResyncPending() {
            APLogger.LogDebug("TCPClient: Arming item resync pending - deferring district enforcement until item queue settles");
        }
        gameState.SetItemResyncPending(true);
        this.ticksSincePendingSet = 0;
        this.emptyPollStreakWhilePending = 0;
    }

    // Called once per spawn (from APGameSystem's OnMakePlayerVisibleAfterSpawn hook) so enforcement
    // is deferred as soon as possible after a save load, before any DistrictEnteredEvent can fire.
    public func OnPlayerSpawned() -> Void {
        if this.IsConnected() {
            this.ArmItemResyncPending();
        }
    }

    public func Pump() -> Void {
        AP_ProcessConnectionAttempt();
        if this.initialized {
            let status: Int32 = AP_GetConnectionStatus();
            let nativeError: String = AP_GetLastConnectionError();
            // APBridge::GetLastConnectionError suppresses transient websocket-level errors (e.g.
            // an errno/WSA-0 "Connect error: Success" during the wss:// -> ws:// retry/fallback
            // window) while a connect attempt is still active, only surfacing a non-empty error
            // once the attempt has genuinely ended (refused or timed out). Filter defensively here
            // too in case an older native build without that suppression is still installed - this
            // block previously latched `initialized = false` on the very first transient error,
            // which permanently stuck the UI on "DISCONNECTED - ... Connect error: Success" even
            // though the underlying retry/fallback would otherwise have succeeded.
            if status == 0 && StrLen(nativeError) > 0 && !StrContains(nativeError, "Success") {
                this.lastConnectionError = nativeError;
                this.initialized = false;
            }
        }

        // Fetched once up front and reused across slot-config mirroring, checked-location polling,
        // item draining, and item-resync-pending settle tracking.
        let game: GameInstance = GetGameInstance();
        let systems: ref<ScriptableSystemsContainer> = game.GetScriptableSystemsContainer();
        let gameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(APConstants.GetAPGameStateName()) as APGameState;
        let questSystem: ref<QuestsSystem> = GameInstance.GetQuestsSystem(game) as QuestsSystem;

        let gameSystem: ref<APGameSystem>;
        if IsDefined(systems) {
            gameSystem = systems.Get(n"Archipelago.APGameSystem") as APGameSystem;
        }
        let gameSystemAvailable: Bool = IsDefined(gameSystem);
        // Bool has no != overload in RedScript - use an XOR-style comparison.
        let gameSystemAvailabilityChanged: Bool = (gameSystemAvailable && !this.lastGameSystemAvailableLogged) || (!gameSystemAvailable && this.lastGameSystemAvailableLogged);
        if !this.hasLoggedGameSystemAvailability || gameSystemAvailabilityChanged {
            APLogger.LogDebug(s"TCPClient.Pump: APGameSystem availability changed -> \(gameSystemAvailable)");
            if !gameSystemAvailable {
                APLogger.LogDebug("TCPClient.Pump: item queue will not be polled/drained until a save is loaded");
            } else if this.IsConnected() {
                // The system can become available without a fresh spawn callback (e.g. it attaches
                // right as Pump runs). Defer enforcement here too, same as OnPlayerSpawned.
                APLogger.LogDebug("TCPClient.Pump: APGameSystem became available while connected - deferring district enforcement until item queue settles");
                this.ArmItemResyncPending();
            }
            this.lastGameSystemAvailableLogged = gameSystemAvailable;
            this.hasLoggedGameSystemAvailability = true;
        }

        // Apply item-clear resets and slot config received from the server (only when revised).
        if this.IsConnected() && IsDefined(gameState) {
            let clearSeq: Int32 = AP_GetItemClearSequence();
            if !this.hasSyncedItemClearSequence || clearSeq != this.lastItemClearSequence {
                gameState.ClearItems();
                this.ArmItemResyncPending();
                this.lastItemClearSequence = clearSeq;
                this.hasSyncedItemClearSequence = true;
            }

            let slotRev: Int32 = AP_GetSlotDataRevision();
            if !this.hasSyncedSlotDataRevision || slotRev != this.lastSlotDataRevision {
                let changed: Bool = gameState.SetDistrictRestrictionConfig(
                    AP_GetRestrictByMajorDistrict(),
                    AP_GetRestrictBySubDistrict(),
                    AP_GetDistrictTokenGatedMajorMask()
                );
                if changed {
                    let gatedSummary: String = gameState.GetGatedDistrictSummary();
                    let autoOpenSummary: String = gameState.GetAutoOpenDistrictSummary();
                    APLogger.LogInfo(
                        s"District restriction config received: major=\(gameState.restrictByMajorDistrict), sub=\(gameState.restrictBySubDistrict), gated=\(gatedSummary), auto_open=\(autoOpenSummary)"
                    );

                    if IsDefined(gameSystem) {
                        gameSystem.ApplyDistrictRestrictionConfig();
                    }
                }

                let weaponConfigChanged: Bool = gameState.SetWeaponRestrictionConfig(
                    AP_GetWeaponRestrictionType(),
                    AP_GetWeaponRestrictPistol(),
                    AP_GetWeaponRestrictMelee(),
                    AP_GetWeaponRestrictRifle(),
                    AP_GetWeaponRestrictSniper(),
                    AP_GetWeaponRestrictLmg(),
                    AP_GetWeaponRestrictShotgun(),
                    AP_GetWeaponRestrictSmg()
                );
                if weaponConfigChanged {
                    APLogger.LogInfo(
                        s"Weapon restriction config received: type=\(gameState.weaponRestrictionType), pistol=\(gameState.weaponRestrictPistol), melee=\(gameState.weaponRestrictMelee), rifle=\(gameState.weaponRestrictRifle), sniper=\(gameState.weaponRestrictSniper), lmg=\(gameState.weaponRestrictLmg), shotgun=\(gameState.weaponRestrictShotgun), smg=\(gameState.weaponRestrictSmg)"
                    );
                }

                let vendorChanged: Bool = gameState.SetVendorSanityData(
                    AP_GetVendorSanityEnabled(),
                    AP_GetVendorSanityStockLine()
                );
                if vendorChanged {
                    APLogger.LogInfo(
                        s"Vendor sanity data received: enabled=\(gameState.vendorSanityEnabled), slots=\(ToString(ArraySize(gameState.vendorSanityItems)))"
                    );
                    if gameState.vendorSanityEnabled && IsDefined(gameSystem) {
                        APGameSystem.ReleaseJacksonPlainsRipperdocStall1Checks(game);
                    }
                }

                let nativeDeathLinkEnabled: Bool = AP_GetDeathLinkEnabled();
                let deathLinkChanged: Bool = gameState.SetEnableDeathLink(nativeDeathLinkEnabled);
                if deathLinkChanged {
                    APLogger.LogInfo(s"DeathLink: config synced from slot_data — enabled=\(gameState.enableDeathLink)");
                }

                if gameState.SetEnableBreathLink(AP_GetBreathLinkEnabled()) {
                    APLogger.LogInfo(s"BreathLink: config synced from slot_data - enabled=\(gameState.enableBreathLink)");
                }

                let goalChanged: Bool = gameState.SetCompletionGoalConfig(
                    AP_GetCompletionGoal(),
                    AP_GetIncludePhantomLibertyDlc()
                );
                if goalChanged {
                    APLogger.LogInfo(
                        s"Completion goal config received: goal=\(gameState.completionGoal), include_dlc=\(gameState.includePhantomLibertyDlc)"
                    );
                }

                this.lastSlotDataRevision = slotRev;
                this.hasSyncedSlotDataRevision = true;
            }
        }

        if !this.IsConnected() || !IsDefined(gameSystem) {
            this.wasAuthenticatedWithGameSystem = false;
        } else {
            // Reconcile seed/slot identity before draining items so switching seeds or slots
            // resets ap_network_item_index cleanly without discarding v0.7.5 saves.
            let inventoryHandler: ref<APInventoryHandler>;
            if IsDefined(systems) {
                inventoryHandler = systems.Get(n"Archipelago.APInventoryHandler") as APInventoryHandler;
            }
            if IsDefined(inventoryHandler) {
                let sessionHash: Int32 = AP_GetSessionIdentityHash();
                let savedHash: Int32 = inventoryHandler.GetSessionIdentityHash();
                if sessionHash > 0 && savedHash != sessionHash {
                    if savedHash != 0 {
                        APLogger.LogInfo(
                            s"TCPClient: AP seed/slot identity changed (\(savedHash) -> \(sessionHash)); resetting ap_network_item_index"
                        );
                        inventoryHandler.SetLastNetworkItemIndex(0);
                    }
                    inventoryHandler.SetSessionIdentityHash(sessionHash);
                }
            }

            // On first authenticated tick with an active save, sync offline/prologue/camp/tarot
            // checks and evaluate goal completion in case checks finished while disconnected.
            if !this.wasAuthenticatedWithGameSystem && IsDefined(questSystem) {
                this.wasAuthenticatedWithGameSystem = true;
                this.ArmItemResyncPending();
                gameSystem.SyncTarotFactsFromCounter();
                APNGPlusBridge.TryReleasePrologueChecksOnSpawn(game);
                APGameSystem.ReleaseJacksonPlainsRipperdocStall1Checks(game);
                gameSystem.SendSyncChecks();
                APQuestLocationLookup.TrySendGoalCompletion(questSystem, this);
            }

            // Drain server-checked locations (e.g. from Connected/RoomUpdate/!collect) into FactsDB.
            if IsDefined(questSystem) {
                let checkedPolled: Int32 = 0;
                let anyCheckedResolved: Bool = false;
                while checkedPolled < 256 {
                    let checkedWireId: Int64 = AP_PollCheckedLocation();
                    if checkedWireId < 0l {
                        break;
                    }
                    checkedPolled += 1;
                    let resolvedLocId: String = APArchipelagoIdMappings.ResolveLocationIdFromAddress(checkedWireId);
                    if StrLen(resolvedLocId) > 0 {
                        let factName: CName = StringToName(s"ap_\(resolvedLocId)");
                        if questSystem.GetFact(factName) < 1 {
                            questSystem.SetFact(factName, 1);
                        }
                        anyCheckedResolved = true;
                    }
                }
                if anyCheckedResolved {
                    APQuestLocationLookup.TrySendGoalCompletion(questSystem, this);
                }
            }
        }

        // Poll item queue from APCpp in bounded batches only when authenticated and the player's
        // inventory/quest systems are ready, so items are never popped into a half-loaded world.
        let itemAppliedThisTick: Bool = false;
        if this.IsConnected() && IsDefined(gameSystem) && gameSystem.IsPlayerReadyForInventory() {
            let inventoryHandler: ref<APInventoryHandler>;
            if IsDefined(systems) {
                inventoryHandler = systems.Get(n"Archipelago.APInventoryHandler") as APInventoryHandler;
            }
            let processedThisTick: Int32 = 0;
            while processedThisTick < 64 {
                if !gameSystem.IsPlayerReadyForInventory() {
                    break;
                }
                let nextItemId: Int64 = AP_PollItemQueue();
                if nextItemId < 0l {
                    break;
                }
                processedThisTick += 1;

                let itemId: String = APNativeMappings.ResolveItemId(nextItemId);
                if StrLen(itemId) > 0 {
                    itemAppliedThisTick = true;
                    let networkIndex: Int32 = AP_GetPolledItemNetworkIndex();
                    let shouldNotify: Bool = AP_GetPolledItemShouldNotify();
                    let shouldGrant: Bool = true;

                    // If this item's network index is older than the last one we already applied
                    // live, the server is resending something we've already processed (typically on
                    // reconnect). Route it through the sync path instead of granting it again, so
                    // one-shot effects (traps) don't replay and inventory/eddies aren't duplicated -
                    // while still letting durable state (quest keys, district tokens) reconcile.
                    if networkIndex >= 0 && IsDefined(inventoryHandler) {
                        let lastProcessedIndex: Int32 = inventoryHandler.GetLastNetworkItemIndex();
                        if networkIndex < lastProcessedIndex {
                            shouldGrant = false;
                            if IsDefined(gameState) {
                                gameSystem.HandleItemSync(itemId, gameState);
                            }
                        }
                    }

                    if shouldGrant {
                        if gameSystem.HandleItemReceived(itemId) {
                            if networkIndex >= 0 && IsDefined(inventoryHandler) {
                                inventoryHandler.SetLastNetworkItemIndex(networkIndex + 1);
                            }

                            if shouldNotify {
                                let senderName: String = AP_GetPolledItemNotifySender();
                                if StrLen(senderName) == 0 {
                                    senderName = "Archipelago";
                                }
                                let itemDisplayName: String = AP_GetPolledItemNotifyDisplayName();
                                if StrLen(itemDisplayName) == 0 {
                                    itemDisplayName = itemId;
                                }
                                APLogger.LogDebug(s"TCPClient: Dispatching item notification - sender: \(senderName), item: \(itemDisplayName)");
                                gameSystem.HandleItemReceivedNotification(senderName, itemDisplayName);
                            }
                        } else {
                            APLogger.LogWarning(s"TCPClient: HandleItemReceived returned false for \(itemId) (networkIndex=\(networkIndex)); pausing queue drain");
                            break;
                        }
                    } else {
                        APLogger.LogDebug(s"TCPClient: Skipped already-processed AP item at network index \(ToString(networkIndex))");
                    }
                } else {
                    APLogger.LogDebug(s"TCPClient: No item mapping for AP item ID \(ToString(nextItemId))");
                }
            }
        }

        // Settle tracking for APGameState.itemResyncPending (see ArmItemResyncPending). Once the
        // item queue has gone quiet for a bit (or a hard timeout elapses as a safety net), re-run
        // SyncData once more to catch anything the backlog just delivered, then let district
        // enforcement resume.
        if IsDefined(gameState) && gameState.IsItemResyncPending() {
            this.ticksSincePendingSet += 1;
            if itemAppliedThisTick {
                this.emptyPollStreakWhilePending = 0;
            } else {
                this.emptyPollStreakWhilePending += 1;
            }

            let emptyPollSettleThreshold: Int32 = 40; // ~2s of no new items at ~20 Pump ticks/sec
            let pendingHardTimeoutTicks: Int32 = 600; // ~30s safety net so enforcement can't stay off forever
            if this.emptyPollStreakWhilePending >= emptyPollSettleThreshold || this.ticksSincePendingSet >= pendingHardTimeoutTicks {
                APLogger.LogInfo(
                    s"TCPClient.Pump: item queue settled (emptyPollStreak=\(this.emptyPollStreakWhilePending), ticksSincePending=\(this.ticksSincePendingSet)) - resuming district enforcement"
                );
                gameState.SetItemResyncPending(false);
                this.ticksSincePendingSet = 0;
                this.emptyPollStreakWhilePending = 0;
                if IsDefined(gameSystem) {
                    gameSystem.SyncData();
                }
            }
        }

        while AP_PollChatMessage() {
            let chatMessageJson: String = AP_GetPolledChatMessageJson();
            if StrLen(chatMessageJson) > 0 {
                this.PushChatMessage(chatMessageJson);
            }
        }

        if this.IsConnected() && AP_IsDeathLinkPending() {
            APLogger.LogDebug("DeathLink: inbound pending — attempting HandleDeathLink");
            let gameSystemDL: ref<APGameSystem>;
            if IsDefined(systems) {
                gameSystemDL = systems.Get(n"Archipelago.APGameSystem") as APGameSystem;
            }
            if !IsDefined(gameSystemDL) {
                APLogger.LogDebug("DeathLink: inbound deferred — APGameSystem undefined");
            } else if gameSystemDL.HandleDeathLink() {
                APLogger.LogInfo("DeathLink: inbound applied — clearing pending flag");
                AP_ClearDeathLink();
            } else {
                APLogger.LogDebug("DeathLink: inbound deferred — player or APGameState not ready");
            }
        }

        if this.IsConnected() && AP_IsBreathLinkPending() && (!IsDefined(gameSystem) || gameSystem.HandleBreathLink()) {
            AP_ClearBreathLink();
        }

        // Clear a stale exhaustedFromBreathLink if the drain never led to exhaustion (e.g. the
        // Unstoppable perk), so the player's next real exhaustion is still sent.
        if IsDefined(gameState) && gameState.exhaustedFromBreathLink {
            this.breathLinkFlagTicks += 1;
            if this.breathLinkFlagTicks >= 60 { // ~3s, same as the native send cooldown
                gameState.exhaustedFromBreathLink = false;
                this.breathLinkFlagTicks = 0;
            }
        } else {
            this.breathLinkFlagTicks = 0;
        }

        // Clear stale diedFromDeathLink if the player survived ForceKill (e.g. Second Heart / cutscene).
        if IsDefined(gameState) && gameState.diedFromDeathLink {
            this.deathLinkFlagTicks += 1;
            if this.deathLinkFlagTicks >= 200 {
                let playerSystem: ref<PlayerSystem> = GameInstance.GetPlayerSystem(game);
                let player: ref<PlayerPuppet>;
                if IsDefined(playerSystem) {
                    player = playerSystem.GetLocalPlayerMainGameObject() as PlayerPuppet;
                }
                if IsDefined(player) && !player.IsDead() {
                    APLogger.LogInfo("DeathLink: clearing stale diedFromDeathLink flag while player is alive");
                    gameState.HandlePlayerRespawn();
                    this.deathLinkFlagTicks = 0;
                }
            }
        } else {
            this.deathLinkFlagTicks = 0;
        }
    }
}
