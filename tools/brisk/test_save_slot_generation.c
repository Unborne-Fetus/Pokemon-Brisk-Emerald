// Targeted host-side test of the production save metadata guard. No ROM, flash
// access or gameplay is required: cc -std=c99 -Wall -Werror -Iinclude
// tools/brisk/test_save_slot_generation.c -o /tmp/brisk-save-check
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t u32;
typedef bool bool32;
#define TRUE true
#define NUM_SAVE_SLOTS 2
#define NUM_SECTORS_PER_SLOT 14
#include "brisk_save_validation.h"

static struct BriskSaveSlotValidation fixture(u32 counter,u32 physical,u32 torn)
{
    struct BriskSaveSlotValidation result={0};
    for (u32 i=0;i<NUM_SECTORS_PER_SLOT;i++)
        BriskRecordSaveSector(&result,(i+5)%NUM_SECTORS_PER_SLOT,i==torn?counter-2:counter,physical);
    return result;
}
int main(void)
{
    struct BriskSaveSlotValidation good0=fixture(20,0,99), good1=fixture(21,1,99);
    assert(BriskSaveSlotComplete(&good0)&&good0.counter==20);
    assert(BriskSaveSlotComplete(&good1)&&good1.counter==21);
    struct BriskSaveSlotValidation mixed=fixture(20,0,13),wrongParity=fixture(21,0,99);
    assert(!BriskSaveSlotComplete(&mixed)); // all IDs present but two generations
    assert(!BriskSaveSlotComplete(&wrongParity)); // checksums cannot protect counter parity
    struct BriskSaveSlotValidation duplicate={0};
    for(u32 i=0;i<14;i++)BriskRecordSaveSector(&duplicate,i==13?0:i,20,0);
    assert(!BriskSaveSlotComplete(&duplicate));
    struct BriskSaveSlotValidation wrap0=fixture(0,0,99),wrap1=fixture(UINT32_MAX,1,99);
    assert(BriskSaveSlotComplete(&wrap0)&&BriskSaveSlotComplete(&wrap1));
    return 0;
}
