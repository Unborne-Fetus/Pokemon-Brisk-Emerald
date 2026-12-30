#include "global.h"
#include "brisk_multisave.h"
#include "dynamax_adventure.h"
#include "agb_flash.h"
#include "gba/flash_internal.h"
#include "fieldmap.h"
#include "save.h"
#include "brisk_save_validation.h"
#include "task.h"
#include "decompress.h"
#include "load_save.h"
#include "overworld.h"
#include "hall_of_fame.h"
#include "pokemon_storage_system.h"
#include "string_util.h"
#include "trainer_hill.h"
#include "link.h"
#include "constants/game_stat.h"

static u16 CalculateChecksum(void *, u16);
static bool8 ReadFlashSector(u8, struct SaveSector *);
static u8 GetSaveValidStatus(const struct SaveSectorLocation *);
static u8 CopySaveSlotData(u16, struct SaveSectorLocation *);
static u8 TryWriteSector(u8, u8 *);
static u8 HandleWriteSector(u16, const struct SaveSectorLocation *);
static u8 HandleReplaceSector(u16, const struct SaveSectorLocation *);
static void CopyToSaveBlock3(u32, struct SaveSector *);
static void CopyFromSaveBlock3(u32, struct SaveSector *);
static void SavePokemonStorageExtension(void);
static bool8 LoadPokemonStorageExtension(void);
static void MigrateLegacyPokemonStorage(void);
static void RepairExpandedPokemonStorageMetadata(void);

// Divide save blocks into individual chunks to be written to flash sectors

/*
 * Sector Layout:
 *
 * Sectors 0 - 13:      Save Slot 1
 * Sectors 14 - 27:     Save Slot 2
 * Sectors 28 - 29:     Hall of Fame
 * Sector 30:           Trainer Hill
 * Sector 31:           Recorded Battle
 *
 * There are two save slots for saving the player's game data. We alternate between
 * them each time the game is saved, so that if the current save slot is corrupt,
 * we can load the previous one. We also rotate the sectors in each save slot
 * so that the same data is not always being written to the same sector. This
 * might be done to reduce wear on the flash memory, but I'm not sure, since all
 * 14 sectors get written anyway.
 *
 * See SECTOR_ID_* constants in save.h
 */

#define SAVEBLOCK_CHUNK(structure, chunkNum)                                   \
{                                                                              \
    chunkNum * SECTOR_DATA_SIZE,                                               \
    sizeof(structure) >= chunkNum * SECTOR_DATA_SIZE ?                         \
    min(sizeof(structure) - chunkNum * SECTOR_DATA_SIZE, SECTOR_DATA_SIZE) : 0 \
}

#define LEGACY_TOTAL_BOXES_COUNT 14
#define NUM_MAIN_STORAGE_SECTORS (SECTOR_ID_PKMN_STORAGE_END - SECTOR_ID_PKMN_STORAGE_START + 1)
#define NUM_STORAGE_EXTENSION_SECTORS (SECTORS_COUNT - SECTOR_ID_HOF_1)
#define STORAGE_EXTENSION_SECTOR_ID_BASE 0x100

// Layout used by saves created before Brisk Emerald expanded the PC to 20 boxes.
// This is used only to migrate the old metadata that followed box 14.
struct LegacyPokemonStorage
{
    u8 currentBox;
    struct BoxPokemon boxes[LEGACY_TOTAL_BOXES_COUNT][IN_BOX_COUNT];
    u8 boxNames[LEGACY_TOTAL_BOXES_COUNT][BOX_NAME_LENGTH + 1];
    u8 boxWallpapers[LEGACY_TOTAL_BOXES_COUNT];
    struct Pokemon fusions[MAX_FUSION_STORAGE];
};

static u16 GetLegacyPokemonStorageSectorSize(u16 sectorId)
{
    u32 chunk;
    u32 offset;

    if (sectorId < SECTOR_ID_PKMN_STORAGE_START || sectorId > SECTOR_ID_PKMN_STORAGE_END)
        return 0;

    chunk = sectorId - SECTOR_ID_PKMN_STORAGE_START;
    offset = chunk * SECTOR_DATA_SIZE;
    if (offset >= sizeof(struct LegacyPokemonStorage))
        return 0;

    return min(sizeof(struct LegacyPokemonStorage) - offset, SECTOR_DATA_SIZE);
}

static bool32 IsSaveSectorChecksumValidForSize(const struct SaveSector *sector, u16 size)
{
    return size != 0 && sector->checksum == CalculateChecksum((void *)sector->data, size);
}

struct
{
    u16 offset;
    u16 size;
} static const sSaveSlotLayout[NUM_SECTORS_PER_SLOT] =
{
    SAVEBLOCK_CHUNK(struct SaveBlock2, 0), // SECTOR_ID_SAVEBLOCK2

    SAVEBLOCK_CHUNK(struct SaveBlock1, 0), // SECTOR_ID_SAVEBLOCK1_START
    SAVEBLOCK_CHUNK(struct SaveBlock1, 1),
    SAVEBLOCK_CHUNK(struct SaveBlock1, 2),
    SAVEBLOCK_CHUNK(struct SaveBlock1, 3), // SECTOR_ID_SAVEBLOCK1_END

    SAVEBLOCK_CHUNK(struct PokemonStorage, 0), // SECTOR_ID_PKMN_STORAGE_START
    SAVEBLOCK_CHUNK(struct PokemonStorage, 1),
    SAVEBLOCK_CHUNK(struct PokemonStorage, 2),
    SAVEBLOCK_CHUNK(struct PokemonStorage, 3),
    SAVEBLOCK_CHUNK(struct PokemonStorage, 4),
    SAVEBLOCK_CHUNK(struct PokemonStorage, 5),
    SAVEBLOCK_CHUNK(struct PokemonStorage, 6),
    SAVEBLOCK_CHUNK(struct PokemonStorage, 7),
    SAVEBLOCK_CHUNK(struct PokemonStorage, 8), // SECTOR_ID_PKMN_STORAGE_END
};

// These will produce an error if a save struct is larger than the space
// alloted for it in the flash.
STATIC_ASSERT(sizeof(struct SaveBlock3) <= SAVE_BLOCK_3_CHUNK_SIZE * NUM_SECTORS_PER_SLOT, SaveBlock3FreeSpace);
STATIC_ASSERT(sizeof(struct SaveBlock2) <= SECTOR_DATA_SIZE, SaveBlock2FreeSpace);
STATIC_ASSERT(sizeof(struct SaveBlock1) <= SECTOR_DATA_SIZE * (SECTOR_ID_SAVEBLOCK1_END - SECTOR_ID_SAVEBLOCK1_START + 1), SaveBlock1FreeSpace);
STATIC_ASSERT(sizeof(struct PokemonStorage) <= SECTOR_DATA_SIZE * (NUM_MAIN_STORAGE_SECTORS + NUM_STORAGE_EXTENSION_SECTORS), PokemonStorageFreeSpace);

COMMON_DATA u16 gLastWrittenSector = 0;
COMMON_DATA u32 gLastSaveCounter = 0;
COMMON_DATA u16 gLastKnownGoodSector = 0;
COMMON_DATA u32 gDamagedSaveSectors = 0;
COMMON_DATA u32 gSaveCounter = 0;
COMMON_DATA struct SaveSector *gReadWriteSector = NULL; // Pointer to a buffer for reading/writing a sector
COMMON_DATA u16 gIncrementalSectorId = 0;
COMMON_DATA u16 gSaveFileStatus = 0;
COMMON_DATA MainCallback gGameContinueCallback = NULL;
COMMON_DATA struct SaveSectorLocation gRamSaveSectorLocations[NUM_SECTORS_PER_SLOT] = {0};
COMMON_DATA u16 gSaveAttemptStatus = 0;

EWRAM_DATA struct SaveSector gSaveDataBuffer = {0}; // Buffer used for reading/writing sectors

void ClearSaveData(void)
{
    u16 i;

    // Clear the full save two sectors at a time
    for (i = 0; i < SECTORS_COUNT / 2; i++)
    {
        EraseFlashSector(i);
        EraseFlashSector(i + SECTORS_COUNT / 2);
    }
}

void Save_ResetSaveCounters(void)
{
    gSaveCounter = 0;
    gLastWrittenSector = 0;
    gDamagedSaveSectors = 0;
}

static bool32 SetDamagedSectorBits(u8 op, u8 sectorId)
{
    bool32 retVal = FALSE;

    switch (op)
    {
    case ENABLE:
        gDamagedSaveSectors |= (1 << sectorId);
        break;
    case DISABLE:
        gDamagedSaveSectors &= ~(1 << sectorId);
        break;
    case CHECK: // unused
        if (gDamagedSaveSectors & (1 << sectorId))
            retVal = TRUE;
        break;
    }

    return retVal;
}

static u8 WriteSaveSectorOrSlot(u16 sectorId, const struct SaveSectorLocation *locations)
{
    u32 status;
    u16 i;

    gReadWriteSector = &gSaveDataBuffer;

    if (sectorId != FULL_SAVE_SLOT)
    {
        // A sector was specified, just write that sector.
        // This is never reached, FULL_SAVE_SLOT is always used instead.
        status = HandleWriteSector(sectorId, locations);
    }
    else
    {
        // No sector was specified, write full save slot.
        gLastKnownGoodSector = gLastWrittenSector; // backup the current written sector before attempting to write.
        gLastSaveCounter = gSaveCounter;
        gLastWrittenSector++;
        gLastWrittenSector = gLastWrittenSector % NUM_SECTORS_PER_SLOT;
        gSaveCounter++;
        status = SAVE_STATUS_OK;

        for (i = 0; i < NUM_SECTORS_PER_SLOT; i++)
            HandleWriteSector(i, locations);

        if (gDamagedSaveSectors)
        {
            // At least one sector save failed
            status = SAVE_STATUS_ERROR;
            gLastWrittenSector = gLastKnownGoodSector;
            gSaveCounter = gLastSaveCounter;
        }
    }

    return status;
}

static u8 HandleWriteSector(u16 sectorId, const struct SaveSectorLocation *locations)
{
    u16 i;
    u16 sector;
    u8 *data;
    u16 size;

    // Adjust sector id for current save slot
    sector = sectorId + gLastWrittenSector;
    sector %= NUM_SECTORS_PER_SLOT;
    sector += NUM_SECTORS_PER_SLOT * (gSaveCounter % NUM_SAVE_SLOTS);

    // Get current save data
    data = locations[sectorId].data;
    size = locations[sectorId].size;

    // Clear temp save sector
    for (i = 0; i < SECTOR_SIZE; i++)
        ((u8 *)gReadWriteSector)[i] = 0;

    // Set footer data
    gReadWriteSector->id = sectorId;
    gReadWriteSector->signature = SECTOR_SIGNATURE;
    gReadWriteSector->counter = gSaveCounter;

    // Copy current data to temp buffer for writing
    for (i = 0; i < size; i++)
        gReadWriteSector->data[i] = data[i];

    CopyFromSaveBlock3(sectorId, gReadWriteSector);

    gReadWriteSector->checksum = CalculateChecksum(data, size);

    return TryWriteSector(sector, gReadWriteSector->data);
}

static u8 TryWriteSector(u8 sector, u8 *data)
{
    if (ProgramFlashSectorAndVerify(sector, data)) // is damaged?
    {
        // Failed
        SetDamagedSectorBits(ENABLE, sector);
        return SAVE_STATUS_ERROR;
    }
    else
    {
        // Succeeded
        SetDamagedSectorBits(DISABLE, sector);
        return SAVE_STATUS_OK;
    }
}

static u32 RestoreSaveBackupVarsAndIncrement(const struct SaveSectorLocation *locations)
{
    gReadWriteSector = &gSaveDataBuffer;
    gLastKnownGoodSector = gLastWrittenSector;
    gLastSaveCounter = gSaveCounter;
    gLastWrittenSector++;
    gLastWrittenSector %= NUM_SECTORS_PER_SLOT;
    gSaveCounter++;
    gIncrementalSectorId = 0;
    gDamagedSaveSectors = 0;
    return 0;
}

static u32 RestoreSaveBackupVars(const struct SaveSectorLocation *locations)
{
    gReadWriteSector = &gSaveDataBuffer;
    gLastKnownGoodSector = gLastWrittenSector;
    gLastSaveCounter = gSaveCounter;
    gIncrementalSectorId = 0;
    gDamagedSaveSectors = 0;
    return 0;
}

static u8 HandleWriteIncrementalSector(u16 numSectors, const struct SaveSectorLocation *locations)
{
    u8 status;

    if (gIncrementalSectorId < numSectors - 1)
    {
        status = SAVE_STATUS_OK;
        HandleWriteSector(gIncrementalSectorId, locations);
        gIncrementalSectorId++;
        if (gDamagedSaveSectors)
        {
            status = SAVE_STATUS_ERROR;
            gLastWrittenSector = gLastKnownGoodSector;
            gSaveCounter = gLastSaveCounter;
        }
    }
    else
    {
        // Exceeded max sector, finished
        status = SAVE_STATUS_ERROR;
    }

    return status;
}

static u8 HandleReplaceSectorAndVerify(u16 sectorId, const struct SaveSectorLocation *locations)
{
    u8 status = SAVE_STATUS_OK;

    HandleReplaceSector(sectorId - 1, locations);

    if (gDamagedSaveSectors)
    {
        status = SAVE_STATUS_ERROR;
        gLastWrittenSector = gLastKnownGoodSector;
        gSaveCounter = gLastSaveCounter;
    }
    return status;
}

// Similar to HandleWriteSector, but fully erases the sector first, and skips writing the first signature byte
static u8 HandleReplaceSector(u16 sectorId, const struct SaveSectorLocation *locations)
{
    u16 i;
    u16 sector;
    u8 *data;
    u16 size;
    u8 status;

    // Adjust sector id for current save slot
    sector = sectorId + gLastWrittenSector;
    sector %= NUM_SECTORS_PER_SLOT;
    sector += NUM_SECTORS_PER_SLOT * (gSaveCounter % NUM_SAVE_SLOTS);

    // Get current save data
    data = locations[sectorId].data;
    size = locations[sectorId].size;

    // Clear temp save sector.
    for (i = 0; i < SECTOR_SIZE; i++)
        ((u8 *)gReadWriteSector)[i] = 0;

    // Set footer data
    gReadWriteSector->id = sectorId;
    gReadWriteSector->signature = SECTOR_SIGNATURE;
    gReadWriteSector->counter = gSaveCounter;

    // Copy current data to temp buffer for writing
    for (i = 0; i < size; i++)
        gReadWriteSector->data[i] = data[i];

    CopyFromSaveBlock3(sectorId, gReadWriteSector);

    gReadWriteSector->checksum = CalculateChecksum(data, size);

    // Erase old save data
    EraseFlashSector(sector);

    status = SAVE_STATUS_OK;

    // Write new save data up to signature field
    for (i = 0; i < SECTOR_SIGNATURE_OFFSET; i++)
    {
        if (ProgramFlashByte(sector, i, ((u8 *)gReadWriteSector)[i]))
        {
            status = SAVE_STATUS_ERROR;
            break;
        }
    }

    if (status == SAVE_STATUS_ERROR)
    {
        // Writing save data failed
        SetDamagedSectorBits(ENABLE, sector);
        return SAVE_STATUS_ERROR;
    }
    else
    {
        // Writing save data succeeded, write signature and counter
        status = SAVE_STATUS_OK;

        // Write signature (skipping the first byte) and counter fields.
        // The byte of signature that is skipped is instead written by WriteSectorSignatureByte or WriteSectorSignatureByte_NoOffset
        for (i = 0; i < SECTOR_SIZE - (SECTOR_SIGNATURE_OFFSET + 1); i++)
        {
            if (ProgramFlashByte(sector, SECTOR_SIGNATURE_OFFSET + 1 + i, ((u8 *)gReadWriteSector)[SECTOR_SIGNATURE_OFFSET + 1 + i]))
            {
                status = SAVE_STATUS_ERROR;
                break;
            }
        }

        if (status == SAVE_STATUS_ERROR)
        {
            // Writing signature/counter failed
            SetDamagedSectorBits(ENABLE, sector);
            return SAVE_STATUS_ERROR;
        }
        else
        {
            // Succeeded
            SetDamagedSectorBits(DISABLE, sector);
            return SAVE_STATUS_OK;
        }
    }
}

static u8 WriteSectorSignatureByte_NoOffset(u16 sectorId, const struct SaveSectorLocation *locations)
{
    // Adjust sector id for current save slot
    // This first line lacking -1 is the only difference from WriteSectorSignatureByte
    u16 sector = sectorId + gLastWrittenSector;
    sector %= NUM_SECTORS_PER_SLOT;
    sector += NUM_SECTORS_PER_SLOT * (gSaveCounter % NUM_SAVE_SLOTS);

    // Write just the first byte of the signature field, which was skipped by HandleReplaceSector
    if (ProgramFlashByte(sector, SECTOR_SIGNATURE_OFFSET, SECTOR_SIGNATURE & 0xFF))
    {
        // Sector is damaged, so enable the bit in gDamagedSaveSectors and restore the last written sector and save counter.
        SetDamagedSectorBits(ENABLE, sector);
        gLastWrittenSector = gLastKnownGoodSector;
        gSaveCounter = gLastSaveCounter;
        return SAVE_STATUS_ERROR;
    }
    else
    {
        // Succeeded
        SetDamagedSectorBits(DISABLE, sector);
        return SAVE_STATUS_OK;
    }
}

static u8 CopySectorSignatureByte(u16 sectorId, const struct SaveSectorLocation *locations)
{
    // Adjust sector id for current save slot
    u16 sector = sectorId + gLastWrittenSector - 1;
    sector %= NUM_SECTORS_PER_SLOT;
    sector += NUM_SECTORS_PER_SLOT * (gSaveCounter % NUM_SAVE_SLOTS);

    // Copy just the first byte of the signature field from the read/write buffer
    if (ProgramFlashByte(sector, SECTOR_SIGNATURE_OFFSET, ((u8 *)gReadWriteSector)[SECTOR_SIGNATURE_OFFSET]))
    {
        // Sector is damaged, so enable the bit in gDamagedSaveSectors and restore the last written sector and save counter.
        SetDamagedSectorBits(ENABLE, sector);
        gLastWrittenSector = gLastKnownGoodSector;
        gSaveCounter = gLastSaveCounter;
        return SAVE_STATUS_ERROR;
    }
    else
    {
        // Succeeded
        SetDamagedSectorBits(DISABLE, sector);
        return SAVE_STATUS_OK;
    }
}

static u8 WriteSectorSignatureByte(u16 sectorId, const struct SaveSectorLocation *locations)
{
    // Adjust sector id for current save slot
    u16 sector = sectorId + gLastWrittenSector - 1;
    sector %= NUM_SECTORS_PER_SLOT;
    sector += NUM_SECTORS_PER_SLOT * (gSaveCounter % NUM_SAVE_SLOTS);

    // Write just the first byte of the signature field, which was skipped by HandleReplaceSector
    if (ProgramFlashByte(sector, SECTOR_SIGNATURE_OFFSET, SECTOR_SIGNATURE & 0xFF))
    {
        // Sector is damaged, so enable the bit in gDamagedSaveSectors and restore the last written sector and save counter.
        SetDamagedSectorBits(ENABLE, sector);
        gLastWrittenSector = gLastKnownGoodSector;
        gSaveCounter = gLastSaveCounter;
        return SAVE_STATUS_ERROR;
    }
    else
    {
        // Succeeded
        SetDamagedSectorBits(DISABLE, sector);
        return SAVE_STATUS_OK;
    }
}

static u8 TryLoadSaveSlot(u16 sectorId, struct SaveSectorLocation *locations)
{
    u8 status;
    gReadWriteSector = &gSaveDataBuffer;
    if (sectorId != FULL_SAVE_SLOT)
    {
        // This function may not be used with a specific sector id
        status = SAVE_STATUS_ERROR;
    }
    else
    {
        status = GetSaveValidStatus(locations);
        CopySaveSlotData(FULL_SAVE_SLOT, locations);
    }

    return status;
}

// sectorId arg is ignored, this always reads the full save slot
static u8 CopySaveSlotData(u16 sectorId, struct SaveSectorLocation *locations)
{
    u16 i;
    u16 slotOffset = NUM_SECTORS_PER_SLOT * (gSaveCounter % NUM_SAVE_SLOTS);
    u16 id;

    for (i = 0; i < NUM_SECTORS_PER_SLOT; i++)
    {
        u16 copySize;
        bool32 checksumValid;

        ReadFlashSector(i + slotOffset, gReadWriteSector);

        id = gReadWriteSector->id;
        if (id >= NUM_SECTORS_PER_SLOT || gReadWriteSector->counter != gSaveCounter
         || gReadWriteSector->signature != SECTOR_SIGNATURE)
            continue;

        copySize = locations[id].size;
        checksumValid = IsSaveSectorChecksumValidForSize(gReadWriteSector, copySize);

        // The final PC sector in a 14-box save was shorter than it is now.
        // Accept its legacy checksum/size so all old box metadata survives the
        // one-time migration to the expanded 20-box layout.
        if (!checksumValid && id >= SECTOR_ID_PKMN_STORAGE_START && id <= SECTOR_ID_PKMN_STORAGE_END)
        {
            u16 legacySize = GetLegacyPokemonStorageSectorSize(id);
            if (IsSaveSectorChecksumValidForSize(gReadWriteSector, legacySize))
            {
                checksumValid = TRUE;
                copySize = legacySize;
            }
        }

        if (checksumValid)
        {
            if (id == 0)
                gLastWrittenSector = i;
            memset(locations[id].data, 0, locations[id].size);
            memcpy(locations[id].data, gReadWriteSector->data, copySize);
            CopyToSaveBlock3(id, gReadWriteSector);
        }
    }

    return SAVE_STATUS_OK;
}

static u8 GetSaveValidStatus(const struct SaveSectorLocation *locations)
{
    u16 i;
    struct BriskSaveSlotValidation slot1 = {0};
    struct BriskSaveSlotValidation slot2 = {0};
    bool8 signatureValid = FALSE;
    u8 saveSlot1Status;
    u8 saveSlot2Status;

    // Check save slot 1
    for (i = 0; i < NUM_SECTORS_PER_SLOT; i++)
    {
        ReadFlashSector(i, gReadWriteSector);
        if (gReadWriteSector->signature == SECTOR_SIGNATURE)
        {
            signatureValid = TRUE;
            u16 id = gReadWriteSector->id;
            bool32 checksumValid = FALSE;

            if (id < NUM_SECTORS_PER_SLOT)
            {
                checksumValid = IsSaveSectorChecksumValidForSize(gReadWriteSector, locations[id].size);
                if (!checksumValid && id >= SECTOR_ID_PKMN_STORAGE_START && id <= SECTOR_ID_PKMN_STORAGE_END)
                    checksumValid = IsSaveSectorChecksumValidForSize(gReadWriteSector, GetLegacyPokemonStorageSectorSize(id));
            }

            if (checksumValid)
            {
                BriskRecordSaveSector(&slot1, id, gReadWriteSector->counter, 0);
            }
        }
    }

    if (signatureValid)
    {
        if (BriskSaveSlotComplete(&slot1))
            saveSlot1Status = SAVE_STATUS_OK;
        else
            saveSlot1Status = SAVE_STATUS_ERROR;
    }
    else
    {
        // No sectors in slot 1 have the correct signature, treat it as empty
        saveSlot1Status = SAVE_STATUS_EMPTY;
    }

    signatureValid = FALSE;

    // Check save slot 2
    for (i = 0; i < NUM_SECTORS_PER_SLOT; i++)
    {
        ReadFlashSector(i + NUM_SECTORS_PER_SLOT, gReadWriteSector);
        if (gReadWriteSector->signature == SECTOR_SIGNATURE)
        {
            signatureValid = TRUE;
            u16 id = gReadWriteSector->id;
            bool32 checksumValid = FALSE;

            if (id < NUM_SECTORS_PER_SLOT)
            {
                checksumValid = IsSaveSectorChecksumValidForSize(gReadWriteSector, locations[id].size);
                if (!checksumValid && id >= SECTOR_ID_PKMN_STORAGE_START && id <= SECTOR_ID_PKMN_STORAGE_END)
                    checksumValid = IsSaveSectorChecksumValidForSize(gReadWriteSector, GetLegacyPokemonStorageSectorSize(id));
            }

            if (checksumValid)
            {
                BriskRecordSaveSector(&slot2, id, gReadWriteSector->counter, 1);
            }
        }
    }

    if (signatureValid)
    {
        if (BriskSaveSlotComplete(&slot2))
            saveSlot2Status = SAVE_STATUS_OK;
        else
            saveSlot2Status = SAVE_STATUS_ERROR;
    }
    else
    {
        // No sectors in slot 2 have the correct signature, treat it as empty.
        saveSlot2Status = SAVE_STATUS_EMPTY;
    }

    if (saveSlot1Status == SAVE_STATUS_OK && saveSlot2Status == SAVE_STATUS_OK)
    {
        if ((slot1.counter == -1 && slot2.counter ==  0)
         || (slot1.counter ==  0 && slot2.counter == -1))
        {
            if ((unsigned)(slot1.counter + 1) < (unsigned)(slot2.counter + 1))
                gSaveCounter = slot2.counter;
            else
                gSaveCounter = slot1.counter;
        }
        else
        {
            if (slot1.counter < slot2.counter)
                gSaveCounter = slot2.counter;
            else
                gSaveCounter = slot1.counter;
        }
        return SAVE_STATUS_OK;
    }

    // One or both save slots are not OK

    if (saveSlot1Status == SAVE_STATUS_OK)
    {
        gSaveCounter = slot1.counter;
        if (saveSlot2Status == SAVE_STATUS_ERROR)
            return SAVE_STATUS_ERROR; // Slot 2 errored
        return SAVE_STATUS_OK; // Slot 1 is OK, slot 2 is empty
    }

    if (saveSlot2Status == SAVE_STATUS_OK)
    {
        gSaveCounter = slot2.counter;
        if (saveSlot1Status == SAVE_STATUS_ERROR)
            return SAVE_STATUS_ERROR; // Slot 1 errored
        return SAVE_STATUS_OK; // Slot 2 is OK, slot 1 is empty
    }

    // Neither slot is OK, check if both are empty
    if (saveSlot1Status == SAVE_STATUS_EMPTY
     && saveSlot2Status == SAVE_STATUS_EMPTY)
    {
        gSaveCounter = 0;
        gLastWrittenSector = 0;
        return SAVE_STATUS_EMPTY;
    }

    // Both slots errored
    gSaveCounter = 0;
    gLastWrittenSector = 0;
    return SAVE_STATUS_CORRUPT;
}

// Return value always ignored
static bool8 ReadFlashSector(u8 sectorId, struct SaveSector *sector)
{
    ReadFlash(sectorId, 0, sector->data, SECTOR_SIZE);
    return TRUE;
}

static u16 CalculateChecksum(void *data, u16 size)
{
    u16 i;
    u32 checksum = 0;

    for (i = 0; i < (size / 4); i++)
    {
        checksum += *((u32 *)data);
        data += sizeof(u32);
    }

    return ((checksum >> 16) + checksum);
}

static u16 GetPokemonStorageExtensionChunkSize(u32 chunk)
{
    u32 offset = (NUM_MAIN_STORAGE_SECTORS + chunk) * SECTOR_DATA_SIZE;

    if (offset >= sizeof(struct PokemonStorage))
        return 0;

    return min(sizeof(struct PokemonStorage) - offset, SECTOR_DATA_SIZE);
}

// Boxes 15-20 do not fit in Emerald's normal duplicated 14-sector save slots.
// Brisk Emerald stores the tail of PokemonStorage in the four fixed special
// sectors (28-31). These sectors therefore cannot also hold Hall of Fame,
// Trainer Hill, or recorded-battle data.
static void SavePokemonStorageExtension(void)
{
    u32 i;
    struct SaveSector *sector = &gSaveDataBuffer;

    for (i = 0; i < NUM_STORAGE_EXTENSION_SECTORS; i++)
    {
        u32 j;
        u16 size = GetPokemonStorageExtensionChunkSize(i);
        u32 offset = (NUM_MAIN_STORAGE_SECTORS + i) * SECTOR_DATA_SIZE;
        u8 physicalSector = SECTOR_ID_HOF_1 + i;

        for (j = 0; j < SECTOR_SIZE; j++)
            ((u8 *)sector)[j] = 0;

        if (size == 0)
        {
            EraseFlashSector(physicalSector);
            continue;
        }

        memcpy(sector->data, (u8 *)gPokemonStoragePtr + offset, size);
        sector->id = STORAGE_EXTENSION_SECTOR_ID_BASE + i;
        sector->checksum = CalculateChecksum(sector->data, size);
        sector->signature = SECTOR_SIGNATURE;
        sector->counter = gSaveCounter;

        if (ProgramFlashSectorAndVerify(physicalSector, sector->data))
            SetDamagedSectorBits(ENABLE, physicalSector);
        else
            SetDamagedSectorBits(DISABLE, physicalSector);
    }
}

// Returns FALSE for a pre-20-box save. Recognize any matching extension
// header, not just the first sector. A torn first header must not trigger
// legacy migration and destroy valid data in the other expanded chunks.
static bool8 LoadPokemonStorageExtensionFrom(bool8 (*readSector)(u8, struct SaveSector *))
{
    u32 i;
    struct SaveSector *sector = &gSaveDataBuffer;
    bool8 present = FALSE;

    for (i = 0; i < NUM_STORAGE_EXTENSION_SECTORS; i++)
    {
        if (GetPokemonStorageExtensionChunkSize(i) == 0)
            continue;
        readSector(SECTOR_ID_HOF_1 + i, sector);
        if (sector->signature == SECTOR_SIGNATURE
         && sector->id == STORAGE_EXTENSION_SECTOR_ID_BASE + i)
        {
            present = TRUE;
            break;
        }
    }
    if (!present)
        return FALSE;

    // Validate each chunk independently. Keep every intact chunk even if
    // another one has a damaged header or checksum.
    for (i = 0; i < NUM_STORAGE_EXTENSION_SECTORS; i++)
    {
        u16 size = GetPokemonStorageExtensionChunkSize(i);
        u32 offset = (NUM_MAIN_STORAGE_SECTORS + i) * SECTOR_DATA_SIZE;
        u8 *dst = (u8 *)gPokemonStoragePtr + offset;

        if (size == 0)
            continue;

        readSector(SECTOR_ID_HOF_1 + i, sector);
        if (sector->signature == SECTOR_SIGNATURE
         && sector->id == STORAGE_EXTENSION_SECTOR_ID_BASE + i
         && sector->checksum == CalculateChecksum(sector->data, size))
            memcpy(dst, sector->data, size);
        else
            memset(dst, 0, size);
    }

    return TRUE;
}

static bool8 LoadPokemonStorageExtension(void)
{
    return LoadPokemonStorageExtensionFrom(ReadFlashSector);
}

static void RepairExpandedPokemonStorageMetadata(void)
{
    static const u8 sText_Box[] = _("BOX");
    u32 boxId;

    for (boxId = LEGACY_TOTAL_BOXES_COUNT; boxId < TOTAL_BOXES_COUNT; boxId++)
    {
        bool32 emptyName = TRUE;
        u32 i;

        // Earlier 20-box builds zero-filled these names. In the game's text
        // encoding that is not an empty, terminated string, so it rendered as
        // garbage. Repair only all-zero names so custom names remain untouched.
        for (i = 0; i < BOX_NAME_LENGTH + 1; i++)
        {
            if (gPokemonStoragePtr->boxNames[boxId][i] != 0)
            {
                emptyName = FALSE;
                break;
            }
        }

        if (emptyName)
        {
            u8 *dest = StringCopy(gPokemonStoragePtr->boxNames[boxId], sText_Box);
            ConvertIntToDecimalStringN(dest, boxId + 1, STR_CONV_MODE_LEFT_ALIGN, 2);
        }
    }

    if (gPokemonStoragePtr->currentBox >= TOTAL_BOXES_COUNT)
        gPokemonStoragePtr->currentBox = 0;
}

static void MigrateLegacyPokemonStorage(void)
{
    struct LegacyPokemonStorage *legacy = (struct LegacyPokemonStorage *)gPokemonStoragePtr;

    // Move metadata upward before clearing the bytes that now belong to boxes 15-20.
    memmove(gPokemonStoragePtr->fusions, legacy->fusions, sizeof(legacy->fusions));
    memmove(gPokemonStoragePtr->boxWallpapers, legacy->boxWallpapers, sizeof(legacy->boxWallpapers));
    memmove(gPokemonStoragePtr->boxNames, legacy->boxNames, sizeof(legacy->boxNames));

    memset(&gPokemonStoragePtr->boxes[LEGACY_TOTAL_BOXES_COUNT], 0,
           sizeof(gPokemonStoragePtr->boxes[0]) * (TOTAL_BOXES_COUNT - LEGACY_TOTAL_BOXES_COUNT));
    memset(&gPokemonStoragePtr->boxNames[LEGACY_TOTAL_BOXES_COUNT], 0,
           sizeof(gPokemonStoragePtr->boxNames[0]) * (TOTAL_BOXES_COUNT - LEGACY_TOTAL_BOXES_COUNT));
    memset(&gPokemonStoragePtr->boxWallpapers[LEGACY_TOTAL_BOXES_COUNT], 0,
           sizeof(gPokemonStoragePtr->boxWallpapers[0]) * (TOTAL_BOXES_COUNT - LEGACY_TOTAL_BOXES_COUNT));

    RepairExpandedPokemonStorageMetadata();
}

static void UpdateSaveAddresses(void)
{
    int i = SECTOR_ID_SAVEBLOCK2;
    gRamSaveSectorLocations[i].data = (void *)(gSaveBlock2Ptr) + sSaveSlotLayout[i].offset;
    gRamSaveSectorLocations[i].size = sSaveSlotLayout[i].size;

    for (i = SECTOR_ID_SAVEBLOCK1_START; i <= SECTOR_ID_SAVEBLOCK1_END; i++)
    {
        gRamSaveSectorLocations[i].data = (void *)(gSaveBlock1Ptr) + sSaveSlotLayout[i].offset;
        gRamSaveSectorLocations[i].size = sSaveSlotLayout[i].size;
    }

    for (; i <= SECTOR_ID_PKMN_STORAGE_END; i++) //setting i to SECTOR_ID_PKMN_STORAGE_START does not match
    {
        gRamSaveSectorLocations[i].data = (void *)(gPokemonStoragePtr) + sSaveSlotLayout[i].offset;
        gRamSaveSectorLocations[i].size = sSaveSlotLayout[i].size;
    }
}

u8 HandleSavingData(u8 saveType)
{
    u8 i;
    u32 *backupVar = gTrainerHillVBlankCounter;

    // A historical file containing only compact Slot 2 is not a fresh
    // standalone save. Refuse destructive standard writes until Brisk Dex
    // imports that profile into its own two-slot library.
    if (!BriskMultiSave_IsActive() && BriskMultiSave_SlotOccupied(1))
        return SAVE_STATUS_ERROR;

    if (BriskMultiSave_IsActive())
    {
        // Legacy compact Slot 1 remains writable for existing users.
        if (saveType == SAVE_HALL_OF_FAME && GetGameStat(GAME_STAT_ENTERED_HOF) < 999)
            IncrementGameStat(GAME_STAT_ENTERED_HOF);
        return BriskMultiSave_Save();
    }

    gTrainerHillVBlankCounter = NULL;
    UpdateSaveAddresses();
    switch (saveType)
    {
    case SAVE_HALL_OF_FAME_ERASE_BEFORE:
        // Unused. Erases the special save sectors (HOF, Trainer Hill, Recorded Battle)
        // before overwriting HOF.
        for (i = SECTOR_ID_HOF_1; i < SECTORS_COUNT; i++)
            EraseFlashSector(i);
        // fallthrough
    case SAVE_HALL_OF_FAME:
        if (GetGameStat(GAME_STAT_ENTERED_HOF) < 999)
            IncrementGameStat(GAME_STAT_ENTERED_HOF);

        // The four fixed PC extension sectors have no rotating backup.
        // Preserve their last committed generation if the main slot write
        // failed and rolled the save counter back.
        CopyPartyAndObjectsToSave();
        if (WriteSaveSectorOrSlot(FULL_SAVE_SLOT, gRamSaveSectorLocations) == SAVE_STATUS_OK)
            SavePokemonStorageExtension();
        break;
    case SAVE_NORMAL:
    default:
        CopyPartyAndObjectsToSave();
        if (WriteSaveSectorOrSlot(FULL_SAVE_SLOT, gRamSaveSectorLocations) == SAVE_STATUS_OK)
            SavePokemonStorageExtension();
        break;
    case SAVE_LINK:
    case SAVE_EREADER: // Dummied, now duplicate of SAVE_LINK
        // Used by link / Battle Frontier
        // Write only SaveBlocks 1 and 2 (skips the PC)
        CopyPartyAndObjectsToSave();
        for (i = SECTOR_ID_SAVEBLOCK2; i <= SECTOR_ID_SAVEBLOCK1_END; i++)
            HandleReplaceSector(i, gRamSaveSectorLocations);
        for (i = SECTOR_ID_SAVEBLOCK2; i <= SECTOR_ID_SAVEBLOCK1_END; i++)
            WriteSectorSignatureByte_NoOffset(i, gRamSaveSectorLocations);
        break;
    case SAVE_OVERWRITE_DIFFERENT_FILE:
        // Erase Hall of Fame
        for (i = SECTOR_ID_HOF_1; i < SECTORS_COUNT; i++)
            EraseFlashSector(i);

        // Overwrite save slot
        CopyPartyAndObjectsToSave();
        WriteSaveSectorOrSlot(FULL_SAVE_SLOT, gRamSaveSectorLocations);
        SavePokemonStorageExtension();
        break;
    }
    gTrainerHillVBlankCounter = backupVar;
    return 0;
}

u8 TrySavingData(u8 saveType)
{
    // A caller must never serialize the temporary rental battle party.
    if (IsDynamaxAdventureBattle())
    {
        gSaveAttemptStatus = SAVE_STATUS_ERROR;
        return SAVE_STATUS_ERROR;
    }
    if (gFlashMemoryPresent != TRUE)
    {
        gSaveAttemptStatus = SAVE_STATUS_ERROR;
        return SAVE_STATUS_ERROR;
    }

    if (BriskMultiSave_IsActive())
    {
        if (saveType == SAVE_HALL_OF_FAME && GetGameStat(GAME_STAT_ENTERED_HOF) < 999)
            IncrementGameStat(GAME_STAT_ENTERED_HOF);
        gSaveAttemptStatus = BriskMultiSave_Save();
        if (gSaveAttemptStatus == SAVE_STATUS_OK)
        {
            gSaveFileStatus = SAVE_STATUS_OK;
            return SAVE_STATUS_OK;
        }
        // Capacity or verification failure is NOT sector damage: let the
        // normal in-game Save Error dialog appear without wiping any flash.
        // Both previously committed profiles remain intact.
        return SAVE_STATUS_ERROR;
    }

    if (HandleSavingData(saveType) == SAVE_STATUS_ERROR)
    {
        gSaveAttemptStatus = SAVE_STATUS_ERROR;
        return SAVE_STATUS_ERROR;
    }
    if (!gDamagedSaveSectors)
    {
        gSaveAttemptStatus = SAVE_STATUS_OK;
        return SAVE_STATUS_OK;
    }
    else
    {
        DoSaveFailedScreen(saveType);
        gSaveAttemptStatus = SAVE_STATUS_ERROR;
        return SAVE_STATUS_ERROR;
    }
}

bool8 LinkFullSave_Init(void)
{
    if (BriskMultiSave_IsActive())
        return TrySavingData(SAVE_LINK) != SAVE_STATUS_OK;
    if (gFlashMemoryPresent != TRUE)
        return TRUE;
    UpdateSaveAddresses();
    CopyPartyAndObjectsToSave();
    RestoreSaveBackupVarsAndIncrement(gRamSaveSectorLocations);
    return FALSE;
}

bool8 LinkFullSave_WriteSector(void)
{
    if (BriskMultiSave_IsActive())
        return TRUE;
    u8 status = HandleWriteIncrementalSector(NUM_SECTORS_PER_SLOT, gRamSaveSectorLocations);
    if (gDamagedSaveSectors)
        DoSaveFailedScreen(SAVE_NORMAL);

    // In this case "error" either means that an actual error was encountered
    // or that the given max sector has been reached (meaning it has finished successfully).
    // If there was an actual error the save failed screen above will also be shown.
    if (status == SAVE_STATUS_ERROR)
        return TRUE;
    else
        return FALSE;
}

bool8 LinkFullSave_ReplaceLastSector(void)
{
    if (BriskMultiSave_IsActive())
        return FALSE;
    HandleReplaceSectorAndVerify(NUM_SECTORS_PER_SLOT, gRamSaveSectorLocations);
    if (gDamagedSaveSectors)
        DoSaveFailedScreen(SAVE_NORMAL);
    return FALSE;
}

bool8 LinkFullSave_SetLastSectorSignature(void)
{
    if (BriskMultiSave_IsActive())
        return FALSE;
    CopySectorSignatureByte(NUM_SECTORS_PER_SLOT, gRamSaveSectorLocations);
    if (gDamagedSaveSectors)
        DoSaveFailedScreen(SAVE_NORMAL);
    return FALSE;
}

bool8 WriteSaveBlock2(void)
{
    if (BriskMultiSave_IsActive())
        return BriskMultiSave_Save() != SAVE_STATUS_OK;
    if (gFlashMemoryPresent != TRUE)
        return TRUE;

    UpdateSaveAddresses();
    CopyPartyAndObjectsToSave();
    RestoreSaveBackupVars(gRamSaveSectorLocations);

    // Because RestoreSaveBackupVars is called immediately prior, gIncrementalSectorId will always be 0 below,
    // so this function only saves the first sector (SECTOR_ID_SAVEBLOCK2)
    HandleReplaceSectorAndVerify(gIncrementalSectorId + 1, gRamSaveSectorLocations);
    return FALSE;
}

// Used in conjunction with WriteSaveBlock2 to write both for certain link saves.
// This will be called repeatedly in a task, writing each sector of SaveBlock1 incrementally.
// It returns TRUE when finished.
bool8 WriteSaveBlock1Sector(void)
{
    if (BriskMultiSave_IsActive())
        return TRUE;
    bool32 finished = FALSE;
    u16 sectorId = ++gIncrementalSectorId; // Because WriteSaveBlock2 will have been called prior, this will be SECTOR_ID_SAVEBLOCK1_START
    if (sectorId <= SECTOR_ID_SAVEBLOCK1_END)
    {
        // Write a single sector of SaveBlock1
        HandleReplaceSectorAndVerify(gIncrementalSectorId + 1, gRamSaveSectorLocations);
        WriteSectorSignatureByte(sectorId, gRamSaveSectorLocations);
    }
    else
    {
        // Beyond SaveBlock1, don't write the sector.
        // Does write 1 byte of the next sector's signature field, but as these
        // are the same for all valid sectors it doesn't matter.
        WriteSectorSignatureByte(sectorId, gRamSaveSectorLocations);
        finished = TRUE;
    }

    if (gDamagedSaveSectors)
        DoSaveFailedScreen(SAVE_LINK);

    return finished;
}

u8 LoadGameSave(u8 saveType)
{
    u8 status;

    if (gFlashMemoryPresent != TRUE)
    {
        gSaveFileStatus = SAVE_STATUS_NO_FLASH;
        return SAVE_STATUS_ERROR;
    }

    UpdateSaveAddresses();
    if (saveType == SAVE_NORMAL)
    {
        BriskMultiSave_Scan();
        if (BriskMultiSave_HasCompactCurrent())
        {
            status = BriskMultiSave_LoadCurrent();
            if (status == SAVE_STATUS_OK)
                CopyPartyAndObjectsFromSave();
            gSaveFileStatus = status;
            gGameContinueCallback = NULL;
            return status;
        }
        if (BriskMultiSave_CurrentSlot() != 0)
        {
            gSaveFileStatus = SAVE_STATUS_EMPTY;
            return SAVE_STATUS_EMPTY;
        }
    }
    switch (saveType)
    {
    case SAVE_NORMAL:
    default:
        status = TryLoadSaveSlot(FULL_SAVE_SLOT, gRamSaveSectorLocations);
        if (status != SAVE_STATUS_EMPTY)
        {
            if (!LoadPokemonStorageExtension())
                MigrateLegacyPokemonStorage();
            else
                RepairExpandedPokemonStorageMetadata();
        }
        CopyPartyAndObjectsFromSave();
        // A valid compact Slot 2 intentionally occupies what Emerald used
        // as Slot 1's rotating fallback, so do not call that corruption.
        if (status == SAVE_STATUS_ERROR && BriskMultiSave_SlotOccupied(1))
            status = SAVE_STATUS_OK;
        gSaveFileStatus = status;
        BriskMultiSave_NoticeLegacy(status);
        gGameContinueCallback = NULL;
        break;
    case SAVE_HALL_OF_FAME:
        // Persistent Hall of Fame records are unavailable while sectors 28-31
        // are used by the expanded PC storage.
        status = SAVE_STATUS_EMPTY;
        break;
    }

    return status;
}

u16 GetSaveBlocksPointersBaseOffset(void)
{
    u16 i, slotOffset;
    struct SaveSector *sector;

    sector = gReadWriteSector = &gSaveDataBuffer;
    if (gFlashMemoryPresent != TRUE)
        return 0;
    UpdateSaveAddresses();
    BriskMultiSave_Scan();
    if (BriskMultiSave_HasCompactCurrent())
        return 0;
    GetSaveValidStatus(gRamSaveSectorLocations);
    slotOffset = NUM_SECTORS_PER_SLOT * (gSaveCounter % NUM_SAVE_SLOTS);
    for (i = 0; i < NUM_SECTORS_PER_SLOT; i++)
    {
        ReadFlashSector(i + slotOffset, gReadWriteSector);

        // Base offset for SaveBlock2 is calculated using the trainer id
        if (gReadWriteSector->id == SECTOR_ID_SAVEBLOCK2)
            return sector->data[offsetof(struct SaveBlock2, playerTrainerId[0])] +
                   sector->data[offsetof(struct SaveBlock2, playerTrainerId[1])] +
                   sector->data[offsetof(struct SaveBlock2, playerTrainerId[2])] +
                   sector->data[offsetof(struct SaveBlock2, playerTrainerId[3])];
    }
    return 0;
}

u32 TryReadSpecialSaveSector(u8 sector, u8 *dst)
{
    s32 i;
    s32 size;
    u8 *savData;

    // Sectors 30-31 are reserved for boxes 15-20.
    return SAVE_STATUS_ERROR;

    ReadFlash(sector, 0, (u8 *)&gSaveDataBuffer, SECTOR_SIZE);
    if (*(u32 *)(&gSaveDataBuffer.data[0]) != SPECIAL_SECTOR_SENTINEL)
        return SAVE_STATUS_ERROR;

    // Copies whole save sector except u32 counter
    i = 0;
    size = SECTOR_COUNTER_OFFSET - 1;
    savData = &gSaveDataBuffer.data[4]; // data[4] to skip past SPECIAL_SECTOR_SENTINEL
    for (; i <= size; i++)
        dst[i] = savData[i];
    return SAVE_STATUS_OK;
}

u32 TryWriteSpecialSaveSector(u8 sector, u8 *src)
{
    s32 i;
    s32 size;
    u8 *savData;
    void *savDataBuffer;

    // Sectors 30-31 are reserved for boxes 15-20.
    return SAVE_STATUS_ERROR;

    savDataBuffer = &gSaveDataBuffer;
    *(u32 *)(savDataBuffer) = SPECIAL_SECTOR_SENTINEL;

    // Copies whole save sector except u32 counter
    i = 0;
    size = SECTOR_COUNTER_OFFSET - 1;
    savData = &gSaveDataBuffer.data[4]; // data[4] to skip past SPECIAL_SECTOR_SENTINEL
    for (; i <= size; i++)
        savData[i] = src[i];
    if (ProgramFlashSectorAndVerify(sector, savDataBuffer) != 0)
        return SAVE_STATUS_ERROR;
    return SAVE_STATUS_OK;
}

#define tState         data[0]
#define tTimer         data[1]
#define tInBattleTower data[2]

// Note that this is very different from TrySavingData(SAVE_LINK).
// Most notably it does save the PC data.
void Task_LinkFullSave(u8 taskId)
{
    s16 *data = gTasks[taskId].data;

    // The old incremental link writer must never write into another profile.
    if (BriskMultiSave_IsActive() && tState == 0)
    {
        TrySavingData(SAVE_NORMAL);
        gSoftResetDisabled = FALSE;
        DestroyTask(taskId);
        return;
    }

    switch (tState)
    {
    case 0:
        gSoftResetDisabled = TRUE;
        tState = 1;
        break;
    case 1:
        SetLinkStandbyCallback();
        tState = 2;
        break;
    case 2:
        if (IsLinkTaskFinished())
        {
            if (!tInBattleTower)
                SaveMapView();
            tState = 3;
        }
        break;
    case 3:
        if (!tInBattleTower)
            SetContinueGameWarpStatusToDynamicWarp();
        LinkFullSave_Init();
        tState = 4;
        break;
    case 4:
        if (++tTimer == 5)
        {
            tTimer = 0;
            tState = 5;
        }
        break;
    case 5:
        if (LinkFullSave_WriteSector())
            tState = 6;
        else
            tState = 4; // Not finished, delay again
        break;
    case 6:
        LinkFullSave_ReplaceLastSector();
        tState = 7;
        break;
    case 7:
        if (!tInBattleTower)
            ClearContinueGameWarpStatus2();
        SetLinkStandbyCallback();
        tState = 8;
        break;
    case 8:
        if (IsLinkTaskFinished())
        {
            LinkFullSave_SetLastSectorSignature();
            SavePokemonStorageExtension();
            tState = 9;
        }
        break;
    case 9:
        SetLinkStandbyCallback();
        tState = 10;
        break;
    case 10:
        if (IsLinkTaskFinished())
            tState++;
        break;
    case 11:
        if (++tTimer > 5)
        {
            gSoftResetDisabled = FALSE;
            DestroyTask(taskId);
        }
        break;
    }
}

static u32 SaveBlock3Size(u32 sectorId)
{
    s32 begin = sectorId * SAVE_BLOCK_3_CHUNK_SIZE;
    s32 end = (sectorId + 1) * SAVE_BLOCK_3_CHUNK_SIZE;
    return max(0, min(end, (s32)sizeof(gSaveblock3)) - begin);
}

static void CopyToSaveBlock3(u32 sectorId, struct SaveSector *sector)
{
    u32 size = SaveBlock3Size(sectorId);
    memcpy((u8 *)&gSaveblock3 + (sectorId * SAVE_BLOCK_3_CHUNK_SIZE), sector->saveBlock3Chunk, size);
}

static void CopyFromSaveBlock3(u32 sectorId, struct SaveSector *sector)
{
    u32 size = SaveBlock3Size(sectorId);
    memcpy(sector->saveBlock3Chunk, (u8 *)&gSaveblock3 + (sectorId * SAVE_BLOCK_3_CHUNK_SIZE), size);
}

#if TESTING
void Test_MigrateLegacyPokemonStorage(void)
{
    MigrateLegacyPokemonStorage();
}

u16 Test_GetPokemonStorageExtensionChunkSize(u32 chunk)
{
    return GetPokemonStorageExtensionChunkSize(chunk);
}

// Fake flash headers and repeatable chunk contents; no real flash writes.
static u8 sTestStorageHeaderMask;
static u8 sTestStorageCorruptMask;
static bool8 Test_ReadStorageExtensionSector(u8 physical, struct SaveSector *sector)
{
    u8 index = physical - SECTOR_ID_HOF_1;
    u16 size = GetPokemonStorageExtensionChunkSize(index);
    memset(sector, 0, sizeof(*sector));
    if (sTestStorageHeaderMask & (1 << index))
    {
        memset(sector->data, 0x31 + index, size);
        sector->id = STORAGE_EXTENSION_SECTOR_ID_BASE + index;
        sector->signature = SECTOR_SIGNATURE;
        sector->checksum = CalculateChecksum(sector->data, size);
        if (sTestStorageCorruptMask & (1 << index))
            sector->checksum ^= 1;
    }
    return TRUE;
}

bool8 Test_LoadPokemonStorageExtension(u8 headerMask, u8 corruptMask)
{
    sTestStorageHeaderMask = headerMask;
    sTestStorageCorruptMask = corruptMask;
    return LoadPokemonStorageExtensionFrom(Test_ReadStorageExtensionSector);
}

void Test_CopyKantoSaveExtension(u32 sectorId, struct SaveSector *sector, bool32 saving)
{
    if (saving) CopyFromSaveBlock3(sectorId, sector);
    else CopyToSaveBlock3(sectorId, sector);
}
#endif
