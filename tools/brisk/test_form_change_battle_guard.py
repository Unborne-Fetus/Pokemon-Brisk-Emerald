"""Compile the exact production fallback and exercise it outside/inside battle."""
import pathlib
import subprocess
import tempfile

root = pathlib.Path(__file__).resolve().parents[2]
source = (root / "src/pokemon.c").read_text()
start = source.index("static struct PartyState *GetBattlerPartyStateByPokemon(")
end = source.index("bool32 TryBoxMonFormChange(", start)
case = r'''
#include <assert.h>
#include <stddef.h>
typedef int bool32;
#define TRUE 1
#define FALSE 0
#define PARTY_SIZE 6
#define assertf(cond,...) if (!(cond))
enum Species { SPECIES_NONE, SPECIES_EGG, COMPLETE, BASE, OTHER };
enum FormChanges { FORM_CHANGE_FAINT, FORM_CHANGE_END_BATTLE, FIELD, FORM_CHANGE_END_BATTLE_ENVIRONMENT };
enum BattleTrainer { PLAYER, OTHER_TRAINER };
enum { MON_DATA_SPECIES_OR_EGG, MON_DATA_SPECIES };
struct Pokemon { enum Species species, target; int changes; };
struct PartyState { enum Species changedSpecies; };
struct BattleStruct { struct PartyState partyState[2][PARTY_SIZE]; };
static struct Pokemon gParties[2][PARTY_SIZE];
static struct BattleStruct *gBattleStruct;
static struct Pokemon *GetTrainerParty(enum BattleTrainer t) { return gParties[t]; }
#define GetMonData(mon,...) ((mon)->species)
static enum Species GetFormChangeTargetSpecies(struct Pokemon *mon, enum FormChanges method)
{ (void)method; return mon->target; }
static void TryToSetBattleFormChangeMoves(struct Pokemon *mon, enum FormChanges method)
{ (void)mon; (void)method; }
static void SetMonData(struct Pokemon *mon, int what, enum Species *value)
{ (void)what; mon->species = *value; mon->changes++; }
static void TrySetDayLimitToFormChange(struct Pokemon *mon) { (void)mon; }
static void CalculateMonStats(struct Pokemon *mon) { (void)mon; }
''' + source[start:end] + r'''
int main(void)
{
    struct Pokemon *mon = &gParties[PLAYER][0];
    mon->species = COMPLETE;
    mon->target = SPECIES_NONE;
    assert(!TryFormChange(mon, FORM_CHANGE_FAINT, PLAYER));
    assert(!TryFormChange(mon, FORM_CHANGE_END_BATTLE, PLAYER));
    assert(mon->species == COMPLETE && mon->changes == 0);
    struct BattleStruct battle = {0};
    gBattleStruct = &battle;
    assert(!TryFormChange(mon, FORM_CHANGE_FAINT, PLAYER));
    battle.partyState[PLAYER][0].changedSpecies = BASE;
    assert(!TryFormChange(mon, FIELD, PLAYER));
    assert(!TryFormChange(mon, FORM_CHANGE_END_BATTLE_ENVIRONMENT, PLAYER));
    assert(TryFormChange(mon, FORM_CHANGE_END_BATTLE, PLAYER));
    assert(mon->species == BASE && mon->changes == 1);
    gBattleStruct = NULL;
    mon->target = OTHER;
    assert(TryFormChange(mon, FIELD, PLAYER));
    assert(mon->species == OTHER && mon->changes == 2);
    return 0;
}
'''
with tempfile.TemporaryDirectory() as d:
    c = pathlib.Path(d, "guard.c")
    exe = pathlib.Path(d, "guard")
    c.write_text(case)
    subprocess.run(["cc", "-std=c99", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("Production form-change guard: 10 assertions passed")
