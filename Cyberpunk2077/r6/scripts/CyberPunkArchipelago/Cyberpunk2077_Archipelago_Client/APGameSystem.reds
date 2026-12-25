module Archipelago

public class APGameSystem extends ScriptableSystem {
    private let tarotListenerId: Uint32 = 0u;

    // Cached handler references (initialized in OnAttach)
    private let inventoryHandler: ref<APInventoryHandler>;
    private let questHandler: ref<APQuestHandler>;
    private let districtManager: ref<APDistrictManager>;

    public func OnAttach() -> Void {
        // Cache handler references to avoid repeated container lookups
        let container: ref<ScriptableSystemsContainer> = this.GetGameInstance().GetScriptableSystemsContainer();
        this.inventoryHandler = container.Get(n"Archipelago.APInventoryHandler") as APInventoryHandler;
        this.questHandler = container.Get(n"Archipelago.APQuestHandler") as APQuestHandler;
        this.districtManager = container.Get(n"Archipelago.APDistrictManager") as APDistrictManager;
        APLogger.LogInfo("Cyberpunk 2077 Archipelago System Ready");
    }

    public func OnDetach() -> Void {
        let questSystem: ref<QuestsSystem> = GameInstance.GetQuestsSystem(this.GetGameInstance()) as QuestsSystem;
        if IsDefined(questSystem) && this.tarotListenerId != 0u {
            questSystem.UnregisterListener(n"mq033_grafitti_counter", this.tarotListenerId);
            this.tarotListenerId = 0u;
        }
        let journalManager: ref<JournalManager> = GameInstance.GetJournalManager(this.GetGameInstance());
        if IsDefined(journalManager) {
            journalManager.UnregisterScriptCallback(this, n"HandleJournalStateChange");
        }
    }

    public func SendSyncChecks() -> Void {
        let tcpClient: ref<TCPClient> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.TCPClient") as TCPClient;
        if !IsDefined(tcpClient){
            APLogger.LogError("Failed to get TCP client");
            return;
        }
        if !tcpClient.IsConnected() {
            return;
        }
        APLogger.LogInfo("Starting Check Sync With AP Server");
        let locations: array<String> = APArchipelagoIdMappings.GetAllLocationIds();
        this.HandleSyncCheck(locations);
    }

    public func HandleSyncCheck(locations: array<String>) -> Void {
        let questSystem: ref<QuestsSystem> = GameInstance.GetQuestsSystem(this.GetGameInstance()) as QuestsSystem;
        let tcpClient: ref<TCPClient> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.TCPClient") as TCPClient;
        if !IsDefined(questSystem) {
            APLogger.LogError("HandleSyncCheck: QuestsSystem is null - game world may not be fully loaded yet.");
            return;
        }
        if !IsDefined(tcpClient) {
            APLogger.LogError("HandleSyncCheck: TCPClient is null.");
            return;
        }
        APLogger.LogInfo("Starting Check Sync");
        for loc in locations {
            //APLogger.LogInfo(s"Checking: \(loc)");
            if questSystem.GetFact(StringToName(s"ap_\(loc)")) >= 1 {
               tcpClient.SendCheck(loc);
            }
        }
        if tcpClient.IsConnected() {
            APQuestLocationLookup.TrySendGoalCompletion(questSystem, tcpClient);
        }
        APLogger.LogInfo("Check Sync Complete");
    }

    public func IsPlayerReadyForInventory() -> Bool {
        if !IsDefined(this.inventoryHandler) || !IsDefined(this.questHandler) {
            return false;
        }
        let game: GameInstance = this.GetGameInstance();
        let playerSystem: ref<PlayerSystem> = GameInstance.GetPlayerSystem(game);
        if !IsDefined(playerSystem) {
            return false;
        }
        let player: ref<GameObject> = playerSystem.GetLocalPlayerMainGameObject();
        let transactionSystem: ref<TransactionSystem> = GameInstance.GetTransactionSystem(game);
        let questSystem: ref<QuestsSystem> = GameInstance.GetQuestsSystem(game) as QuestsSystem;
        return IsDefined(player) && IsDefined(transactionSystem) && IsDefined(questSystem);
    }

    public func SyncData() -> Void {
        let APGameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.APGameState") as APGameState;
        if !IsDefined(APGameState) {
            APLogger.LogDebug("APGameSystem: Cannot sync data - game state not available");
            return;
        }

        // Handlers are cached in OnAttach; ScriptableSystems (and this cache) are recreated on every
        // save load, so guard against SyncData running before OnAttach has resolved them.
        if !IsDefined(this.inventoryHandler) || !IsDefined(this.questHandler) {
            APLogger.LogDebug("APGameSystem: Cannot sync data - inventory/quest handler not available");
            return;
        }

        let gameStateItems: ref<APItemList> = APGameState.GetItems();
        APLogger.LogInfo(s"Starting Item Sync - \(ArraySize(gameStateItems.Items)) tracked item(s)");

        for item in gameStateItems.Items {
            // Try to get the item from the FactsDB
            let itemCountFromFact: Int32 = this.inventoryHandler.GetItemFactCount(item.itemID);
            let stateCount: Int32 = item.totalFromAP;

            // If state has more than local, give the difference to player
            if itemCountFromFact < stateCount {
                let difference: Int32 = stateCount - itemCountFromFact;

                // Route to appropriate handler based on item type
                if StrCmp(item.itemID, APConstants.GetMoneyItemId()) == 0 {
                    // Money/Eddies
                    if this.inventoryHandler.GiveEddies(difference) {
                        this.inventoryHandler.IncrementItemFact(item.itemID, difference);
                    }
                }
                else if APItemParser.IsQuestKey(item.itemID) {
                    // Quest keys (binary - just set to 1)
                    this.AddQuestKey(item.itemID);
                }
                else if APItemParser.IsProgressiveItem(item.itemID) {
                    // Progressive items (need special handling)
                    let i: Int32 = 0;
                    while i < difference {
                        if !this.HandleProgressiveItem(item.itemID) {
                            break;
                        }
                        i += 1;
                    }
                }
                else if APItemParser.IsDistrictToken(item.itemID) {
                    // District unlock tokens (binary - just unlock)
                    this.HandleDistrictUnlock(item.itemID);
                }
                else if APItemParser.IsWeaponAuthorization(item.itemID) {
                    // Weapon passes are quest-key style unlocks
                    this.HandleWeaponUnlock(item.itemID);
                }
                else {
                    // Regular inventory items
                    if this.inventoryHandler.GiveInventoryItem(item.itemID, difference) {
                        this.inventoryHandler.IncrementItemFact(item.itemID, difference);
                    }
                }
            }
        }

        // Always ensure Watson is unlocked as starting district
        this.questHandler.SetQuestKey(APConstants.GetWatsonAccessToken());
        this.ApplyDistrictRestrictionConfig();
        APLogger.LogInfo("Item Sync Complete");
    }

    public func ApplyDistrictRestrictionConfig() -> Void {
        let APGameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.APGameState") as APGameState;
        if !IsDefined(APGameState) {
            APLogger.LogDebug("APGameSystem: Cannot apply district config - game state not available");
            return;
        }

        if !APGameState.districtRestrictionConfigInitialized || !APGameState.restrictByMajorDistrict {
            return;
        }

        if !IsDefined(this.questHandler) {
            APLogger.LogDebug("APGameSystem: Cannot apply district config - quest handler not available");
            return;
        }

        this.questHandler.SetQuestKey(APConstants.GetWatsonAccessToken());

        if !APGameState.IsDistrictTokenGated(APConstants.GetWestbrookAccessToken()) {
            this.questHandler.SetQuestKey(APConstants.GetWestbrookAccessToken());
        }
        if !APGameState.IsDistrictTokenGated(APConstants.GetCityCenterAccessToken()) {
            this.questHandler.SetQuestKey(APConstants.GetCityCenterAccessToken());
        }
        if !APGameState.IsDistrictTokenGated(APConstants.GetHeywoodAccessToken()) {
            this.questHandler.SetQuestKey(APConstants.GetHeywoodAccessToken());
        }
        if !APGameState.IsDistrictTokenGated(APConstants.GetSantoDomingoAccessToken()) {
            this.questHandler.SetQuestKey(APConstants.GetSantoDomingoAccessToken());
        }
        if !APGameState.IsDistrictTokenGated(APConstants.GetPacificaAccessToken()) {
            this.questHandler.SetQuestKey(APConstants.GetPacificaAccessToken());
        }
        if !APGameState.IsDistrictTokenGated(APConstants.GetBadlandsAccessToken()) {
            this.questHandler.SetQuestKey(APConstants.GetBadlandsAccessToken());
        }
        if !APGameState.IsDistrictTokenGated(APConstants.GetDogtownAccessToken()) {
            this.questHandler.SetQuestKey(APConstants.GetDogtownAccessToken());
        }
    }

    public func HandleDistrictRestriction(district: String) -> Void {
        if IsDefined(this.districtManager) {
            this.districtManager.HandleDistrictRestriction(district);
        } else {
            APLogger.LogDebug("APGameSystem: District manager not available");
        }
    }

    public func HandleDistrictUnlock(district: String) -> Void {
        if IsDefined(this.districtManager) {
            this.districtManager.UnlockDistrict(district);
        } else {
            APLogger.LogDebug("APGameSystem: District manager not available");
        }
    }

    public func HandleWeaponUnlock(weaponAuth: String) -> Bool {
        // Weapon unlocks are handled via quest keys for pass-gated restrictions, so just add the quest key
        return this.AddQuestKey(weaponAuth);
    }

    public func GetDistrictUnlockStatus(district: String) -> Bool {
        if IsDefined(this.districtManager) {
            return this.districtManager.IsDistrictUnlocked(district);
        }
        return false;
    }

    public func RegisterTarotListener() -> Void {
        let questSystem: ref<QuestsSystem> = GameInstance.GetQuestsSystem(this.GetGameInstance()) as QuestsSystem;
        if !IsDefined(questSystem) {
            return;
        }
        if this.tarotListenerId != 0u {
            questSystem.UnregisterListener(n"mq033_grafitti_counter", this.tarotListenerId);
            this.tarotListenerId = 0u;
        }
        this.tarotListenerId = questSystem.RegisterListener(n"mq033_grafitti_counter", this, n"HandleTarotCollected");
    }

    public func SyncTarotFactsFromCounter() -> Void {
        let questSystem: ref<QuestsSystem> = GameInstance.GetQuestsSystem(this.GetGameInstance()) as QuestsSystem;
        if !IsDefined(questSystem) {
            return;
        }
        let count: Int32 = questSystem.GetFact(StringToName(APConstants.GetTarotCounterFact()));
        if count > 0 {
            this.SendTarotFound(count);
        }
    }

    public func HandleTarotCollected(value: Int32) -> Void {
        this.SendTarotFound(value);
    }

    public cb func HandleJournalStateChange(hash: Uint32, className: CName, notifyOption: JournalNotifyOption, changeType: JournalChangeType) -> Bool {
        if !Equals(className, n"gameJournalQuest") {
            return true;
        }

        let journalManager: ref<JournalManager> = GameInstance.GetJournalManager(this.GetGameInstance());
        let questSystem: ref<QuestsSystem> = GameInstance.GetQuestsSystem(this.GetGameInstance()) as QuestsSystem;
        let tcpService: ref<TCPClient> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.TCPClient") as TCPClient;
        if !IsDefined(journalManager) || !IsDefined(questSystem) || !IsDefined(tcpService) {
            return true;
        }

        let entry: wref<JournalEntry> = journalManager.GetEntry(hash);
        let quest: wref<JournalQuest> = entry as JournalQuest;
        if !IsDefined(quest) {
            return true;
        }

        let questId: String = ToString(quest.id);
        let state: gameJournalEntryState = journalManager.GetEntryState(entry);

        // Phantom Liberty path split: Songbird path — Killing Moon started -> Split Quest 1.
        if StrCmp(questId, "q306_devils_bargain") == 0 && Equals(state, gameJournalEntryState.Active) {
            APQuestLocationLookup.SendLocationCheck(questSystem, tcpService, "pl_split_quest_1");
            return true;
        }

        // Phantom Liberty path split: Songbird path — Killing Moon completed -> Split Quest 2 + 3.
        if StrCmp(questId, "q306_devils_bargain") == 0 && Equals(state, gameJournalEntryState.Succeeded) {
            APQuestLocationLookup.SendLocationCheck(questSystem, tcpService, "pl_split_quest_2");
            APQuestLocationLookup.SendLocationCheck(questSystem, tcpService, "pl_split_quest_3");
            return true;
        }

        // Aldecaldos camp relocates to Jackson Plains once "Queen of the Highway" completes,
        // making Stall 1 (pre-move camp ripperdoc) permanently unreachable. Release any
        // unchecked Stall 1 vendor checks so vendor-sanity runs never get stuck on them.
        if StrCmp(questId, APConstants.GetQueenOfTheHighwayQuestId()) == 0 && Equals(state, gameJournalEntryState.Succeeded) {
            APQuestLocationLookup.HandleSucceededQuest(questSystem, tcpService, questId);
            APGameSystem.ReleaseJacksonPlainsRipperdocStall1Checks(this.GetGameInstance());
            return true;
        }

        if Equals(state, gameJournalEntryState.Succeeded) {
            APLogger.LogDebug(s"HandleJournalStateChange completion: questId=\(questId)");
            APQuestLocationLookup.HandleSucceededQuest(questSystem, tcpService, questId);
        }

        return true;
    }

    // Aldecaldos camp relocates to Jackson Plains once "Queen of the Highway" completes,
    // making Stall 1 (pre-move camp ripperdoc) permanently unreachable. Idempotent and
    // safe to call from both the quest-completion hook and on spawn (e.g. after loading a
    // save where the quest was already finished before the player reconnected) — only
    // sends checks that are part of this run's vendor sanity stock and haven't already
    // been sent, and no-ops entirely until the camp has actually moved.
    public static func ReleaseJacksonPlainsRipperdocStall1Checks(game: GameInstance) -> Void {
        let questSystem: ref<QuestsSystem> = GameInstance.GetQuestsSystem(game) as QuestsSystem;
        let tcpService: ref<TCPClient> = GameInstance.GetScriptableServiceContainer().GetService(APConstants.GetTCPClientName()) as TCPClient;
        let gameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(APConstants.GetAPGameStateName()) as APGameState;
        if !IsDefined(questSystem) || !IsDefined(tcpService) || !IsDefined(gameState) {
            return;
        }
        if !gameState.vendorSanityEnabled {
            return;
        }

        let campMovedFact: CName = StringToName(s"ap_\(APConstants.GetQueenOfTheHighwayQuestId())");
        if questSystem.GetFact(campMovedFact) < 1 {
            // Camp hasn't moved yet — Stall 1 is still reachable normally.
            return;
        }

        let locationIds: array<String> = APConstants.GetJacksonPlainsRipperdocStall1LocationIds();
        for locationId in locationIds {
            if gameState.IsVendorCheckInRun(locationId) {
                APQuestLocationLookup.SendLocationCheck(questSystem, tcpService, locationId);
            }
        }
    }

    //Progressive Items
    public func HandleProgressiveItem(item: String) -> Bool {
        if !IsDefined(this.inventoryHandler) {
            APLogger.LogDebug("APGameSystem: Cannot handle progressive item - inventory handler not available");
            return false;
        }
        let progressionLevel: Int32 = this.inventoryHandler.GetItemFactCount(item) + 1;
        let resolvedItem: String = APItemProgression.GetProgressiveItem(item, progressionLevel);
        if StrLen(resolvedItem) == 0 {
            APLogger.LogWarning(s"APGameSystem: Unmapped progressive item \(item) at level \(progressionLevel)");
            return false;
        }
        if !this.AddInventoryItem(resolvedItem) {
            return false;
        }
        this.inventoryHandler.IncrementItemFact(item, 1);
        return true;
    }

    //Deathlink
    public func HandleDeathLink() -> Bool {
        let playerSystem: ref<PlayerSystem> = GameInstance.GetPlayerSystem(this.GetGameInstance());
        let player: ref<PlayerPuppet>;
        if IsDefined(playerSystem) {
            player = playerSystem.GetLocalPlayerMainGameObject() as PlayerPuppet;
        }
        let APGameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.APGameState") as APGameState;
        if !IsDefined(player) {
            APLogger.LogDebug("DeathLink: HandleDeathLink — player puppet not available");
            return false;
        }
        if !IsDefined(APGameState) {
            APLogger.LogDebug("DeathLink: HandleDeathLink — APGameState not available");
            return false;
        }

        if APGameState.diedFromDeathLink {
            APLogger.LogDebug("DeathLink: HandleDeathLink — already marked diedFromDeathLink, skipping ForceKill");
            return true;
        }

        APLogger.LogInfo("DeathLink: HandleDeathLink — applying ForceKill");
        APGameState.DiedFromDeathLink();
        StatusEffectHelper.ApplyStatusEffect(player, t"BaseStatusEffect.ForceKill");
        return true;
    }

    // Applies a received BreathLink. Returns false to retry on a later Pump tick.
    public func HandleBreathLink() -> Bool {
        let game: GameInstance = this.GetGameInstance();
        let timeSystem: ref<TimeSystem> = GameInstance.GetTimeSystem(game);
        if IsDefined(timeSystem) && timeSystem.IsPausedState() {
            return false;
        }

        let playerSystem: ref<PlayerSystem> = GameInstance.GetPlayerSystem(game);
        let player: ref<PlayerPuppet>;
        if IsDefined(playerSystem) {
            player = playerSystem.GetLocalPlayerMainGameObject() as PlayerPuppet;
        }
        let gameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.APGameState") as APGameState;
        // Exhaustion is momentary, so drop it instead of saving it up for the next spawn.
        if !IsDefined(player) || !IsDefined(gameState) || player.IsDead() {
            APLogger.LogInfo("BreathLink: inbound dropped - no living player");
            return true;
        }
        if StatusEffectSystem.ObjectHasStatusEffect(player, t"BaseStatusEffect.PlayerExhausted") {
            APLogger.LogInfo("BreathLink: inbound ignored - already exhausted");
            return true;
        }

        APLogger.LogInfo("BreathLink: inbound applied - draining stamina");
        gameState.exhaustedFromBreathLink = true;
        // Same request the game uses for stamina costs, so the usual regeneration delay applies.
        GameInstance.GetStatPoolsSystem(game).RequestChangingStatPoolValue(
            Cast<StatsObjectID>(player.GetEntityID()), gamedataStatPoolType.Stamina, -100.0, null, false, true
        );
        return true;
    }

    // For when the player receives a quest item from the Archipelago server.
    public func AddQuestKey(questKey: String) -> Bool {
        if IsDefined(this.questHandler) {
            return this.questHandler.SetQuestKey(questKey);
        }
        APLogger.LogDebug("APGameSystem: Quest handler not available");
        return false;
    }

    public func AddSkillPoint(skillPoint: String) -> Void {
        //let pds: ref<PlayerDevelopmentSystem> = PlayerDevelopmentSystem.GetInstance(GameInstance.GetPlayerSystem(this.GetGameInstance()) as GameObject);

    }

    // Delegate to inventory handler
    public func AddInventoryItem(item: String) -> Bool {
        if !IsDefined(this.inventoryHandler) {
            APLogger.LogDebug("APGameSystem: Inventory handler not available");
            return false;
        }
        if !this.inventoryHandler.GiveInventoryItem(item, 1) {
            return false;
        }
        this.inventoryHandler.IncrementItemFact(item, 1);
        return true;
    }

    // Delegate to inventory handler
    public func AddEddies(amount: Int32) -> Bool {
        if !IsDefined(this.inventoryHandler) {
            APLogger.LogDebug("APGameSystem: Inventory handler not available");
            return false;
        }
        if !this.inventoryHandler.GiveEddies(amount) {
            return false;
        }
        this.inventoryHandler.IncrementItemFact(APConstants.GetMoneyItemId(), amount);
        return true;
    }

    public func HasItem(itemID: String) -> Bool {
        let questSystem: ref<QuestsSystem> = GameInstance.GetQuestsSystem(this.GetGameInstance()) as QuestsSystem;
        if IsDefined(questSystem) && questSystem.GetFact(StringToName(itemID)) >= 1 {
            return true;
        }
        return false;
    }

    public func FeedItemsList(itemList: array<String>) -> Void {
        let APGameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.APGameState") as APGameState;

        if IsDefined(APGameState) {
            APGameState.items = new APItemList();
        }

        for item in itemList {
            if StrLen(item) > 0 {
                this.HandleItemSync(item, APGameState);
            }
        }

        APLogger.LogInfo(s"Synced \(ArraySize(itemList)) Items from AP Server");

        let tcpClient: ref<TCPClient> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.TCPClient") as TCPClient;
        if IsDefined(tcpClient) && IsDefined(APGameState) {
            // Send total NetworkItems count (not unique item types) to match Python's len(received_items)
            tcpClient.SendSyncCompleteResponse(APGameState.totalNetworkItemsReceived);
        }
    }

    // Re-applies an already-seen network item (i.e. one the server is resending on reconnect that
    // was already applied during a prior connection). This must never re-trigger one-shot effects
    // like traps, but progression state (quest keys, district tokens, weapon passes) is safe - and
    // necessary - to reconcile here, since it recovers grants that never made it into a quest fact
    // the first time (e.g. the item arrived before the world/quest system was ready).
    public func HandleItemSync(item: String, gameState: ref<APGameState>) -> Void {
        if !IsDefined(gameState) {
            return;
        }

        if !APItemParser.IsValidAPItem(item) {
            return;
        }

        APLogger.LogDebug(s"APGameSystem: Item received from AP server (sync): \(item)");

        // GetItems() lazily creates the list if needed, so this is never null.
        let items: ref<APItemList> = gameState.GetItems();

        // Increment NetworkItem counter for each item processed (matches Python's len(received_items))
        gameState.totalNetworkItemsReceived += 1;

        // Always add to persistent storage first so items can be re-synced on save load
        if APItemParser.IsQuestKey(item) {
            // Quest keys are tracked even though they're binary (0 or 1)
            items.AddItem(item, 1);
            this.AddQuestKey(item);
        }
        else if APItemParser.IsTrap(item) {
            // Re-sync should not re-trigger traps.
            APLogger.LogDebug(s"APGameSystem: Skipping trap replay during sync: \(item)");
        }
        else if APItemParser.IsEddies(item) {
            let amount: Int32 = APItemParser.ParseEddiesAmount(item);
            items.AddItem(APConstants.GetMoneyItemId(), amount);
        }
        else if APItemParser.IsInventoryItem(item) {
            let itemId: String = APItemParser.ParseInventoryItemId(item);
            items.AddItem(itemId, 1);
        }
        else if APItemParser.IsProgressiveItem(item) {
            // Track progressive items so they can be re-synced on save load
            items.AddItem(item, 1);
        }
        else if APItemParser.IsDistrictToken(item) {
            // Track district tokens so they can be re-synced on save load, and retry the unlock in
            // case the quest fact never got written the first time this item was received.
            items.AddItem(item, 1);
            this.HandleDistrictUnlock(item);
        }
        else if APItemParser.IsWeaponAuthorization(item) {
            items.AddItem(item, 1);
            this.HandleWeaponUnlock(item);
        }
        // Note: Skill points and traps not added as they're not fully implemented
    }

    public func HandleItemReceived(item: String) -> Bool {
        let APGameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.APGameState") as APGameState;

        if !APItemParser.IsValidAPItem(item) {
            return false;
        }

        APLogger.LogDebug(s"APGameSystem: Item received from AP server: \(item)");

        // GetItems() lazily creates the list if needed, so items is never null once gameState is defined.
        let items: ref<APItemList>;
        if IsDefined(APGameState) {
            items = APGameState.GetItems();
        }

        let granted: Bool = false;

        if APItemParser.IsQuestKey(item) {
            granted = this.AddQuestKey(item);
            if granted && IsDefined(items) {
                items.AddItem(item, 1);
            }
        }
        else if APItemParser.IsSkillPoint(item) {
            // Not implemented
            granted = true;
        }
        else if APItemParser.IsTrap(item) {
            let APTrapSystem: ref<APTrapSystem> = GameInstance.GetScriptableSystemsContainer(GetGameInstance()).Get(n"Archipelago.APTrapSystem") as APTrapSystem;
            if IsDefined(APTrapSystem) {
                APTrapSystem.DoTrap(item);
                granted = true;
            }
        }
        else if APItemParser.IsEddies(item) {
            let amount: Int32 = APItemParser.ParseEddiesAmount(item);
            if amount > 0 {
                granted = this.AddEddies(amount);
                if granted && IsDefined(items) {
                    items.AddItem(APConstants.GetMoneyItemId(), amount);
                }
            }
        }
        else if APItemParser.IsInventoryItem(item) {
            let itemId: String = APItemParser.ParseInventoryItemId(item);
            if StrLen(itemId) > 0 {
                granted = this.AddInventoryItem(itemId);
                if granted && IsDefined(items) {
                    items.AddItem(itemId, 1);
                }
            }
        }
        else if APItemParser.IsProgressiveItem(item) {
            granted = this.HandleProgressiveItem(item);
            if granted && IsDefined(items) {
                items.AddItem(item, 1);
            }
        }
        else if APItemParser.IsDistrictToken(item) {
            if IsDefined(this.districtManager) && IsDefined(this.questHandler) {
                this.HandleDistrictUnlock(item);
                granted = this.questHandler.HasQuestKey(item);
                if granted && IsDefined(items) {
                    items.AddItem(item, 1);
                }
            }
        }
        else if APItemParser.IsWeaponAuthorization(item) {
            granted = this.HandleWeaponUnlock(item);
            if granted && IsDefined(items) {
                items.AddItem(item, 1);
            }
        }

        if granted && IsDefined(APGameState) {
            // Increment NetworkItem counter for real-time items from queue worker
            APGameState.totalNetworkItemsReceived += 1;
        }

        return granted;
    }

    public func SendTarotFound(tarotNumber: Int32) -> Void {
        if tarotNumber <= 0 {
            return;
        }
        let maxTarot: Int32 = tarotNumber;
        if maxTarot > 26 {
            maxTarot = 26;
        }
        let questSystem: ref<QuestsSystem> = GameInstance.GetQuestsSystem(this.GetGameInstance()) as QuestsSystem;
        let tcpClient: ref<TCPClient> = GameInstance.GetScriptableServiceContainer().GetService(APConstants.GetTCPClientName()) as TCPClient;
        if !IsDefined(questSystem) || !IsDefined(tcpClient) {
            return;
        }
        let i: Int32 = 1;
        while i <= maxTarot {
            APQuestLocationLookup.SendLocationCheck(questSystem, tcpClient, s"\(APConstants.GetTarotCheckPrefix())\(i)");
            i += 1;
        }
    }

    public func HandleItemReceivedNotification(senderName: String, itemDisplayName: String) -> Void {
        APLogger.LogDebug(s"APGameSystem: HandleItemReceivedNotification called - sender: \(senderName), item: \(itemDisplayName)");
        let APGameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.APGameState") as APGameState;
        if !IsDefined(APGameState) {
            APLogger.LogError("APGameSystem: APGameState is null");
            return;
        }
        let phoneSystem: ref<APPhoneSystem> = APGameState.GetPhoneSystem();
        if !IsDefined(phoneSystem) {
            APLogger.LogError("APGameSystem: GetPhoneSystem() returned null");
            return;
        }
        let playerSystem: ref<PlayerSystem> = GameInstance.GetPlayerSystem(this.GetGameInstance());
        let player: ref<GameObject>;
        if IsDefined(playerSystem) {
            player = playerSystem.GetLocalPlayerMainGameObject();
        }
        APLogger.LogDebug(s"APGameSystem: Player defined: \(IsDefined(player))");
        phoneSystem.SendItemNotification(player, senderName, itemDisplayName);
    }
}

@wrapMethod(DistrictManager)
public final func Update(evt: ref<DistrictEnteredEvent>) -> Void {
    wrappedMethod(evt);
    let districtString: String = TDBID.ToStringDEBUG(evt.district);
    let APGameSystem: ref<APGameSystem> = GetGameInstance().GetScriptableSystemsContainer().Get(n"Archipelago.APGameSystem") as APGameSystem;
    if IsDefined(APGameSystem) {
        APGameSystem.HandleDistrictRestriction(districtString);
    }
    //APLogger.LogInfo(districtString);
}

// Making sure that the player is respawned before allowing another Deathlink call.
@wrapMethod(PlayerPuppet)
protected cb func OnMakePlayerVisibleAfterSpawn(evt: ref<EndGracePeriodAfterSpawn>) -> Bool {
    let result = wrappedMethod(evt);
    let APGameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.APGameState") as APGameState;
    // Local must not be named APGameSystem — that shadows the type and breaks static calls
    // (INVALID_STATIC_USE on ReleaseJacksonPlainsRipperdocStall1Checks).
    let gameSystem: ref<APGameSystem> = GetGameInstance().GetScriptableSystemsContainer().Get(n"Archipelago.APGameSystem") as APGameSystem;
    let tcpClient: ref<TCPClient> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.TCPClient") as TCPClient;
    //APLogger.LogInfo( s"Character Visible");
    if IsDefined(APGameState) {
        //APLogger.LogInfo( "AP Game State Defined");
        APGameState.HandlePlayerRespawn();

        // Defer district enforcement until the post-spawn item backlog (if connected) has been
        // fully drained by TCPClient.Pump - see APGameState.itemResyncPending. Must happen before
        // SyncData so any DistrictEnteredEvent firing immediately after spawn is already covered.
        if IsDefined(tcpClient) {
            tcpClient.OnPlayerSpawned();
        }

        if IsDefined(gameSystem) {
            if IsDefined(tcpClient) && tcpClient.IsConnected() {
                gameSystem.SyncData();
            }
            APNGPlusBridge.TryReleasePrologueChecksOnSpawn(GetGameInstance());
            APGameSystem.ReleaseJacksonPlainsRipperdocStall1Checks(GetGameInstance());
            gameSystem.SyncTarotFactsFromCounter();
            gameSystem.SendSyncChecks();
        } else {
            APNGPlusBridge.TryReleasePrologueChecksOnSpawn(GetGameInstance());
            APGameSystem.ReleaseJacksonPlainsRipperdocStall1Checks(GetGameInstance());
        }

        // Register the Archipelago phone contact on every spawn
        APLogger.LogDebug("OnSpawn: Attempting to register phone contact");
        let playerSystem: ref<PlayerSystem> = GameInstance.GetPlayerSystem(GetGameInstance());
        let player: ref<GameObject>;
        if IsDefined(playerSystem) {
            player = playerSystem.GetLocalPlayerMainGameObject();
        }
        let phoneSystem: ref<APPhoneSystem> = APGameState.GetPhoneSystem();
        APLogger.LogDebug(s"OnSpawn: Player defined: \(IsDefined(player)), phoneSystem defined: \(IsDefined(phoneSystem))");
        if IsDefined(player) && IsDefined(phoneSystem) {
            phoneSystem.RegisterContact(player);
        }
    }

    if IsDefined(gameSystem) {
        gameSystem.RegisterTarotListener();
    }

    let journalManager: ref<JournalManager> = GameInstance.GetJournalManager(GetGameInstance());
    if IsDefined(journalManager) && IsDefined(gameSystem) {
        journalManager.UnregisterScriptCallback(gameSystem, n"HandleJournalStateChange");
        journalManager.RegisterScriptCallback(gameSystem, n"HandleJournalStateChange", gameJournalListenerType.State);
    }

    return result;
}

// For sending DeathLinks
@wrapMethod(MenuScenario_Idle)
protected cb func OnShowDeathMenu() -> Bool {
    APLogger.LogDebug("DeathLink: OnShowDeathMenu hook fired");
    let APGameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.APGameState") as APGameState;
    if !IsDefined(APGameState) {
        APLogger.LogInfo("DeathLink: OnShowDeathMenu — APGameState undefined, cannot evaluate enableDeathLink");
        return wrappedMethod();
    }

    if !APGameState.enableDeathLink {
        APLogger.LogInfo(
            s"DeathLink: outbound blocked — enableDeathLink=false (native slot_data=\(AP_GetDeathLinkEnabled()))"
        );
        if APGameState.diedFromDeathLink {
            APGameState.HandlePlayerRespawn();
        }
        return wrappedMethod();
    }

    let tcpService: ref<TCPClient> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.TCPClient") as TCPClient;
    if APGameState.diedFromDeathLink {
        APLogger.LogInfo("DeathLink: outbound skipped — death was caused by inbound DeathLink");
        APGameState.HandlePlayerRespawn();
        return wrappedMethod();
    }

    if !IsDefined(tcpService) {
        APLogger.LogInfo("DeathLink: outbound blocked — TCPClient undefined");
        return wrappedMethod();
    }

    APLogger.LogInfo("DeathLink: OnShowDeathMenu — attempting outbound send");
    tcpService.SendDeathLink();
    return wrappedMethod();
}

// For sending BreathLinks. The game enters this state when the player runs out of stamina.
@wrapMethod(ExhaustedEvents)
protected final func OnEnter(stateContext: ref<StateContext>, scriptInterface: ref<StateGameScriptInterface>) -> Void {
    wrappedMethod(stateContext, scriptInterface);

    let gameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.APGameState") as APGameState;
    if !IsDefined(gameState) || !gameState.enableBreathLink {
        return;
    }
    if gameState.exhaustedFromBreathLink {
        APLogger.LogInfo("BreathLink: outbound skipped - exhaustion was caused by inbound BreathLink");
        gameState.exhaustedFromBreathLink = false;
        return;
    }

    let tcpClient: ref<TCPClient> = GameInstance.GetScriptableServiceContainer().GetService(n"Archipelago.TCPClient") as TCPClient;
    if IsDefined(tcpClient) {
        tcpClient.SendBreathLink();
    }
}

// Fallback ending detection when entering the ending credits/holocall boards
@wrapMethod(MenuScenario_FinalBoards)
protected cb func OnEnterScenario(prevScenario: CName, userData: ref<IScriptable>) -> Bool {
    let result: Bool = wrappedMethod(prevScenario, userData);
    APQuestLocationLookup.HandleFinalBoardsEntered(GetGameInstance());
    return result;
}
