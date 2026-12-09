module Archipelago

// Static quest->location alias table for quest completion checks.
// Keep this explicit (no generated mappings) so game-side behavior is predictable.
public class APQuestLocationLookup {

    // Resolve the location check ID to send for a completed quest.
    // Returns an empty string when the quest should not emit a check.
    public static func ResolveLocationId(questId: String) -> String {
        if StrLen(questId) == 0 {
            return "";
        }

        // Lifepath intros all correspond to one Archipelago location.
        if StrCmp(questId, "q000_corpo") == 0
            || StrCmp(questId, "q000_nomad") == 0
            || StrCmp(questId, "q000_street_kid") == 0 {
            return "q000_street_kid";
        }

        // Endings all correspond to one Archipelago location.
        // When PL-Only completion goal (2) is active, base endings must not satisfy Ending Reached.
        let gameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(APConstants.GetAPGameStateName()) as APGameState;
        if IsDefined(gameState) && gameState.completionGoal == 2 {
            if StrCmp(questId, "q307_tomorrow") == 0 {
                return "q201_heir";
            }
            if StrCmp(questId, "q201_heir") == 0
                || StrCmp(questId, "q202_nomads") == 0
                || StrCmp(questId, "q203_legend") == 0
                || StrCmp(questId, "q204_reborn") == 0 {
                return "";
            }
        } else {
            if StrCmp(questId, "q201_heir") == 0
                || StrCmp(questId, "q202_nomads") == 0
                || StrCmp(questId, "q203_legend") == 0
                || StrCmp(questId, "q204_reborn") == 0
                || StrCmp(questId, "q307_tomorrow") == 0 {
                return "q201_heir";
            }
        }

        // Phantom Liberty Firestarter path split (Reed path completions).
        if StrCmp(questId, "q305_prison_convoy") == 0 {
            return "pl_split_quest_1";
        }
        if StrCmp(questId, "q305_bunker") == 0 {
            return "pl_split_quest_2";
        }
        if StrCmp(questId, "q305_border_crossing") == 0 {
            return "pl_split_quest_3";
        }

        // Songbird path: Killing Moon uses Active/Succeeded handlers in HandleJournalStateChange (APGameSystem).
        if StrCmp(questId, "q306_devils_bargain") == 0 {
            return "";
        }

        // Act 3 pre-Nocturne branches — intermediate quests, not tracked separately.
        if StrCmp(questId, "q113_rescuing_hanako") == 0
            || StrCmp(questId, "q113_corpo") == 0 {
            return "";
        }

        // Act 3 ending-path quests — epilogues (q201_heir aliases) cover "Ending Reached".
        if StrCmp(questId, "q114_01_nomad_initiation") == 0
            || StrCmp(questId, "q114_02_maglev_line_assault") == 0
            || StrCmp(questId, "q114_03_attack_on_arasaka_tower") == 0
            || StrCmp(questId, "q115_afterlife") == 0
            || StrCmp(questId, "q115_rogues_last_flight") == 0
            || StrCmp(questId, "q116_cyberspace") == 0
            || StrCmp(questId, "09_solo") == 0 {
            return "";
        }

        return questId;
    }

    // Extract a quest id from a journal path-like string.
    // Supports both slash styles because journal paths can be serialized either way.
    public static func ExtractQuestIdFromPath(pathValue: String) -> String {
        if StrLen(pathValue) == 0 {
            return "";
        }

        let questId: String = StrAfterLast(pathValue, "/");
        if StrLen(questId) > 0 {
            return questId;
        }

        return StrAfterLast(pathValue, "\\");
    }

    // Guards against sending unknown/non-world checks.
    public static func IsKnownLocationId(locationId: String) -> Bool {
        return APArchipelagoIdMappings.ResolveLocationAddress(locationId) >= 0l;
    }

    // Check whether all required conditions for the player's configured completion goal are satisfied.
    public static func IsGoalCompleted(questSystem: ref<QuestsSystem>, gameState: ref<APGameState>) -> Bool {
        if !IsDefined(questSystem) || questSystem.GetFact(n"ap_q201_heir") < 1 {
            return false;
        }

        if IsDefined(gameState) && gameState.completionGoal == 1 {
            let baseSideQuests: array<String> = APArchipelagoIdMappings.GetBaseSideQuestLocationIds();
            let i: Int32 = 0;
            while i < ArraySize(baseSideQuests) {
                let sqId: String = baseSideQuests[i];
                if questSystem.GetFact(StringToName(s"ap_\(sqId)")) < 1 {
                    return false;
                }
                i += 1;
            }

            if gameState.includePhantomLibertyDlc {
                let dlcSideQuests: array<String> = APArchipelagoIdMappings.GetDlcSideQuestLocationIds();
                let j: Int32 = 0;
                while j < ArraySize(dlcSideQuests) {
                    let dlcSqId: String = dlcSideQuests[j];
                    if questSystem.GetFact(StringToName(s"ap_\(dlcSqId)")) < 1 {
                        return false;
                    }
                    j += 1;
                }
            }
        }

        return true;
    }

    // Notify the AP server of goal completion once authenticated, goal config is initialized,
    // and all goal requirements are met (idempotent via ap_story_complete_sent).
    public static func TrySendGoalCompletion(questSystem: ref<QuestsSystem>, tcpService: ref<TCPClient>) -> Void {
        if !IsDefined(questSystem) || !IsDefined(tcpService) || !tcpService.IsConnected() {
            return;
        }

        let storyCompleteFact: CName = n"ap_story_complete_sent";
        if questSystem.GetFact(storyCompleteFact) >= 1 {
            return;
        }

        let gameState: ref<APGameState> = GameInstance.GetScriptableServiceContainer().GetService(APConstants.GetAPGameStateName()) as APGameState;
        if !IsDefined(gameState) || !gameState.completionGoalConfigInitialized {
            return;
        }

        if APQuestLocationLookup.IsGoalCompleted(questSystem, gameState) {
            if AP_StoryComplete() {
                questSystem.SetFact(storyCompleteFact, 1);
            }
        }
    }

    // Unified completion handler used by all quest completion hooks.
    public static func HandleSucceededQuest(questSystem: ref<QuestsSystem>, tcpService: ref<TCPClient>, questId: String) -> Void {
        if StrLen(questId) == 0 {
            return;
        }

        let locationId: String = APQuestLocationLookup.ResolveLocationId(questId);
        if StrLen(locationId) == 0 {
            return;
        }

        if !APQuestLocationLookup.IsKnownLocationId(locationId) {
            return;
        }

        APQuestLocationLookup.SendLocationCheck(questSystem, tcpService, locationId);
    }

    // Send a location check once (idempotent via ap_<locationId> quest facts).
    public static func SendLocationCheck(questSystem: ref<QuestsSystem>, tcpService: ref<TCPClient>, locationId: String) -> Void {
        if !IsDefined(questSystem) || !IsDefined(tcpService) || StrLen(locationId) == 0 {
            return;
        }

        let factName: CName = StringToName(s"ap_\(locationId)");
        if questSystem.GetFact(factName) >= 1 {
            return;
        }

        questSystem.SetFact(factName, 1);
        tcpService.SendCheck(locationId);

        // Notify the AP server of goal completion if all goal requirements are now met.
        APQuestLocationLookup.TrySendGoalCompletion(questSystem, tcpService);
    }

    // Fallback ending detection when entering the final holocall/credits scenario
    // (MenuScenario_FinalBoards). Some endings reach credits without firing a
    // JournalQuest Succeeded callback first, so detect the active/succeeded ending
    // quest and forward it (and re-check goal completion) when credits begin.
    public static func HandleFinalBoardsEntered(game: GameInstance) -> Void {
        let questSystem: ref<QuestsSystem> = GameInstance.GetQuestsSystem(game) as QuestsSystem;
        let tcpService: ref<TCPClient> = GameInstance.GetScriptableServiceContainer().GetService(APConstants.GetTCPClientName()) as TCPClient;
        if !IsDefined(questSystem) || !IsDefined(tcpService) {
            return;
        }

        let journalManager: ref<JournalManager> = GameInstance.GetJournalManager(game);
        let plEndingDetected: Bool = false;
        let baseEndingDetected: Bool = false;

        if IsDefined(journalManager) {
            let filter: JournalRequestStateFilter;
            filter.active = true;
            filter.succeeded = true;
            let context: JournalRequestContext;
            context.stateFilter = filter;
            let quests: array<wref<JournalEntry>>;
            journalManager.GetQuests(context, quests);

            for entry in quests {
                let quest: wref<JournalQuest> = entry as JournalQuest;
                if IsDefined(quest) {
                    let questId: String = ToString(quest.id);
                    if StrCmp(questId, "q307_tomorrow") == 0 {
                        plEndingDetected = true;
                        break;
                    }
                    if StrCmp(questId, "q201_heir") == 0
                        || StrCmp(questId, "q202_nomads") == 0
                        || StrCmp(questId, "q203_legend") == 0
                        || StrCmp(questId, "q204_reborn") == 0 {
                        baseEndingDetected = true;
                    }
                }
            }
        }

        if !plEndingDetected && !baseEndingDetected && questSystem.GetFact(n"ap_q307_before_tomorrow") >= 1 {
            plEndingDetected = true;
        }

        if plEndingDetected {
            APLogger.LogInfo("HandleFinalBoardsEntered: Phantom Liberty ending detected, forwarding q307_tomorrow");
            APQuestLocationLookup.HandleSucceededQuest(questSystem, tcpService, "q307_tomorrow");
        } else {
            APLogger.LogInfo("HandleFinalBoardsEntered: Ending credits entered, forwarding q201_heir");
            APQuestLocationLookup.HandleSucceededQuest(questSystem, tcpService, "q201_heir");
        }

        APQuestLocationLookup.TrySendGoalCompletion(questSystem, tcpService);
    }
}
