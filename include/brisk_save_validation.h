#ifndef GUARD_BRISK_SAVE_VALIDATION_H
#define GUARD_BRISK_SAVE_VALIDATION_H

// Counter and physical slot are metadata not covered by the sector's checksum.
// A complete save is one generation of fourteen distinct sectors, not a mixture.
struct BriskSaveSlotValidation
{
    u32 flags;
    u32 counter;
    bool32 inconsistent;
};

static inline void BriskRecordSaveSector(struct BriskSaveSlotValidation *slot, u32 id, u32 counter, u32 physicalSlot)
{
    u32 bit = 1u << id;
    if ((counter % NUM_SAVE_SLOTS) != physicalSlot
     || (slot->flags != 0 && slot->counter != counter)
     || (slot->flags & bit))
        slot->inconsistent = TRUE;
    if (slot->flags == 0)
        slot->counter = counter;
    slot->flags |= bit;
}

static inline bool32 BriskSaveSlotComplete(const struct BriskSaveSlotValidation *slot)
{
    return !slot->inconsistent && slot->flags == (1u << NUM_SECTORS_PER_SLOT) - 1;
}

#endif
