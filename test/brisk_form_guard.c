#include "global.h"
#include "battle.h"
#include "brisk_options.h"
#include "event_data.h"
#include "malloc.h"
#include "pokemon.h"
#include "test/test.h"

TEST("Brisk form change protects missing battle snapshot and restores recorded form")
{
    struct BattleStruct *savedStruct = gBattleStruct;
    struct Pokemon *mon = &gParties[B_TRAINER_PLAYER][0];
    FlagClear(FLAG_BRISK_MEGA_MODE);
    CreateMon(mon, SPECIES_ZYGARDE_COMPLETE, 50, 31, OTID_STRUCT_PRESET(0));
    gBattleStruct = NULL;
    EXPECT(!TryFormChange(mon, FORM_CHANGE_FAINT, B_TRAINER_PLAYER));
    EXPECT(!TryFormChange(mon, FORM_CHANGE_END_BATTLE, B_TRAINER_PLAYER));
    EXPECT_EQ(GetMonData(mon, MON_DATA_SPECIES), SPECIES_ZYGARDE_COMPLETE);
    gBattleStruct = AllocZeroed(sizeof(*gBattleStruct));
    EXPECT(!TryFormChange(mon, FORM_CHANGE_FAINT, B_TRAINER_PLAYER));
    gBattleStruct->partyState[B_TRAINER_PLAYER][0].changedSpecies = SPECIES_ZYGARDE_10_POWER_CONSTRUCT;
    EXPECT(TryFormChange(mon, FORM_CHANGE_END_BATTLE, B_TRAINER_PLAYER));
    EXPECT_EQ(GetMonData(mon, MON_DATA_SPECIES), SPECIES_ZYGARDE_10_POWER_CONSTRUCT);
    Free(gBattleStruct);
    gBattleStruct = savedStruct;
}
